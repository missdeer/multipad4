#include "../plugins/LSPClient/Transport.h"
#include "AsyncBaselineResources.h"
#include "FileIO.h"
#include "FileSearch.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <psapi.h>
#include <shellapi.h>
#include <tlhelp32.h>

namespace {
using Clock = std::chrono::steady_clock;
double Ms(Clock::time_point start) {
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}
void Require(bool value) {
    if (!value) throw std::runtime_error("Baseline correctness/API check failed");
}
using baseline::Resources;
Resources Sample(bool switches = false) {
    static baseline::ResourceCounter resources;
    return resources.Sample(switches);
}
void ResourceRow(const char* phase, int servers, int run, double elapsed, const Resources& before) {
    const auto after = Sample();
    std::cout << phase << ',' << servers << ',' << run << ',' << elapsed << ',' << baseline::CpuDelta(before, after)
              << ',' << after.threads << ',' << after.privateBytes << ',' << after.workingSet << ','
              << (after.contextSwitches < 0 ? -1 : after.contextSwitches - before.contextSwitches) << ','
              << after.observerCpuMs << '\n';
}
using ProcessHandle = std::unique_ptr<void, decltype(&CloseHandle)>;
std::vector<ProcessHandle> HoldChildren(size_t expected, const wchar_t* executable) {
    const HANDLE raw = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    Require(raw != INVALID_HANDLE_VALUE);
    ProcessHandle snapshot(raw, &CloseHandle);
    std::vector<ProcessHandle> children;
    const auto filename = std::filesystem::path(executable).filename();
    PROCESSENTRY32W entry{sizeof(entry)};
    Require(Process32FirstW(snapshot.get(), &entry) != FALSE);
    do {
        if (entry.th32ParentProcessID == GetCurrentProcessId() && _wcsicmp(entry.szExeFile, filename.c_str()) == 0) {
            ProcessHandle child(OpenProcess(SYNCHRONIZE, FALSE, entry.th32ProcessID), &CloseHandle);
            Require(child != nullptr);
            children.push_back(std::move(child));
        }
    } while (Process32NextW(snapshot.get(), &entry));
    Require(GetLastError() == ERROR_NO_MORE_FILES && children.size() == expected);
    return children;
}
int Server() {
    const auto input = GetStdHandle(STD_INPUT_HANDLE), output = GetStdHandle(STD_OUTPUT_HANDLE);
    lsp::Decoder decoder;
    char bytes[4096];
    DWORD count = 0;
    while (ReadFile(input, bytes, sizeof(bytes), &count, nullptr) && count) {
        decoder.Feed({bytes, count}, [&](lsp::Json request) {
            const int n = request.at("params").at("count").get<int>();
            Require(n > 0 && n <= 500);
            std::string wire;
            for (int i = 0; i < n; ++i)
                wire += lsp::Frame({{"jsonrpc", "2.0"}, {"id", request.at("id")}, {"result", i}});
            size_t offset = 0;
            while (offset < wire.size()) {
                DWORD written = 0;
                Require(WriteFile(output, wire.data() + offset, static_cast<DWORD>(wire.size() - offset), &written,
                                  nullptr) &&
                        written);
                offset += written;
            }
        });
    }
    return 0;
}
void LspBaseline() {
    wchar_t exe[32768]{};
    Require(GetModuleFileNameW(nullptr, exe, 32768) != 0);
    const auto command = lsp::Quote(exe) + L" --server";
    MSG message{};
    PeekMessageW(&message, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    const DWORD uiThread = GetCurrentThreadId();
    constexpr UINT deliver = WM_APP + 220;
    std::cout << "phase,servers,run,wall_ms,cpu_ms,threads,private_bytes,working_set,context_switches_observed,"
                 "observer_cpu_ms\n";
    for (int count : {1, 3, 8}) {
        std::vector<std::unique_ptr<lsp::Transport>> servers;
        servers.reserve(static_cast<size_t>(count));
        for (int i = 0; i < count; ++i)
            servers.push_back(std::make_unique<lsp::Transport>(
                command, std::filesystem::path(exe).parent_path(), std::filesystem::path{},
                [uiThread] { PostThreadMessageW(uiThread, deliver, 0, 0); }));
        auto receive = [&](int expected, int id) {
            int got = 0;
            const auto deadline = GetTickCount64() + 10000;
            while (got < expected) {
                const auto now = GetTickCount64();
                Require(now < deadline);
                const auto wait =
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(deadline - now), QS_ALLINPUT);
                Require(wait == WAIT_OBJECT_0);
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    if (message.message == deliver)
                        for (auto& server : servers) {
                            for (const auto& reply : server->Poll()) {
                                Require(reply.at("id") == id);
                                ++got;
                            }
                            Require(server->Error().empty());
                        }
                }
            }
            Require(got == expected);
        };
        auto send = [&](int n, int id) {
            for (auto& server : servers)
                server->Send({{"jsonrpc", "2.0"}, {"id", id}, {"method", "bench/echo"}, {"params", {{"count", n}}}});
            receive(n * count, id);
        };
        send(1, -1);
        const auto contextBefore = Sample(true);
        const auto contextStart = Clock::now();
        for (int run = 0; run < 1; ++run) {
            auto before = Sample();
            auto start = Clock::now();
            const auto idleDeadline = GetTickCount64() + 1000;
            while (GetTickCount64() < idleDeadline) {
                const auto now = GetTickCount64();
                if (now >= idleDeadline) break;
                const auto remaining = idleDeadline - now;
                const auto wait =
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, static_cast<DWORD>(remaining), QS_ALLINPUT);
                Require(wait == WAIT_TIMEOUT || wait == WAIT_OBJECT_0);
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    for (auto& server : servers) {
                        Require(server->Poll().empty());
                        Require(server->Error().empty());
                    }
                }
            }
            ResourceRow("idle", count, run, Ms(start), before);
            for (int n : {1, 500}) {
                before = Sample();
                start = Clock::now();
                for (int i = 0; i < 20; ++i) {
                    const auto request = Clock::now();
                    send(n, run * 1000 + i);
                    std::cout << "delivery," << count << ',' << run << ',' << n << ',' << i << ',' << Ms(request)
                              << '\n';
                }
                ResourceRow(n == 1 ? "interactive" : "batch", count, run, Ms(start), before);
            }
        }
        const auto contextWall = Ms(contextStart);
        const auto contextAfter = Sample(true);
        std::cerr << "--lsp" << count << ',' << contextWall << ',' << baseline::CpuDelta(contextBefore, contextAfter)
                  << ',' << contextAfter.contextSwitches - contextBefore.contextSwitches << ',' << contextAfter.threads
                  << ',' << contextAfter.privateBytes << ',' << contextAfter.workingSet << ','
                  << contextAfter.observerCpuMs << '\n';
        const auto children = HoldChildren(servers.size(), exe);
        auto before = Sample();
        auto start = Clock::now();
        servers.clear();
        // Cancellation completion does not establish that a child process has exited.
        for (const auto& child : children)
            Require(WaitForSingleObject(child.get(), 10000) == WAIT_OBJECT_0);
        ResourceRow("exit", count, 0, Ms(start), before);
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        }
    }
}
void SearchBaseline(const std::filesystem::path& root) {
    std::cout << "cancel,run,ui_return_ms,operation_complete_ms,retirement_observed_ms,payload_alive_at_ui_return\n";
    for (int run = 0; run < 3; ++run) {
        auto permit = work::TrySearchPermit();
        Require(permit != nullptr);
        struct Completion {
            std::atomic<bool> entered{false};
            std::atomic<double> completed{0};
        };
        auto completion = std::make_shared<Completion>();
        auto payload = std::make_shared<std::vector<char>>(1024 * 1024, 'x');
        const std::weak_ptr weak(payload);
        const auto origin = Clock::now();
        work::SearchTask<void> task(permit, [completion, origin, payload](const auto&) {
            completion->entered = true;
            Sleep(50); // Controlled uninterruptible operation, not an SMB simulation.
            Require(payload->back() == 'x');
            completion->completed = Ms(origin);
        });
        payload.reset();
        while (!completion->entered)
            Sleep(1);
        const auto cancelAt = Ms(origin);
        task.Reset();
        const auto returned = Ms(origin) - cancelAt;
        const bool alive = !weak.expired();
        const auto deadline = GetTickCount64() + 10000;
        while (permit->callbacks.load() != 0) {
            Require(GetTickCount64() < deadline);
            Sleep(1);
        }
        Require(weak.expired() && completion->completed.load() > 0);
        std::cout << "cancel," << run << ',' << returned << ',' << completion->completed.load() - cancelAt << ','
                  << Ms(origin) - cancelAt << ',' << alive << '\n';
    }
    std::filesystem::create_directories(root);
    for (int i = 0; i < 128; ++i)
        files::WriteAtomic(root / (std::to_wstring(i) + L".txt"), {"needle\n"});
    std::cout << "search,run,total_ms,queue_wait_worker_ms,publish_calls,max_queue_count,max_queue_bytes,cpu_ms,"
                 "threads,private_bytes,working_set,context_switches_observed,observer_cpu_ms,worker_ms,wait_fraction,"
                 "enumerate_ms,"
                 "open_ms,read_ms,validate_ms,decode_ms,consumer_ms,peak_workers,peak_queue_count,peak_queue_bytes,"
                 "sampled_peak_private_bytes,sampled_peak_working_set,sampling_count\n";
    for (int run = 0; run < 1; ++run) {
        baseline::MemorySampler memorySampler;
        files::testing::queueWaitNs = 0;
        files::testing::publishCalls = 0;
        files::testing::workerNs = 0;
        files::testing::enumerateNs = 0;
        files::testing::openNs = 0;
        files::testing::readNs = 0;
        files::testing::validationNs = 0;
        files::testing::decodeNs = 0;
        files::testing::consumerNs = 0;
        files::testing::pageFaults = 0;
        files::testing::peakWorkers = 0;
        files::testing::peakQueueCount = 0;
        files::testing::peakQueueBytes = 0;
        files::DirectorySearchOptions options;
        options.root = root;
        auto before = Sample();
        const auto start = Clock::now();
        files::FileSearch search(options, {L"needle", false, true});
        files::FileSearchResult result;
        size_t got = 0, maxCount = 0, maxBytes = 0;
        const auto deadline = GetTickCount64() + 10000;
        while (!search.Done() || search.HasQueuedResults()) {
            Require(GetTickCount64() < deadline);
            maxCount = (std::max)(maxCount, search.QueuedCount());
            maxBytes = (std::max)(maxBytes, search.QueuedBytes());
            if (search.Poll(result)) {
                Require(result.archive && result.archive->Count() == 1);
                ++got;
            }
            Sleep(1); // Deliberately slow consumer to expose queue backpressure.
        }
        const auto searchMs = Ms(start);
        Require(got == 128 && search.Errors() == 0);
        Require(files::testing::activeWorkers.load() == 0);
        memorySampler.Stop();
        const auto after = Sample();
        std::cout << "search," << run << ',' << searchMs << ',' << files::testing::queueWaitNs.load() / 1000000.0 << ','
                  << files::testing::publishCalls.load() << ',' << maxCount << ',' << maxBytes << ','
                  << baseline::CpuDelta(before, after) << ',' << after.threads << ',' << after.privateBytes << ','
                  << after.workingSet << ','
                  << (after.contextSwitches < 0 ? -1 : after.contextSwitches - before.contextSwitches) << ','
                  << after.observerCpuMs << ',' << files::testing::workerNs.load() / 1000000.0 << ','
                  << static_cast<double>(files::testing::queueWaitNs.load()) / files::testing::workerNs.load() << ','
                  << files::testing::enumerateNs.load() / 1000000.0 << ',' << files::testing::openNs.load() / 1000000.0
                  << ',' << files::testing::readNs.load() / 1000000.0 << ','
                  << files::testing::validationNs.load() / 1000000.0 << ','
                  << files::testing::decodeNs.load() / 1000000.0 << ',' << files::testing::consumerNs.load() / 1000000.0
                  << ',' << files::testing::peakWorkers.load() << ',' << files::testing::peakQueueCount.load() << ','
                  << files::testing::peakQueueBytes.load() << ',' << memorySampler.privateBytes.load() << ','
                  << memorySampler.workingSet.load() << ',' << memorySampler.samples.load() << '\n';
    }
}
void CancelFilesBaseline(const std::filesystem::path& root) {
    std::cout << "run,ui_return_ms,workers_complete_ms,permit_retired_observed_ms,peak_private_bytes,peak_working_set,"
                 "operation_already_complete\n";
    for (int run = 0; run < 1; ++run) {
        baseline::MemorySampler memorySampler;
        files::testing::lastWorkerEndNs = 0;
        files::DirectorySearchOptions options;
        options.root = root;
        auto search = std::make_unique<files::FileSearch>(options, large::SearchOptions{L"baseline|caf", true, false});
        auto permit = search->WorkerPermit();
        Require(permit != nullptr);
        const std::weak_ptr retired(permit);
        const auto admissionDeadline = GetTickCount64() + 10000;
        while (files::testing::activeWorkers.load() == 0) {
            Require(GetTickCount64() < admissionDeadline && !search->Done());
            Sleep(1);
        }
        const auto started = Clock::now();
        search.reset();
        const auto returned = Ms(started);
        const auto deadline = GetTickCount64() + 10000;
        while (permit->callbacks.load() != 0) {
            Require(GetTickCount64() < deadline);
            Sleep(1);
        }
        const auto finished = files::testing::lastWorkerEndNs.load();
        Require(finished != 0);
        const auto startNs = std::chrono::duration_cast<std::chrono::nanoseconds>(started.time_since_epoch()).count();
        permit.reset();
        while (!retired.expired()) {
            Require(GetTickCount64() < deadline);
            Sleep(1);
        }
        const auto retiredMs = Ms(started);
        memorySampler.Stop();
        std::cout << run << ',' << returned << ',' << (std::max)(0LL, finished - startNs) / 1000000.0 << ','
                  << retiredMs << ',' << memorySampler.privateBytes.load() << ',' << memorySampler.workingSet.load()
                  << ',' << (finished < startNs) << '\n';
    }
}
void FileBaseline(const std::filesystem::path& root) {
    std::filesystem::create_directories(root);
    std::cout << "encoding,run,total_ms,open_ms,read_ms,probe_ms,validate_ms,decode_ms,consume_ms,first_consumer_ms,"
                 "source_bytes,delivered_bytes,faults,cpu_ms,threads,private_bytes,working_set,context_switches_"
                 "observed,observer_cpu_ms\n";
    for (int kind = 0; kind < 4; ++kind) {
        std::string text;
        const std::string line = kind == 0 ? "ascii baseline line\r\n" : "caf\xc3\xa9 \xe4\xb8\xad\r\n";
        for (int i = 0; i < 1000000; ++i)
            text += line;
        if (kind == 3) {
            text.clear();
            for (int i = 0; i < 1000000; ++i)
                text += "caf\xc3\xa9\r\n";
        }
        const auto encoding = kind < 2 ? files::Encoding::Utf8 : kind == 2 ? files::Encoding::Utf16LE : files::Latin1;
        const auto path = root / (std::to_wstring(kind) + L".txt");
        files::WriteAtomic(path, {text, encoding});
        for (int run = -1; run < 1; ++run) {
            files::ReadStats stats;
            std::string result;
            result.reserve(text.size());
            const auto before = Sample();
            const auto start = Clock::now();
            double first = -1;
            files::ReadChunks(
                path,
                [&](std::string_view part) {
                    if (first < 0) first = Ms(start);
                    result.append(part);
                },
                {}, encoding, &stats);
            const auto after = Sample();
            Require(result == text);
            if (run >= 0)
                std::cout << kind << ',' << run << ',' << stats.totalMs << ',' << stats.mappingMs << ','
                          << stats.copyOrReadMs << ',' << stats.probeMs << ',' << stats.validationMs << ','
                          << stats.decodeMs << ',' << stats.callbackMs << ',' << first << ',' << stats.sourceBytes
                          << ',' << stats.deliveredBytes << ',' << stats.pageFaults << ','
                          << baseline::CpuDelta(before, after) << ',' << after.threads << ',' << after.privateBytes
                          << ',' << after.workingSet << ','
                          << (after.contextSwitches < 0 ? -1 : after.contextSwitches - before.contextSwitches) << ','
                          << after.observerCpuMs << '\n';
        }
    }
}
} // namespace
int main() {
    try {
        int argc = 0;
        std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &argc),
                                                                  LocalFree);
        Require(arguments != nullptr);
        auto argv = arguments.get();
        if (argc == 2 && std::wstring_view(argv[1]) == L"--server") return Server();
        std::cerr << "workload,wall_ms,cpu_tree_ms,context_switches_observed,threads_tree,private_tree_bytes,working_"
                     "set_tree_bytes,observer_cpu_ms\n";
        const auto workloadBefore = Sample(true);
        const auto workloadStart = Clock::now();
        if (argc == 3 && std::wstring_view(argv[1]) == L"--cancel-files")
            CancelFilesBaseline(argv[2]);
        else if (argc == 3 && std::wstring_view(argv[1]) == L"--search")
            SearchBaseline(argv[2]);
        else if (argc == 3 && std::wstring_view(argv[1]) == L"--files")
            FileBaseline(argv[2]);
        else {
            Require(argc == 1);
            LspBaseline();
        }
        const auto workloadMs = Ms(workloadStart);
        const auto workloadAfter = Sample(true);

        std::cerr << (argc > 1 ? files::ToUtf8(argv[1]) : "--lsp") << ',' << workloadMs << ','
                  << baseline::CpuDelta(workloadBefore, workloadAfter) << ','
                  << workloadAfter.contextSwitches - workloadBefore.contextSwitches << ',' << workloadAfter.threads
                  << ',' << workloadAfter.privateBytes << ',' << workloadAfter.workingSet << ','
                  << workloadAfter.observerCpuMs << '\n';
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
