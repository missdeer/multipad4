#include "../src/win32/Application.h"
#include "../src/win32/MainFrame.h"
#include <windows.h>
#include <psapi.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <new>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
std::atomic<bool> gTrackAllocs{false};
std::atomic<uint64_t> gAllocCount{0};
std::atomic<uint64_t> gAllocBytes{0};

struct AllocStats {
    uint64_t count = 0;
    uint64_t bytes = 0;
};

template <class Fn> AllocStats MeasureAllocs(Fn&& fn) {
    gAllocCount.store(0, std::memory_order_relaxed);
    gAllocBytes.store(0, std::memory_order_relaxed);
    gTrackAllocs.store(true, std::memory_order_seq_cst);
    struct StopTracking
    {
        ~StopTracking()
        {
            gTrackAllocs.store(false, std::memory_order_seq_cst);
        }
    } stop;
    fn();
    return {gAllocCount.load(std::memory_order_relaxed), gAllocBytes.load(std::memory_order_relaxed)};
}
} // namespace

void* operator new(std::size_t size) {
    if (gTrackAllocs.load(std::memory_order_relaxed)) {
        gAllocCount.fetch_add(1, std::memory_order_relaxed);
        gAllocBytes.fetch_add(size, std::memory_order_relaxed);
    }
    void* ptr = std::malloc(size ? size : 1);
    if (!ptr) throw std::bad_alloc();
    return ptr;
}
void* operator new[](std::size_t size) {
    return ::operator new(size);
}
void operator delete(void* ptr) noexcept {
    std::free(ptr);
}
void operator delete(void* ptr, std::size_t) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr) noexcept {
    std::free(ptr);
}
void operator delete[](void* ptr, std::size_t) noexcept {
    std::free(ptr);
}

namespace {
const char* StrategyName(FastFileView::SeekStrategy s) {
    switch (s) {
    case FastFileView::SeekStrategy::Baseline:
        return "baseline";
    case FastFileView::SeekStrategy::ILoader:
        return "iloader";
    case FastFileView::SeekStrategy::DualDocument:
        return "dual_document";
    }
    return "unknown";
}

struct SeekRoundResult {
    double totalMs = 0;
    double medianMs = 0;
    double p95Ms = 0;
    double maxMs = 0;
    uint64_t allocCount = 0;
    uint64_t allocBytes = 0;
    uint64_t configureLexerCalls = 0;
    uint64_t stagingWindowCreations = 0;
    uint64_t loaderCreations = 0;
    uint64_t documentAllocations = 0;
    size_t privateKiB = 0;
    size_t peakWorkingKiB = 0;
};

void RunBenchmark(MainFrame& frame, const std::filesystem::path& reportPath) {
    const auto dir =
        std::filesystem::temp_directory_path() / (L"MultiPad4-seek-bench-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(dir);
    struct Cleanup {
        std::filesystem::path dir;
        ~Cleanup() {
            std::error_code ec;
            std::filesystem::remove_all(dir, ec);
        }
    } cleanup{dir};

    const auto utf8Path = dir / L"bench-320m.cpp";
    {
        const std::string line =
            "int sample_value_0123456789 = 42; // benchmark line padding " + std::string(180, 'x') + "\r\n";
        const size_t targetBytes = 320ULL * 1024 * 1024;
        const size_t repeats = targetBytes / line.size();
        std::ofstream out(utf8Path, std::ios::binary);
        for (size_t i = 0; i < repeats; ++i)
            out.write(line.data(), static_cast<std::streamsize>(line.size()));
        out << "last_line_marker\r\n";
    }

    const auto utf16Path = dir / L"bench-310m-utf16.txt";
    {
        std::string chunk;
        for (int i = 0; i < 4096; ++i)
            chunk += "中😀 line " + std::to_string(i) + " payload\r\n";
        const auto encodedChunk = files::Encode({chunk, files::Encoding::Utf16LEPlain});
        std::ofstream out(utf16Path, std::ios::binary);
        out.write("\xFF\xFE", 2);
        const size_t targetBytes = 310ULL * 1024 * 1024;
        for (size_t written = 2; written < targetBytes; written += encodedChunk.size())
            out.write(encodedChunk.data(), static_cast<std::streamsize>(encodedChunk.size()));
    }

    frame.ShowWindow(SW_SHOWNORMAL);
    frame.UpdateWindow();

    std::ofstream csv(reportPath);
    auto emit = [&](const std::string& line) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
        if (csv) {
            csv.write(line.data(), static_cast<std::streamsize>(line.size()));
            csv.flush();
        }
    };

    emit("kind,corpus,strategy,round,total_ms,median_ms,p95_ms,max_ms,allocs,alloc_bytes,configure_calls,temp_hwnds,loaders,doc_allocs,private_kib,peak_ws_kib\n");

    const FastFileView::SeekStrategy strategies[] = {
        FastFileView::SeekStrategy::Baseline,
        FastFileView::SeekStrategy::ILoader,
        FastFileView::SeekStrategy::DualDocument,
    };

    auto benchCorpus = [&](const char* corpusName, const std::filesystem::path& filePath,
                           std::optional<files::Encoding> forced, bool withPaint) {
        constexpr int seekCount = 200;
        // NOLINTNEXTLINE(bugprone-random-generator-seed) All passes must use the original seek sequence.
        std::mt19937_64 rng(20261203ULL);
        const auto fileSize = std::filesystem::file_size(filePath);
        std::vector<large::Position> offsets;
        offsets.reserve(seekCount);
        for (int i = 0; i < seekCount; ++i) {
            if (i % 4 == 0)
                offsets.push_back((static_cast<large::Position>(i) * 1048576ULL) % fileSize);
            else
                offsets.push_back(rng() % fileSize);
        }

        auto openView = [&]
        {
            EditorDocument::LoadTestHooks::ResetCounters();
            FastFileView::SeekTestHooks::ResetCounters();

            if (!frame.Open(filePath, forced))
            {
                throw std::runtime_error("Failed to open benchmark file.");
            }
            auto* doc = frame.Active();
            if (!doc || !doc->FastView())
            {
                throw std::runtime_error("Expected FastView for benchmark file.");
            }
            auto& view = *doc->fastView;
            frame.MDIMaximize(frame.tabs.GetPageHWND(frame.tabs.GetActivePage()));
            frame.UpdateLayout();
            RedrawWindow(frame, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);

            // Warm the page cache and dual buffers on initial seeks, then reset counters.
            view.Seek(0);
            view.Seek(fileSize / 2);
            UpdateWindow(doc->hwnd);
            EditorDocument::LoadTestHooks::ResetCounters();
            FastFileView::SeekTestHooks::ResetCounters();
            return doc;
        };
        auto closeView = [&]
        {
            if (!frame.Close(frame.tabs.GetActivePage(), false))
            {
                throw std::runtime_error("Failed to close benchmark document.");
            }
        };
        auto seek = [&](EditorDocument& doc, large::Position offset)
        {
            doc.fastView->Seek(offset);
            if (withPaint)
            {
                UpdateWindow(doc.hwnd);
            }
        };

        for (int round = -1; round < 5; ++round)
        {
            for (int idx = 0; idx < 3; ++idx)
            {
                const auto strategy = strategies[(round >= 0 && round % 2) ? (2 - idx) : idx];
                FastFileView::SeekTestHooks::strategy = strategy;
                // Replay the same offsets from a freshly opened, equally warmed document for each pass.
                AllocStats allocs;
                if (round >= 0)
                {
                    auto* probe = openView();
                    allocs = MeasureAllocs(
                        [&]
                        {
                            for (const auto offset : offsets)
                            {
                                seek(*probe, offset);
                            }
                        });
                    closeView();
                }
                auto* doc = openView();
                std::vector<double> samples;
                samples.reserve(seekCount);
                const auto startAll = std::chrono::steady_clock::now();
                for (const auto offset : offsets)
                {
                    const auto t0 = std::chrono::steady_clock::now();
                    seek(*doc, offset);
                    const double ms =
                        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                    samples.push_back(ms);
                }
                const double totalMs =
                    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startAll).count();

                PROCESS_MEMORY_COUNTERS_EX mem{};
                mem.cb = sizeof(mem);
                GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));

                std::sort(samples.begin(), samples.end());
                SeekRoundResult r;
                r.totalMs = totalMs;
                r.medianMs = samples[samples.size() / 2];
                r.p95Ms = samples[static_cast<size_t>(samples.size() * 0.95)];
                r.maxMs = samples.back();
                r.allocCount = allocs.count;
                r.allocBytes = allocs.bytes;
                r.configureLexerCalls = EditorDocument::LoadTestHooks::configureLexerCalls;
                r.stagingWindowCreations = EditorDocument::LoadTestHooks::stagingWindowCreations;
                r.loaderCreations = EditorDocument::LoadTestHooks::loaderCreations;
                r.documentAllocations = EditorDocument::LoadTestHooks::documentAllocations;
                r.privateKiB = mem.PrivateUsage / 1024;
                r.peakWorkingKiB = mem.PeakWorkingSetSize / 1024;

                if (round >= 0) {
                    char buf[512]{};
                    std::snprintf(buf, sizeof(buf),
                                  "%s,%s,%s,%d,%.3f,%.4f,%.4f,%.4f,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%zu\n",
                                  withPaint ? "seek_paint" : "seek_only", corpusName, StrategyName(strategy), round,
                                  r.totalMs, r.medianMs, r.p95Ms, r.maxMs, r.allocCount, r.allocBytes,
                                  r.configureLexerCalls, r.stagingWindowCreations, r.loaderCreations,
                                  r.documentAllocations, r.privateKiB, r.peakWorkingKiB);
                    emit(buf);
                }
                closeView();
            }
        }
    };

    benchCorpus("utf8_320m", utf8Path, files::Encoding::Utf8, false);
    benchCorpus("utf8_320m", utf8Path, files::Encoding::Utf8, true);
    benchCorpus("utf16le_310m", utf16Path, files::Encoding::Utf16LE, false);
    benchCorpus("utf16le_310m", utf16Path, files::Encoding::Utf16LE, true);

    // Measure EditorDocument::LoadFile with transactional ILoader on 320 MiB UTF-8.
    const auto utf8Size = std::filesystem::file_size(utf8Path);
    auto newDocument = [&]
    {
        auto* doc = frame.NewDocument();
        if (!doc)
        {
            throw std::runtime_error("Failed to create document for LoadFile benchmark.");
        }
        doc->path = utf8Path;
        EditorDocument::LoadTestHooks::ResetCounters();
        return doc;
    };
    auto validateLength = [&](EditorDocument& doc)
    {
        if (doc.Send(SCI_GETLENGTH) != static_cast<LRESULT>(utf8Size))
        {
            throw std::runtime_error("LoadFile benchmark length mismatch.");
        }
    };
    auto closeDocument = [&](EditorDocument& doc)
    {
        doc.Send(SCI_SETSAVEPOINT);
        doc.encodingDirty = false;
        if (!frame.Close(frame.tabs.GetActivePage(), false))
        {
            throw std::runtime_error("Failed to close LoadFile benchmark document.");
        }
    };
    for (int round = -1; round < 5; ++round)
    {
        AllocStats allocs;
        if (round >= 0)
        {
            auto* probe = newDocument();
            allocs = MeasureAllocs(
                [&]
                {
                    probe->LoadFile(utf8Path, {}, files::Encoding::Utf8);
                });
            validateLength(*probe);
            closeDocument(*probe);
        }
        auto* doc = newDocument();
        const auto t0 = std::chrono::steady_clock::now();
        doc->LoadFile(utf8Path, {}, files::Encoding::Utf8);
        const double totalMs =
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        validateLength(*doc);
        PROCESS_MEMORY_COUNTERS_EX mem{};
        mem.cb = sizeof(mem);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mem), sizeof(mem));
        if (round >= 0) {
            char buf[512]{};
            std::snprintf(buf, sizeof(buf),
                          "loadfile,utf8_320m,iloader,%d,%.3f,%.3f,%.3f,%.3f,%llu,%llu,%llu,%llu,%llu,%llu,%zu,%zu\n",
                          round, totalMs, doc->loadMetrics.insertion, doc->loadMetrics.readDecode,
                          doc->loadMetrics.configure, allocs.count, allocs.bytes,
                          EditorDocument::LoadTestHooks::configureLexerCalls,
                          EditorDocument::LoadTestHooks::stagingWindowCreations,
                          EditorDocument::LoadTestHooks::loaderCreations,
                          EditorDocument::LoadTestHooks::documentAllocations, mem.PrivateUsage / 1024,
                          mem.PeakWorkingSetSize / 1024);
            emit(buf);
        }
        closeDocument(*doc);
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int count = 0;
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    auto args = arguments.get();
    std::filesystem::path reportPath = count >= 2 ? args[1] : L"tmp/fast-view-seek-benchmark.csv";
    if (!reportPath.parent_path().empty()) std::filesystem::create_directories(reportPath.parent_path());

    ApplicationStartup startup;
    startup.isolated = true;
    startup.pluginsEnabled = false;
    startup.run = [&](MainFrame& frame) {
        int result = 0;
        try {
            RunBenchmark(frame, reportPath);
        } catch (const std::exception& error) {
            std::fprintf(stderr, "%s\n", error.what());
            result = 4;
        }
        if (frame.IsWindow()) frame.DestroyWindow();
        return result;
    };
    return RunApplication(instance, show, startup);
}
