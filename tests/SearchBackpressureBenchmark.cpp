#include "backpressure/src/FileSearch.h"
#include "AsyncBaselineResources.h"
#include <barrier>
#include <iostream>
#include <set>
#include <shellapi.h>
namespace backpressure {
struct Payload {
    std::weak_ptr<const large::Document::Snapshot> snapshot;
    std::weak_ptr<large::HitArchive> archive;
    size_t snapshotBytes, archiveBytes;
};
std::mutex mutex;
std::vector<Payload> payloads;
std::function<void()> gate;
void Track(const files::FileSearchResult& result) {
    {
        std::lock_guard guard(mutex);
        std::erase_if(payloads, [](const auto& p) { return p.snapshot.expired() && p.archive.expired(); });
        payloads.push_back({result.snapshot, result.archive,
                            result.snapshot ? static_cast<size_t>(large::Document::Size(*result.snapshot)) : 0,
                            result.archive ? result.archive->Count() * 32 : 0});
    }
    if (gate) gate();
}
std::pair<size_t, size_t> Live() {
    std::lock_guard guard(mutex);
    size_t bytes = 0, count = 0;
    for (const auto& p : payloads) {
        if (!p.snapshot.expired()) bytes += p.snapshotBytes;
        if (!p.archive.expired()) bytes += p.archiveBytes;
        if (!p.snapshot.expired() || !p.archive.expired()) ++count;
    }
    return {count, bytes};
}
} // namespace backpressure
#define MULTIPAD4_BACKPRESSURE_METRICS
// NOLINTNEXTLINE(bugprone-suspicious-include): compare both queue implementations with identical kernels.
#include "backpressure/src/FileSearch.cpp"

namespace {
using Clock = std::chrono::steady_clock;
void Require(bool value) {
    if (!value) throw std::runtime_error("Backpressure contract failed");
}
double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void Retired(const std::shared_ptr<work::SearchPermit>& permit) {
    const auto deadline = GetTickCount64() + 30000;
    while (permit->callbacks.load() || backpressure::Live().first) {
        Require(GetTickCount64() < deadline);
        Sleep(1);
    }
}
void CheckRaces(const std::filesystem::path& root) {
    // Both sides of publication/registration, with pop and close racing the producer.
    for (int round = 0; round < 32; ++round) {
        std::barrier entered(2), released(2);
        std::atomic<bool> first{true};
        backpressure::gate = [&] {
            if (first.exchange(false)) {
                entered.arrive_and_wait();
                released.arrive_and_wait();
            }
        };
        auto search =
            std::make_unique<files::FileSearch>(files::DirectorySearchOptions{root, L"*.*", true, false, 1, 1, 16},
                                                large::SearchOptions{L"needle", false, true});
        auto permit = search->WorkerPermit();
        entered.arrive_and_wait();
        if (round % 2 == 0) search->Stop();
        released.arrive_and_wait();
        if (round % 2 != 0) {
            files::FileSearchResult result;
            const auto deadline = GetTickCount64() + 30000;
            while (!search->Poll(result)) {
                Require(GetTickCount64() < deadline);
                Sleep(1);
            }
            result = {};
            search->Stop();
        }
        search.reset();
        Retired(permit);
        backpressure::gate = {};
    }
}
#ifdef MULTIPAD4_BACKPRESSURE_CANDIDATE
std::vector<std::shared_ptr<void>> delayedRetirements;
bool HoldRetirement(std::shared_ptr<void> owner) {
    if (owner) delayedRetirements.push_back(std::move(owner));
    return true;
}
void CheckReleaseNotification(const std::filesystem::path& root) {
    std::shared_ptr<void> event(CreateEventW(nullptr, FALSE, FALSE, nullptr), &CloseHandle);
    Require(event != nullptr);
    work::BackpressureTask<void>::retirementHook = HoldRetirement;
    auto search =
        std::make_unique<files::FileSearch>(files::DirectorySearchOptions{root, L"*.*", true, false, 8, 1, 16},
                                            large::SearchOptions{L"needle", false, true},
                                            std::vector<std::filesystem::path>{}, [event] { SetEvent(event.get()); });
    auto permit = search->WorkerPermit();
    const auto deadline = GetTickCount64() + 30000;
    files::FileSearchResult result;
    size_t got = 0;
    while (delayedRetirements.size() < 9) {
        while (search->Poll(result)) {
            result = {};
            ++got;
        }
        Require(GetTickCount64() < deadline && !search->Done());
        if (delayedRetirements.size() < 9) Require(WaitForSingleObject(event.get(), 5000) == WAIT_OBJECT_0);
    }
    while (std::any_of(delayedRetirements.begin(), delayedRetirements.end(),
                       [](const auto& owner) { return owner.use_count() != 1; })) {
        Require(GetTickCount64() < deadline);
        Sleep(1);
    }
    Require(permit->callbacks == 9);
    // Remove every earlier completion wakeup; capacity release must supply a fresh one.
    ResetEvent(event.get());
    work::BackpressureTask<void>::retirementHook = nullptr;
    delayedRetirements.clear();
    Require(WaitForSingleObject(event.get(), 5000) == WAIT_OBJECT_0);
    while (!search->Done()) {
        while (search->Poll(result)) {
            result = {};
            ++got;
        }
        if (!search->Done()) Require(WaitForSingleObject(event.get(), 5000) == WAIT_OBJECT_0);
    }
    Require(got == 128 && search->Errors() == 0);
    search.reset();
    Retired(permit);
}
#endif
void Run(const std::filesystem::path& root, const std::string& mode) {
    files::DirectorySearchOptions options;
    options.root = root / (mode == "huge" ? "huge" : "dense");
    options.workers = 8;
    if (mode == "huge") {
        options.maxQueuedResults = 1;
        options.maxQueuedBytes = 16;
    }
    files::testing::queueWaitNs = 0;
    files::testing::workerNs = 0;
    files::testing::peakWorkers = 0;
    baseline::ResourceCounter counter;
    const auto before = counter.Sample(true);
    baseline::MemorySampler memory;
    size_t maxPayload = 0, maxBytes = 0, maxQueue = 0, maxActive = 0, got = 0;
    size_t heldActive = 0;
    double firstMs = -1, maxPollMs = 0, stopMs = 0;
    const auto start = Clock::now();
    std::shared_ptr<void> notification(CreateEventW(nullptr, FALSE, FALSE, nullptr), &CloseHandle);
    Require(notification != nullptr);
    auto search = std::make_unique<files::FileSearch>(
        options, large::SearchOptions{mode == "nohit" ? L"absent" : L"needle", false, true},
        std::vector<std::filesystem::path>{}, [notification] { SetEvent(notification.get()); });
    auto permit = search->WorkerPermit();
    std::set<std::filesystem::path> seen;
    std::vector<files::FileSearchResult> retained;
    size_t maxUnconsumed = 0;
    const auto deadline = GetTickCount64() + 30000;
    for (;;) {
        Require(GetTickCount64() < deadline);
        const auto [count, bytes] = backpressure::Live();
        Require(count >= retained.size());
        maxUnconsumed = (std::max)(maxUnconsumed, count - retained.size());
        maxPayload = (std::max)(maxPayload, count);
        maxBytes = (std::max)(maxBytes, bytes);
        maxQueue = (std::max)(maxQueue, search->QueuedCount());
        maxActive = (std::max)(maxActive, files::testing::activeWorkers.load());
        if (mode == "stopped" || mode == "cancel") {
            if (Ms(start) >= (mode == "stopped" ? 500 : 10)) {
                heldActive = files::testing::activeWorkers.load();
                const auto stop = Clock::now();
                search->Stop();
                search.reset();
                stopMs = Ms(stop);
                break;
            }
        } else {
            const auto poll = Clock::now();
            files::FileSearchResult result;
            if (search->Poll(result)) {
                if (firstMs < 0) firstMs = Ms(start);
                Require(seen.insert(result.path).second && result.archive && result.snapshot);
                const auto hits = result.archive->Page(0, 1);
                Require(!hits.empty() && hits[0].start == 0 && hits[0].end == 6);
                Require(result.archive->Count() == (mode == "huge" ? 1 : 1024));
                Require(large::Document::Read(*result.snapshot, 0, 6) == "needle");
                ++got;
                retained.push_back(std::move(result));
            }
            maxPollMs = (std::max)(maxPollMs, Ms(poll));
            if (search->Done()) {
                Require(search->Errors() == 0);
                break;
            }
        }
        if (mode == "slow")
            Sleep(5);
        else if (mode == "stopped" || mode == "cancel")
            Sleep(1);
        else if (!search->HasQueuedResults())
            WaitForSingleObject(notification.get(), 1);
    }
    const auto [lastCount, lastBytes] = backpressure::Live();
    maxPayload = (std::max)(maxPayload, lastCount);
    maxBytes = (std::max)(maxBytes, lastBytes);
    maxActive = (std::max)(maxActive, files::testing::peakWorkers.load());
    const auto wall = Ms(start);

    search.reset();
    retained.clear();
    const auto retirement = Clock::now();
    Retired(permit);
    const auto retiredMs = Ms(retirement);
    memory.Stop();
    const auto after = counter.Sample(true);
    if (mode != "stopped" && mode != "cancel") Require(got == (mode == "nohit" ? 0 : mode == "huge" ? 12 : 128));
    Require(maxQueue <= options.maxQueuedResults && maxUnconsumed <= options.maxQueuedResults + 8 && maxActive <= 8);
    std::cout << mode << ',' << wall << ',' << firstMs << ',' << maxPollMs << ',' << baseline::CpuDelta(before, after)
              << ',' << after.contextSwitches - before.contextSwitches << ',' << after.threads << ','
              << memory.privateBytes.load() << ',' << memory.workingSet.load() << ',' << maxQueue << ',' << maxPayload
              << ',' << maxBytes << ',' << maxActive << ',' << heldActive << ',' << stopMs << ',' << retiredMs << ','
              << got << ',' << files::testing::workerNs.load() / 1000000.0 << ','
              << files::testing::queueWaitNs.load() / 1000000.0 << ',' << before.privateBytes << ',' << maxUnconsumed
              << '\n';
}
} // namespace
int main() {
    try {
        int argc = 0;
        std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &argc),
                                                                  LocalFree);
        Require(arguments != nullptr && argc == 3);
        const auto argv = arguments.get();
        const auto root = std::filesystem::absolute(argv[2]);
        const std::string mode = files::ToUtf8(argv[1]);
        if (mode == "prepare") {
            std::filesystem::create_directories(root / "dense");
            std::filesystem::create_directories(root / "huge");
            std::string dense;
            for (int i = 0; i < 1024; ++i)
                dense += "needle\n";
            for (int i = 0; i < 128; ++i)
                files::WriteAtomic(root / "dense" / (std::to_wstring(i) + L".txt"), {dense});
            std::string huge(20 * 1024 * 1024, 'x');
            huge.replace(0, 6, "needle");
            for (int i = 0; i < 12; ++i)
                files::WriteAtomic(root / "huge" / (std::to_wstring(i) + L".txt"), {huge});
        } else if (mode == "check") {
            CheckRaces(root / "dense");
#ifdef MULTIPAD4_BACKPRESSURE_CANDIDATE
            CheckReleaseNotification(root / "dense");
#endif
            for (const auto* name : {"normal", "slow", "stopped", "nohit", "huge"})
                Run(root, name);
            for (int i = 0; i < 16; ++i)
                Run(root, "cancel");
            auto search = std::make_unique<files::FileSearch>(files::DirectorySearchOptions{root / "dense"},
                                                              large::SearchOptions{L"needle", false, true});
            auto permit = search->WorkerPermit();
            const auto deadline = GetTickCount64() + 30000;
            while (search->QueuedCount() != 64) {
                Require(GetTickCount64() < deadline);
                Sleep(1);
            }
#ifdef MULTIPAD4_BACKPRESSURE_CANDIDATE
            // Park every producer before shutdown so completed tasks cannot cancel on its behalf.
            for (;;) {
                bool ready = true;
                {
                    std::lock_guard lock(permit->registry->mutex);
                    for (const auto& weak : permit->registry->states)
                        if (auto task = weak.lock(); task && !task->ready.load()) ready = false;
                }
                if (ready) break;
                Require(GetTickCount64() < deadline);
                Sleep(1);
            }
#endif
            work::StopSearchAdmission();
            files::FileSearchResult result;
            size_t published = 0;
            while (search->Poll(result))
                ++published;
            result = {};
            Require(published == 64 && search->Done());
            search.reset();
            Retired(permit);
        } else
            Run(root, mode);
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
