#include "DirectoryWatch.h"
#include "WinWindow.h"
#include <psapi.h>
#include <fstream>
#include <stdexcept>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <thread>
#include <algorithm>
#include <atomic>

namespace {
std::vector<DirectoryWatch::Change> changes;
size_t messages = 0;
struct BaselineWatch;
std::vector<BaselineWatch*> baseline;
size_t baselineMessages = 0, attributeChecks = 0;
struct BaselineWatch {
    HWND owner; HANDLE directory; PTP_IO io; OVERLAPPED overlap{}; BYTE buffer[16384]{};
    std::filesystem::path path;
    BaselineWatch(HWND owner, const std::filesystem::path& path) : owner(owner), path(path) {
        directory = CreateFileW(path.parent_path().c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
        RequireHandle(); io = CreateThreadpoolIo(directory, Complete, this, nullptr); if (!io) throw std::runtime_error("Baseline IO failed"); Arm();
    }
    void RequireHandle() { if (directory == INVALID_HANDLE_VALUE) throw std::runtime_error("Baseline handle failed"); }
    void Arm() { overlap = {}; StartThreadpoolIo(io); if (!ReadDirectoryChangesW(directory, buffer, sizeof(buffer), FALSE,
        FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_ATTRIBUTES | FILE_NOTIFY_CHANGE_SIZE | FILE_NOTIFY_CHANGE_LAST_WRITE, nullptr, &overlap, nullptr)) {
        CancelThreadpoolIo(io); throw std::runtime_error("Baseline arm failed"); } }
    ~BaselineWatch() { CancelIoEx(directory, &overlap); WaitForThreadpoolIoCallbacks(io, FALSE); CloseThreadpoolIo(io); CloseHandle(directory); }
    static void CALLBACK Complete(PTP_CALLBACK_INSTANCE, void* context, void*, ULONG status, ULONG_PTR, PTP_IO) {
        auto* self = static_cast<BaselineWatch*>(context); if (status != ERROR_OPERATION_ABORTED) PostMessageW(self->owner, WM_APP + 99, reinterpret_cast<WPARAM>(self), 0);
    }
};
LRESULT CALLBACK Window(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_APP + 99) {
        auto* watch = reinterpret_cast<BaselineWatch*>(w);
        if (std::find(baseline.begin(), baseline.end(), watch) == baseline.end()) return 0;
        watch->Arm(); ++baselineMessages;
        for (auto* snapshot : baseline) {
            const auto found = std::find(baseline.begin(), baseline.end(), snapshot);
            if (found != baseline.end() && *found == watch) {
                WIN32_FILE_ATTRIBUTE_DATA data{}; GetFileAttributesExW(watch->path.c_str(), GetFileExInfoStandard, &data); ++attributeChecks;
            }
        }
        return 0;
    }
    if (message == WM_FILE_CHANGE) {
        ++messages;
        auto batch = DirectoryWatch::Drain(window);
        changes.insert(changes.end(), batch.begin(), batch.end()); return 0;
    }
    return DefWindowProcW(window, message, w, l);
}
#define Require(expr) do { if (!(expr)) throw std::runtime_error(std::string("Directory watch regression failed at line ") + std::to_string(__LINE__) + ": " #expr); } while (false)
void Pump(DWORD milliseconds = 100) {
    const auto end = GetTickCount64() + milliseconds;
    do {
        MSG message{}; while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        if (GetTickCount64() >= end) break;
        MsgWaitForMultipleObjectsEx(0, nullptr, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    } while (true);
}
void Wait(const auto& ready) {
    const auto end = GetTickCount64() + 5000;
    while (!ready()) { Require(GetTickCount64() < end); Pump(10); }
}
void WaitImmediate(const auto& ready) {
    const auto end = GetTickCount64() + 5000;
    while (!ready()) {
        Require(GetTickCount64() < end);
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&message);
        if (ready()) break;
        MsgWaitForMultipleObjectsEx(0, nullptr, 5, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
    }
}
void Write(const std::filesystem::path& path, int value) { std::ofstream(path, std::ios::trunc) << value; }
DWORD FileLinkCount(const std::filesystem::path& path) {
    HANDLE file = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    Require(file != INVALID_HANDLE_VALUE);
    BY_HANDLE_FILE_INFORMATION info{};
    const BOOL ok = GetFileInformationByHandle(file, &info);
    CloseHandle(file);
    Require(ok != FALSE);
    return info.nNumberOfLinks;
}
class IdentityHook
{
    HANDLE release;

  public:
    IdentityHook(DirectoryWatch::IdentityQueryHook hook, void* context, HANDLE gate = nullptr) : release(gate)
    {
        DirectoryWatch::SetIdentityQueryHookForTest(hook, context);
    }
    IdentityHook(const IdentityHook&) = delete;
    IdentityHook& operator=(const IdentityHook&) = delete;
    ~IdentityHook()
    {
        if (release)
        {
            SetEvent(release);
        }
        // Unregistering waits for callbacks that already borrowed the context.
        DirectoryWatch::SetIdentityQueryHookForTest(nullptr);
    }
};

struct QueryCountContext {
    std::wstring targetFilename;
    std::atomic<size_t> count{0};
};
void CountIdentityHook(void* rawContext, const std::filesystem::path& path) {
    auto* context = static_cast<QueryCountContext*>(rawContext);
    if (path.filename().wstring() == context->targetFilename)
        context->count.fetch_add(1, std::memory_order_relaxed);
}
struct BlockingQueryContext
{
    std::wstring targetFilename;
    UniqueHandle entered{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    UniqueHandle release{CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    std::atomic<bool> released{false};
    std::atomic<unsigned> active{0}, peak{0}, calls{0}, targetCalls{0};
};
void BlockingIdentityHook(void* rawContext, const std::filesystem::path& path)
{
    auto* context = static_cast<BlockingQueryContext*>(rawContext);
    const auto active = ++context->active;
    auto peak = context->peak.load();
    while (peak < active && !context->peak.compare_exchange_weak(peak, active))
    {
    }
    ++context->calls;
    if (path.filename() == context->targetFilename && ++context->targetCalls == 1)
    {
        SetEvent(context->entered.get());
        context->released = WaitForSingleObject(context->release.get(), 5000) == WAIT_OBJECT_0;
    }
    --context->active;
}
void TestCoalescedQueries(HWND window, const std::filesystem::path& root)
{
    const auto dir = root / L"query-burst";
    std::filesystem::create_directories(dir);
    const auto slow = dir / L"slow.txt";
    const auto direct = dir / L"direct.txt";
    const auto target = dir / L"target.txt";
    const auto alias = dir / L"alias.txt";
    Write(slow, 0);
    Write(direct, 0);
    Write(target, 0);
    const bool linked = CreateHardLinkW(alias.c_str(), target.c_str(), nullptr) != FALSE;
    if (!linked)
    {
        Write(alias, 0);
    }
    DirectoryWatch first(window, 406, direct), second(window, 407, target);
    Require(first.Arm() && second.Arm());
    BlockingQueryContext ctx{L"slow.txt"};
    Require(ctx.entered && ctx.release);
    IdentityHook hook(BlockingIdentityHook, &ctx, ctx.release.get());
    Write(slow, 1);
    Require(WaitForSingleObject(ctx.entered.get(), 5000) == WAIT_OBJECT_0);
    auto received = [](UINT_PTR token)
    {
        return std::any_of(changes.begin(), changes.end(),
                           [token](auto c)
                           {
                               return c.token == token;
                           });
    };
    for (int i = 2; i <= 9; ++i)
    {
        changes.clear();
        Write(slow, i);
        Write(alias, i);
        // Each direct delivery proves that another callback ran while the query was blocked.
        Write(direct, i);
        Wait(
            [&]
            {
                return received(first.token);
            });
    }
    fprintf(stdout, "Blocked query burst: peak %u, same-name calls %u, total %u.\n", ctx.peak.load(),
            ctx.targetCalls.load(), ctx.calls.load());
    Require(ctx.peak == 1 && ctx.calls == 1);

    // Changing subscriptions invalidates the blocked miss. Its result must not warm the new cache.
    DirectoryWatch another(window, 408, target);
    Require(another.Arm());
    changes.clear();
    SetEvent(ctx.release.get());
    Wait(
        [&]
        {
            return linked ? received(second.token) && received(another.token) : ctx.calls == 2;
        });
    Require(ctx.released && ctx.targetCalls == 1 && ctx.calls == 2);
    Write(slow, 10);
    Wait(
        [&]
        {
            return ctx.targetCalls == 2;
        });
}
void TestReplacedPendingLink(HWND window, const std::filesystem::path& root)
{
    const auto dir = root / L"pending-link";
    std::filesystem::create_directories(dir);
    const auto slow = dir / L"slow.txt";
    const auto target = dir / L"target.txt";
    const auto alias = dir / L"alias.txt";
    Write(slow, 0);
    Write(target, 0);
    if (!CreateHardLinkW(alias.c_str(), target.c_str(), nullptr))
    {
        return;
    }
    DirectoryWatch watch(window, 409, target);
    Require(watch.Arm());
    BlockingQueryContext ctx{L"slow.txt"};
    Require(ctx.entered && ctx.release);
    IdentityHook hook(BlockingIdentityHook, &ctx, ctx.release.get());
    changes.clear();
    Write(slow, 1);
    Require(WaitForSingleObject(ctx.entered.get(), 5000) == WAIT_OBJECT_0);
    Write(alias, 2);
    Require(std::filesystem::remove(alias));
    Write(alias, 3);
    Wait(
        [&]
        {
            return std::any_of(changes.begin(), changes.end(),
                               [&](auto c)
                               {
                                   return c.token == watch.token;
                               });
        });
    Require(ctx.calls == 1 && ctx.active == 1);
}
void TestPostSubscriptionLinksAndNegativeCacheInvalidation(HWND window, const std::filesystem::path& root)
{
    const auto dir = root / L"link-and-cache";
    std::filesystem::create_directories(dir);
    const auto solo = dir / L"solo.txt";
    const auto cached = dir / L"cached.txt";
    Write(solo, 0);
    Write(cached, 0);
    Require(FileLinkCount(solo) == 1);

    DirectoryWatch watch(window, 401, solo);
    Require(watch.Arm());
    Pump();
    changes.clear();

    // Negative cache warms on first unfamiliar write and avoids redundant FileIdentity queries on repeats.
    {
        QueryCountContext counter{L"cached.txt"};
        IdentityHook hook(CountIdentityHook, &counter);
        Write(cached, 1);
        Pump();
        Require(changes.empty());
        const auto afterWarm = counter.count.load();
        Require(afterWarm >= 1);
        Write(cached, 2);
        Pump();
        Require(changes.empty());
        Require(counter.count.load() == afterWarm);
    }

    // A new hard link created after subscription (even when linkCount was 1 at subscribe time) must notify.
    const auto postLink = dir / L"post-link.txt";
    if (CreateHardLinkW(postLink.c_str(), solo.c_str(), nullptr)) {
        Pump();
        changes.clear();
        Write(postLink, 3);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token; }); });
        Require(watch.Arm());
    }

    // Replacing a negative-cached file via delete + CreateHardLinkW invalidates negative cache.
    std::filesystem::remove(cached);
    if (CreateHardLinkW(cached.c_str(), solo.c_str(), nullptr)) {
        Pump();
        changes.clear();
        Write(cached, 4);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token; }); });
        Require(watch.Arm());
    }

    // Replacing a negative-cached file via MoveFileExW(MOVEFILE_REPLACE_EXISTING) invalidates negative cache.
    const auto unrelatedRename = dir / L"unrelated-rename.txt";
    Write(unrelatedRename, 0);
    Pump();
    changes.clear();
    Write(unrelatedRename, 1);
    Pump();
    const auto stagingLink = dir / L"staging-link.txt";
    if (CreateHardLinkW(stagingLink.c_str(), solo.c_str(), nullptr)) {
        Require(MoveFileExW(stagingLink.c_str(), unrelatedRename.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token; }); });
        Require(watch.Arm());
        Pump();
        changes.clear();
        Write(unrelatedRename, 2);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token; }); });
        Require(watch.Arm());
    }
}
void TestOverflowRescanAndLostEventRecovery(HWND window, const std::filesystem::path& root) {
    const auto dir = root / L"overflow-recovery";
    std::filesystem::create_directories(dir);
    const auto watched = dir / L"watched.txt";
    const auto cachedAlias = dir / L"cached-alias.txt";
    Write(watched, 0);
    Write(cachedAlias, 0);

    DirectoryWatch watch(window, 402, watched);
    Require(watch.Arm());
    Pump();
    changes.clear();

    // Populate negative cache for cached-alias.txt.
    {
        QueryCountContext counter{L"cached-alias.txt"};
        IdentityHook hook(CountIdentityHook, &counter);
        Write(cachedAlias, 1);
        Pump();
        const auto afterWarm = counter.count.load();
        Require(afterWarm >= 1);
        Write(cachedAlias, 2);
        Pump();
        Require(counter.count.load() == afterWarm);
    }

    // Lose remove+CreateHardLinkW events before delivering ERROR_NOTIFY_ENUM_DIR overflow.
    struct LostMutation {
        std::filesystem::path alias;
        std::filesystem::path target;
        bool linked = false;
    } mutation{cachedAlias, watched};
    auto mutate = [](void* raw) {
        auto* m = static_cast<LostMutation*>(raw);
        std::filesystem::remove(m->alias);
        m->linked = CreateHardLinkW(m->alias.c_str(), m->target.c_str(), nullptr) != FALSE;
    };
    watch.SimulateOverflowForTest(mutate, &mutation);
    Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token && c.error == ERROR_SUCCESS; }); });
    Require(watch.Arm());
    Pump();
    changes.clear();

    if (mutation.linked) {
        Write(cachedAlias, 3);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watch.token; }); });
    }
}
void TestUnsubscribeWhileOffLockQueryInFlight(HWND window, const std::filesystem::path& root) {
    const auto dir = root / L"offlock-unsubscribe";
    std::filesystem::create_directories(dir);
    const auto target1 = dir / L"target1.txt";
    const auto target2 = dir / L"target2.txt";
    const auto alias1 = dir / L"alias1.txt";
    Write(target1, 0);
    Write(target2, 0);

    auto w1 = std::make_unique<DirectoryWatch>(window, 403, target1);
    auto w2 = std::make_unique<DirectoryWatch>(window, 404, target2);
    Require(w1->Arm() && w2->Arm());
    const auto w1Token = w1->token;
    if (CreateHardLinkW(alias1.c_str(), target1.c_str(), nullptr)) {
        Pump();
        changes.clear();

        BlockingQueryContext ctx{L"alias1.txt"};
        Require(ctx.entered && ctx.release);
        struct InjectedFailure : std::exception
        {
        };
        try
        {
            IdentityHook hook(BlockingIdentityHook, &ctx, ctx.release.get());
            Write(alias1, 1);
            Require(WaitForSingleObject(ctx.entered.get(), 5000) == WAIT_OBJECT_0);

            // Off-lock proof: both unsubscribe and Arm() on the same State must complete without blocking on release.
            w1.reset();
            Require(w2->Arm());
            throw InjectedFailure{};
        }
        catch (const InjectedFailure&)
        {
            Require(ctx.released.load());
        }
        Pump(50);

        Require(std::none_of(changes.begin(), changes.end(), [&](auto c) { return c.token == w1Token; }));
        Require(changes.empty());
        Write(target2, 2);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == w2->token; }); });
    }
    w1.reset();
    w2.reset();
    Pump();
    changes.clear();

    // Last-subscriber teardown while an off-lock identity query is in flight must wait cleanly without UAF or deadlock.
    const auto soloDir = root / L"offlock-last-teardown";
    std::filesystem::create_directories(soloDir);
    const auto soloTarget = soloDir / L"solo-target.txt";
    const auto soloAlias = soloDir / L"solo-alias.txt";
    Write(soloTarget, 0);
    if (CreateHardLinkW(soloAlias.c_str(), soloTarget.c_str(), nullptr)) {
        auto solo = std::make_unique<DirectoryWatch>(window, 405, soloTarget);
        Require(solo->Arm());
        Pump();
        changes.clear();

        BlockingQueryContext ctx{L"solo-alias.txt"};
        Require(ctx.entered && ctx.release);
        {
            IdentityHook hook(BlockingIdentityHook, &ctx, ctx.release.get());
            Write(soloAlias, 1);
            Require(WaitForSingleObject(ctx.entered.get(), 5000) == WAIT_OBJECT_0);
            Write(soloDir / L"queued.txt", 2);
            Write(soloTarget, 3);
            Wait(
                []
                {
                    return !changes.empty();
                });

            Require(ctx.calls == 1);
            std::jthread releaser(
                [&]
                {
                    Sleep(25);
                    SetEvent(ctx.release.get());
                });
            solo.reset();
            releaser.join();
        }
        Require(ctx.released.load());
        Pump();
        Require(DirectoryWatch::Drain(window).empty());
    }
}
struct BenchStats {
    double medianMs = 0, p95Ms = 0, maxMs = 0;
};
BenchStats Summarize(std::vector<double> samples) {
    if (samples.empty()) return {};
    std::sort(samples.begin(), samples.end());
    const size_t n = samples.size();
    return {samples[n / 2], samples[(n * 95) / 100], samples.back()};
}
void RunContentionBenchmark() {
    const auto path = std::filesystem::temp_directory_path() / (L"MultiPad4-watch-bench-" + std::to_wstring(GetCurrentProcessId()));
    HWND window = nullptr;
    try {
        std::filesystem::remove_all(path);
        std::filesystem::create_directories(path);
        WNDCLASSW cls{}; cls.lpfnWndProc = Window; cls.hInstance = GetModuleHandleW(nullptr); cls.lpszClassName = L"MultiPad4.WatchBench";
        RegisterClassW(&cls);
        window = CreateWindowW(cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr);
        Require(window != nullptr);
        std::vector<std::filesystem::path> watchedFiles;
        for (int i = 0; i < 200; ++i) { watchedFiles.push_back(path / (std::to_wstring(i) + L".txt")); Write(watchedFiles.back(), 0); }
        std::vector<std::filesystem::path> warmNoise;
        for (int i = 0; i < 64; ++i) { warmNoise.push_back(path / (L"warm-" + std::to_wstring(i) + L".txt")); Write(warmNoise.back(), 0); }
        std::vector<std::unique_ptr<DirectoryWatch>> watches;
        for (int i = 0; i < 200; ++i) { watches.push_back(std::make_unique<DirectoryWatch>(window, i + 1, watchedFiles[i])); Require(watches.back()->Arm()); }
        auto extraFile = path / L"extra.txt"; Write(extraFile, 0);
        Pump(150); changes.clear(); messages = 0;
        for (int round = 0; round < 3; ++round) {
            // Warm up any negative cache with one pass of warmNoise writes.
            for (const auto& f : warmNoise) Write(f, round + 1);
            Pump(150); changes.clear(); messages = 0;
            for (const bool cold : {false, true})
            {
                std::atomic<size_t> noiseWrites{0};
                std::jthread writer(
                    [&](const std::stop_token& stop)
                    {
                        int iter = 0;
                        while (!stop.stop_requested())
                        {
                            if (cold)
                            {
                                const auto f = path / (L"cold-" + std::to_wstring(iter % 512) + L".txt");
                                Write(f, iter);
                                if (iter >= 512 && (iter % 64) == 0)
                                {
                                    std::error_code ec;
                                    std::filesystem::remove(
                                        path / (L"cold-" + std::to_wstring((iter - 512) % 512) + L".txt"), ec);
                                }
                            }
                            else
                            {
                                Write(warmNoise[static_cast<size_t>(iter) % warmNoise.size()], iter + 10);
                            }
                            ++iter;
                            noiseWrites.fetch_add(1, std::memory_order_relaxed);
                        }
                    });
                Sleep(20);
                std::vector<double> armMs, subUnsubMs, dispatchMs;
                for (int i = 0; i < 100; ++i) {
                    const auto t0 = std::chrono::steady_clock::now();
                    Require(watches[0]->Arm());
                    const auto t1 = std::chrono::steady_clock::now();
                    armMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                    if ((i % 10) == 0) {
                        changes.clear();
                        const auto tw0 = std::chrono::steady_clock::now();
                        Write(watchedFiles[1], i + 100);
                        WaitImmediate([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == watches[1]->token; }); });
                        dispatchMs.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - tw0).count());
                    }
                    Sleep(1);
                }
                for (int i = 0; i < 40; ++i) {
                    const auto t2 = std::chrono::steady_clock::now();
                    {
                        DirectoryWatch temp(window, 1000 + i, extraFile);
                        Require(temp.Arm());
                    }
                    const auto t3 = std::chrono::steady_clock::now();
                    subUnsubMs.push_back(std::chrono::duration<double, std::milli>(t3 - t2).count());
                    Sleep(1);
                }
                writer.request_stop();
                writer.join();
                Pump(100);
                PROCESS_MEMORY_COUNTERS_EX mem{}; mem.cb = sizeof(mem);
                K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
                const auto armS = Summarize(armMs), subS = Summarize(subUnsubMs), dispS = Summarize(dispatchMs);
                fprintf(stdout,
                    "round=%d mode=%s noise_writes=%zu arm_ms=(%.3f/%.3f/%.3f) sub_unsub_ms=(%.3f/%.3f/%.3f) dispatch_ms=(%.3f/%.3f/%.3f) peak_ws_kb=%llu private_kb=%llu\n",
                    round, cold ? "cold" : "warm", noiseWrites.load(),
                    armS.medianMs, armS.p95Ms, armS.maxMs,
                    subS.medianMs, subS.p95Ms, subS.maxMs,
                    dispS.medianMs, dispS.p95Ms, dispS.maxMs,
                    static_cast<unsigned long long>(mem.PeakWorkingSetSize / 1024),
                    static_cast<unsigned long long>(mem.PrivateUsage / 1024));
            }
        }
        // Measure cold vs warm FileIdentity query counts on unfamiliar writes.
        {
            std::atomic<size_t> totalQueries{0};
            auto countAll = [](void* raw, const std::filesystem::path&) {
                static_cast<std::atomic<size_t>*>(raw)->fetch_add(1, std::memory_order_relaxed);
            };
            IdentityHook hook(countAll, &totalQueries);
            for (const auto& f : warmNoise) Write(f, 900);
            Pump(150);
            const size_t coldQueries = totalQueries.exchange(0);
            for (int pass = 0; pass < 4; ++pass) {
                for (const auto& f : warmNoise) Write(f, 901 + pass);
                Pump(50);
            }
            const size_t warmQueries = totalQueries.exchange(0);
            fprintf(stdout, "negative_cache_probe warm_files=%zu cold_queries=%zu warm_writes=%zu warm_queries=%zu\n",
                    warmNoise.size(), coldQueries, warmNoise.size() * 4, warmQueries);
        }
        // Measure UI Arm() latency while off-lock FileIdentity queries experience 5ms disk latency.
        {
            auto slowHook = [](void* raw, const std::filesystem::path&) {
                static_cast<std::atomic<size_t>*>(raw)->fetch_add(1, std::memory_order_relaxed);
                Sleep(5);
            };
            std::atomic<size_t> slowQueries{0};
            std::vector<double> slowArmMs;
            {
                IdentityHook hook(slowHook, &slowQueries);
                std::jthread slowWriter(
                    [&](const std::stop_token& stop)
                    {
                        int idx = 0;
                        while (!stop.stop_requested())
                        {
                            Write(path / (L"slow-" + std::to_wstring(idx) + L".txt"), idx);
                            ++idx;
                            Sleep(2);
                        }
                    });
                Sleep(25);
                for (int i = 0; i < 40; ++i)
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    Require(watches[0]->Arm());
                    const auto t1 = std::chrono::steady_clock::now();
                    slowArmMs.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
                    Sleep(2);
                }
                slowWriter.request_stop();
                slowWriter.join();
                Pump(150);
            }
            const auto s = Summarize(slowArmMs);
            fprintf(stdout, "slow_query_contention slow_queries=%zu arm_ms=(%.3f/%.3f/%.3f)\n",
                    slowQueries.load(), s.medianMs, s.p95Ms, s.maxMs);
        }
        watches.clear();
        Pump(50);
        DestroyWindow(window);
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
    } catch (...) {
        if (window) DestroyWindow(window);
        std::error_code ec;
        std::filesystem::remove_all(path, ec);
        throw;
    }
}
}
int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--benchmark") == 0) {
        RunContentionBenchmark();
        return 0;
    }
    auto path = std::filesystem::temp_directory_path() / (L"MultiPad4-watch-" + std::to_wstring(GetCurrentProcessId()));
    HWND window = nullptr;
    try {
        std::filesystem::create_directories(path);
        WNDCLASSW cls{}; cls.lpfnWndProc = Window; cls.hInstance = GetModuleHandleW(nullptr); cls.lpszClassName = L"MultiPad4.WatchTests";
        Require(RegisterClassW(&cls) != 0);
        window = CreateWindowW(cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, cls.hInstance, nullptr); Require(window != nullptr);
        std::vector<std::filesystem::path> files;
        for (int i = 0; i < 200; ++i) { files.push_back(path / (std::to_wstring(i) + L".txt")); Write(files.back(), 0); }
        auto unrelated = path / L"unrelated.txt"; Write(unrelated, 0);
        DWORD beforeHandles = 0, afterHandles = 0; GetProcessHandleCount(GetCurrentProcess(), &beforeHandles);
        std::vector<std::unique_ptr<DirectoryWatch>> watches;
        for (int i = 0; i < 200; ++i) { watches.push_back(std::make_unique<DirectoryWatch>(window, i + 1, files[i])); Require(watches.back()->Arm()); }
        GetProcessHandleCount(GetCurrentProcess(), &afterHandles);
        Require(afterHandles < beforeHandles + 20);
        Pump(); changes.clear(); messages = 0;
        std::vector<std::unique_ptr<BaselineWatch>> previous;
        for (const auto& file : files) { previous.push_back(std::make_unique<BaselineWatch>(window, file)); baseline.push_back(previous.back().get()); }
        Pump(); baselineMessages = 0; attributeChecks = 0;
        std::vector<double> elapsed;
        for (int i = 1; i <= 21; ++i) {
            const auto expected = baselineMessages + 200;
            const auto start = std::chrono::steady_clock::now(); Write(unrelated, i);
            Wait([&] { return baselineMessages >= expected; });
            elapsed.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        std::sort(elapsed.begin(), elapsed.end());
        fprintf(stdout, "Paired old/new watchers same 200-file warm directory: baseline messages %zu attribute checks %zu; old write-to-dispatch ms median %.3f p95 %.3f max %.3f.\n",
            baselineMessages, attributeChecks, elapsed[10], elapsed[19], elapsed[20]);
        baseline.clear(); previous.clear(); Pump();
        Require(changes.empty() && messages == 0);
        fprintf(stdout, "200 subscriptions, directory handles shared: process handles +%lu; 21 unrelated writes: UI messages 0, document attribute checks 0.\n", afterHandles - beforeHandles);
        Write(files[73], 2); Wait([] { return !changes.empty(); });
        Require(std::all_of(changes.begin(), changes.end(), [](auto change) { return change.identity == 74; }));
        changes.clear();
        const auto survivor = watches.back()->token; watches.erase(watches.begin(), watches.end() - 1);
        Write(files[199], 3); Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == survivor; }); });
        // Rename and deletion/recreation reconcile; a live subscription remains armed.
        changes.clear(); std::filesystem::rename(files[199], path / L"renamed.txt"); Wait([] { return !changes.empty(); });
        changes.clear(); Write(files[199], 4); Wait([] { return !changes.empty(); });
        // A hard-link alias created after subscription must resolve to its document.
        const auto alias = path / L"hardlink.txt";
        if (CreateHardLinkW(alias.c_str(), files[199].c_str(), nullptr)) {
            Require(watches.back()->Arm()); Pump(); changes.clear(); Write(alias, 5); Wait([] { return !changes.empty(); });
            Require(std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == survivor; }));
        }
        // Replacing an already subscribed name with a hard link must notify both tabs.
        const auto subscribedAlias = path / L"already-open.txt"; Write(subscribedAlias, 0);
        auto aliasWatch = std::make_unique<DirectoryWatch>(window, 201, subscribedAlias); Require(aliasWatch->Arm());
        std::filesystem::remove(subscribedAlias);
        if (CreateHardLinkW(subscribedAlias.c_str(), files[199].c_str(), nullptr)) {
            // No UI pumping/rearm after relinking: lifecycle reconciliation reaches both tabs.
            changes.clear(); Write(subscribedAlias, 6);
            Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == survivor; }) &&
                std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == aliasWatch->token; }); });
            Require(aliasWatch->Arm()); Require(watches.back()->Arm()); Pump(); changes.clear();
            Write(subscribedAlias, 7);
            Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == survivor; }) &&
                std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == aliasWatch->token; }); });
        }
        // An unsubscribed alias can be relinked after its original target was opened.
        const auto originalAliasTarget = path / L"original-alias-target.txt";
        const auto newAliasTarget = path / L"new-alias-target.txt";
        const auto movingAlias = path / L"moving-alias.txt";
        Write(originalAliasTarget, 0); Write(newAliasTarget, 0);
        if (CreateHardLinkW(movingAlias.c_str(), originalAliasTarget.c_str(), nullptr)) {
            DirectoryWatch oldTargetWatch(window, 206, originalAliasTarget), newTargetWatch(window, 207, newAliasTarget);
            Require(oldTargetWatch.Arm() && newTargetWatch.Arm()); Pump(); changes.clear();
            Write(movingAlias, 1); Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == oldTargetWatch.token; }); });
            std::filesystem::remove(movingAlias); Require(CreateHardLinkW(movingAlias.c_str(), newAliasTarget.c_str(), nullptr) != FALSE);
            Pump(); Require(oldTargetWatch.Arm() && newTargetWatch.Arm()); Pump(); changes.clear();
            Write(movingAlias, 2);
            Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == newTargetWatch.token; }); });
            Require(std::none_of(changes.begin(), changes.end(), [&](auto c) { return c.token == oldTargetWatch.token; }));
        }
        // Keep failed subscribers alive while replacing their backend from the registry.
        watches.back()->FailForTest(); Require(!aliasWatch->Arm());
        auto repaired = std::make_unique<DirectoryWatch>(window, 202, files[199]); Require(repaired->Arm());
        Pump(); changes.clear(); Write(files[199], 7);
        Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == repaired->token; }); });
        Require(std::all_of(changes.begin(), changes.end(), [&](auto c) { return c.token == repaired->token; }));
        aliasWatch.reset(); watches.back() = std::move(repaired);
        // Unknown names retain case when opening identities in a case-sensitive directory.
        const auto sensitive = path / L"case-sensitive"; std::filesystem::create_directory(sensitive);
        HANDLE dir = CreateFileW(sensitive.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        FILE_CASE_SENSITIVE_INFO info{FILE_CS_FLAG_CASE_SENSITIVE_DIR};
        const bool enabled = dir != INVALID_HANDLE_VALUE && SetFileInformationByHandle(dir, FileCaseSensitiveInfo, &info, sizeof(info));
        if (dir != INVALID_HANDLE_VALUE) CloseHandle(dir);
        fprintf(stdout, "Case-sensitive directory regression: %s.\n", enabled ? "enabled" : "unavailable on this system");
        if (enabled) {
            // Distinct case-sensitive child directories must never share a backend.
            const auto lowerDirectory = sensitive / L"foo", upperDirectory = sensitive / L"FOO";
            std::filesystem::create_directory(lowerDirectory); std::filesystem::create_directory(upperDirectory);
            const auto lowerFile = lowerDirectory / L"same.txt", upperFile = upperDirectory / L"same.txt";
            Write(lowerFile, 0); Write(upperFile, 0);
            DirectoryWatch lowerWatch(window, 204, lowerFile), upperWatch(window, 205, upperFile);
            Require(lowerWatch.Arm() && upperWatch.Arm()); Pump(); changes.clear();
            Write(lowerFile, 1); Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == lowerWatch.token; }); });
            Require(std::all_of(changes.begin(), changes.end(), [&](auto c) { return c.token == lowerWatch.token; }));
            Pump(); changes.clear();
            Write(upperFile, 1); Wait([&] { return std::any_of(changes.begin(), changes.end(), [&](auto c) { return c.token == upperWatch.token; }); });
            Require(std::all_of(changes.begin(), changes.end(), [&](auto c) { return c.token == upperWatch.token; }));
            Pump(); changes.clear();
            const auto watched = sensitive / L"watched.txt", unknown = sensitive / L"lowercase.txt";
            Write(watched, 0); Write(unknown, 0);
            DirectoryWatch caseWatch(window, 203, watched); Require(caseWatch.Arm()); Pump(); changes.clear();
            Write(unknown, 1); Pump(); Require(changes.empty());
        }
        for (int i = 0; i < 50; ++i) { Write(files[199], i); auto replacement = std::make_unique<DirectoryWatch>(window, 200, files[199]); Require(replacement->Arm()); watches.back() = std::move(replacement); }
        watches.clear(); Pump(); Require(DirectoryWatch::Drain(window).empty());
        Require(DirectoryWatch::RegistrySizeForTest(window) == 0);
        for (int i = 0; i < 32; ++i) {
            const auto directory = path / (L"retired-" + std::to_wstring(i));
            std::filesystem::create_directory(directory);
            const auto file = directory / L"file.txt"; Write(file, 0);
            { DirectoryWatch watch(window, 300 + i, file); Require(watch.Arm()); }
            Require(DirectoryWatch::RegistrySizeForTest(window) == 0);
        }
        TestPostSubscriptionLinksAndNegativeCacheInvalidation(window, path);
        TestOverflowRescanAndLostEventRecovery(window, path);
        TestUnsubscribeWhileOffLockQueryInFlight(window, path);
        TestCoalescedQueries(window, path);
        TestReplacedPendingLink(window, path);
        Require(DirectoryWatch::RegistrySizeForTest(window) == 0);
        DestroyWindow(window); std::filesystem::remove_all(path);
        puts("Shared watcher filename routing, last-subscriber lifetime, rename/recreate, aliases, off-lock queries, negative cache and teardown passed."); return 0;
    } catch (const std::exception& e) {
        fprintf(stderr, "%s\n", e.what()); if (window) DestroyWindow(window);
        std::error_code error; std::filesystem::remove_all(path, error); return 1;
    }
}
