#include "FileSearch.h"
#include <windows.h>
#include <chrono>
#include <iostream>
#include <map>
#include <source_location>
#include <stdexcept>
#include <thread>
#include <psapi.h>
#include <shlwapi.h>
#include <atomic>
#include <fstream>

void Check(bool value, std::source_location where = std::source_location::current()) {
    if (!value) throw std::runtime_error("File search regression at line " + std::to_string(where.line()));
}
using Results = std::map<std::filesystem::path, files::FileSearchResult>;
Results Collect(files::DirectorySearchOptions options, large::SearchOptions pattern,
    std::vector<std::filesystem::path> open = {}) {
    files::FileSearch search(options, pattern, std::move(open));
    Results results;
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!search.Done()) {
        files::FileSearchResult result;
        while (search.Poll(result)) { Check(!results.contains(result.path)); results.emplace(result.path, std::move(result)); }
        Check(std::chrono::steady_clock::now() < deadline);
        std::this_thread::yield();
    }
    if (search.Errors()) std::cerr << "Search errors: " << search.Errors() << " pattern=" << files::ToUtf8(pattern.pattern) << " filter=" << files::ToUtf8(options.filter) << "\n"; Check(search.Errors() == 0); return results;
}
std::vector<large::SearchHit> Hits(const files::FileSearchResult& result) { return result.archive->Page(0, result.archive->Count()); }
std::string Text(const files::FileSearchResult& result) { return large::Document::Read(*result.snapshot, 0, static_cast<size_t>(large::Document::Size(*result.snapshot))); }
int main(int argc, char** argv) {
    const auto root = std::filesystem::temp_directory_path() / (L"MultiPad4-file-search-" + std::to_wstring(GetCurrentProcessId()));
    try {
        if (argc > 1) {
            std::filesystem::create_directories(root);
            std::vector<std::filesystem::path> paths, open;
            for (int i = 0; i < 2000; ++i) { auto file = root / (std::to_wstring(i) + L".txt"); files::WriteAtomic(file, {"needle"}); paths.push_back(file); if (i < 128) open.push_back(file); }
            const std::string mode = argv[1];
            if (mode == "walk-baseline" || mode == "walk-optimized") {
                const auto begin = std::chrono::steady_clock::now(); size_t count = 0, attributes = 0;
                if (mode == "walk-baseline") {
                    for (const auto& entry : std::filesystem::directory_iterator(root)) {
                        const auto data = GetFileAttributesW(entry.path().c_str()); ++attributes;
                        if (data != INVALID_FILE_ATTRIBUTES && !(data & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) && entry.is_regular_file() && PathMatchSpecW(entry.path().filename().c_str(), L"*.txt")) ++count;
                    }
                } else {
                    files::SearchWalker walker({root, L"*.txt"}); std::atomic<bool> cancel{false}; size_t errors = 0;
                    while (walker.Next(cancel, errors)) ++count; Check(errors == 0);
                }
                std::cout << mode << ",files=" << count << ",elapsed_ms=" << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count() << ",extra_attribute_queries=" << attributes << "\n";
                Check(count == 2000); std::filesystem::remove_all(root); return 0;
            }
            if (mode == "walker") {
                files::SearchWalker walker({root, L"*.txt"}); std::atomic<bool> cancel{false};
                std::mutex mutex; std::atomic<size_t> files{0}, failures{0}; std::atomic<long long> waitNs{0}, holdNs{0};
                const auto begin = std::chrono::steady_clock::now(); std::vector<std::thread> workers;
                for (int i = 0; i < 8; ++i) workers.emplace_back([&] {
                    for (;;) {
                        const auto before = std::chrono::steady_clock::now(); std::unique_lock lock(mutex);
                        const auto acquired = std::chrono::steady_clock::now(); size_t errors = 0;
                        auto path = walker.Next(cancel, errors); const auto after = std::chrono::steady_clock::now(); lock.unlock();
                        waitNs.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(acquired-before).count());
                        holdNs.fetch_add(std::chrono::duration_cast<std::chrono::nanoseconds>(after-acquired).count()); failures += errors;
                        if (!path) break;
                        Check(files::Read(*path).utf8 == "needle"); ++files;
                    }
                });
                for (auto& worker : workers) worker.join();
                std::cout << "walker,files=" << files << ",workers=8,elapsed_ms=" << std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-begin).count()
                    << ",aggregate_lock_wait_ms=" << waitNs.load()/1e6 << ",aggregate_lock_hold_ms=" << holdNs.load()/1e6 << ",errors=" << failures << "\n";
                Check(files == 2000 && failures == 0); std::filesystem::remove_all(root); return 0;
            }
            const bool baseline = mode == "baseline";
            FILETIME created{}, exited{}, kernelStart{}, userStart{}, kernelEnd{}, userEnd{};
            GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernelStart, &userStart);
            auto begin = std::chrono::steady_clock::now(); size_t matches = 0, calls = 0, comparisons = 0;
            if (baseline) {
                for (const auto& path : paths) for (const auto& item : open) { ++calls; ++comparisons; std::error_code error; if (std::filesystem::equivalent(item, path, error)) { ++matches; break; } }
            } else {
                files::OpenFileIndex index(open); calls += open.size();
                for (const auto& path : paths) { ++calls; if (index.Find(path)) { ++matches; ++comparisons; } }
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - begin).count();
            GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernelEnd, &userEnd);
            auto ticks = [](FILETIME t) { return (static_cast<unsigned long long>(t.dwHighDateTime) << 32) | t.dwLowDateTime; };
            const auto cpu = (ticks(kernelEnd) + ticks(userEnd) - ticks(kernelStart) - ticks(userStart)) / 10000.0;
            PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory); K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
            std::cout << argv[1] << ",cpu_ms=" << cpu << ",peak_private=" << memory.PeakPagefileUsage << ",files=2000,tabs=128,elapsed_ms=" << elapsed << ",identity_operations=" << calls << ",equivalent_checks=" << comparisons << ",matches=" << matches << "\n";
            Check(matches == 128); std::filesystem::remove_all(root); return 0;
        }
        std::filesystem::create_directories(root / L"sub");
        std::filesystem::create_directories(root / L"hidden");
        Check(SetFileAttributesW((root / L"hidden").c_str(), FILE_ATTRIBUTE_HIDDEN));
        files::WriteAtomic(root / L"hidden" / L"secret.txt", {"needle"});
        files::WriteAtomic(root / L"sub" / L"unicode.txt", {"中文 needle\r\nneedle\rneedle\n", files::Encoding::Utf16LE});
        files::WriteAtomic(root / L"binary.txt", {std::string("needle\0needle", 13)});
        files::WriteAtomic(root / L"ignored.bin", {"needle"});
        files::WriteAtomic(root / L"noextension", {"needle"});
        for (int i = 0; i < 30; ++i) files::WriteAtomic(root / (std::to_wstring(i) + L".txt"), {"needle NEEDLE needles\n"});
        files::DirectorySearchOptions options{root, L"*.txt"}; options.workers = 1;
        large::SearchOptions pattern{L"needle", false, true, true};
        auto serial = Collect(options, pattern); Check(serial.size() == 31);
        options.workers = 4;
        auto parallel = Collect(options, pattern); Check(parallel.size() == serial.size());
        for (const auto& [path, result] : serial) {
            const auto& other = parallel.at(path);
            Check(Text(result) == Text(other) && result.archive->Count() == other.archive->Count());
            for (size_t i = 0; i < Hits(result).size(); ++i) {
                Check(Hits(result)[i].start == Hits(other)[i].start && Hits(result)[i].line == Hits(other)[i].line);
                Check(Text(result).substr(Hits(result)[i].start, Hits(result)[i].end - Hits(result)[i].start) == "needle");
            }
        }
        const auto& unicode = parallel.at(root / L"sub" / L"unicode.txt");
        Check(Hits(unicode).size() == 3 && Hits(unicode)[1].line == 1 && Hits(unicode)[2].line == 2);
        {
            auto alias = root / L"alias.link"; Check(CreateHardLinkW(alias.c_str(), (root / L"0.txt").c_str(), nullptr));
            files::OpenFileIndex index({root / L"0.txt", root / L"missing.txt"});
            Check(index.Find(alias) == 0); Check(index.Find(root / L"0.TXT") == 0); Check(!index.Find(root / L"1.txt"));
            Check(!index.Find(root / L"missing.txt"));
            // Native traversal excludes both file symlinks and directory reparse points.
            const auto symlink = root / L"link.txt";
            const bool links = CreateSymbolicLinkW(symlink.c_str(), (root / L"0.txt").c_str(), SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE) != FALSE;
            if (links) { Check(Collect(options, pattern).size() == serial.size()); DeleteFileW(symlink.c_str()); }
            DeleteFileW(alias.c_str());
            const auto atomic = root / L"atomic.test", retainedAlias = root / L"retained.test";
            files::WriteAtomic(atomic, {"disk miss"}); Check(CreateHardLinkW(retainedAlias.c_str(), atomic.c_str(), nullptr));
            files::OpenFileIndex beforeTraversal({atomic, retainedAlias});
            auto replacement = atomic; replacement += L".new";
            files::WriteAtomic(replacement, {"another disk miss"});
            Check(MoveFileExW(replacement.c_str(), atomic.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
            std::atomic<bool> traversing{false}; size_t traversalErrors = 0;
            files::SearchWalker traversal({root, L"atomic.test"}); auto replacedCandidate = traversal.Next(traversing, traversalErrors);
            Check(replacedCandidate && traversalErrors == 0 && beforeTraversal.Find(*replacedCandidate) == 0);
            // The first tab's path changed identity; retain the second tab's duplicate-ID entry.
            Check(beforeTraversal.Find(retainedAlias) == 1);
            Check(files::Read(atomic).utf8.find("needle") == std::string::npos);
            DeleteFileW(atomic.c_str()); DeleteFileW(retainedAlias.c_str());
            std::atomic<bool> stop{false}; size_t errors = 0;
            files::SearchWalker missing({root / L"missing-directory", L"*"}); Check(!missing.Next(stop, errors) && errors == 1);
        }
        options.recursive = false; Check(Collect(options, pattern).size() == 30);
        options.recursive = true; options.hidden = true; Check(Collect(options, pattern).size() == 32);
        options.filter = L"*.*"; Check(Collect(options, pattern).size() == 34);
        options.filter = L"*.txt *.bin"; Check(Collect(options, pattern).size() == 33);
        pattern.regex = true; pattern.wholeWord = false; pattern.pattern = L"(?=needle)";
        auto zero = Collect(options, pattern); Check(zero.at(root / L"0.txt").archive->Count() == 2);
        pattern.pattern = L"needle\\r\\nneedle";
        Check(Collect(options, pattern).at(root / L"sub" / L"unicode.txt").archive->Count() == 1);
        pattern.pattern = L"\\n";
        auto newline = Collect(options, pattern).at(root / L"sub" / L"unicode.txt");
        Check(Hits(newline)[0].line == 0 && Hits(newline)[1].line == 2);
        pattern = {L"absent"};
        auto open = Collect(options, pattern, {root / L"0.txt"});
        Check(open.size() == 1 && open.begin()->second.openDocument);
        {
            struct Locked { HANDLE file = INVALID_HANDLE_VALUE; ~Locked() { if (file != INVALID_HANDLE_VALUE) CloseHandle(file); } } locked;
            locked.file = CreateFileW((root / L"0.txt").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr); Check(locked.file != INVALID_HANDLE_VALUE);
            Check(!files::QueryIdentity(root / L"missing.txt"));
            auto blockedOptions = options; blockedOptions.filter = L"0.txt";
            files::FileSearch blocked(blockedOptions, {L"needle"});
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!blocked.Done()) { files::FileSearchResult result; Check(!blocked.Poll(result)); Check(std::chrono::steady_clock::now() < deadline); std::this_thread::yield(); }
            Check(blocked.Errors() == 1);
        }
        bool invalid = false;
        try { files::FileSearch search(options, {L"[", true}); } catch (const std::exception&) { invalid = true; }
        Check(invalid);
        std::atomic<bool> cancelled{true};
        files::ReadOptions read; read.cancel = &cancelled;
        bool readCancelled = false;
        try { files::ReadChunks(root / L"0.txt", [](std::string_view) { Check(false); }, read); }
        catch (const std::runtime_error& error) { readCancelled = std::string_view(error.what()).find("cancelled") != std::string_view::npos; }
        Check(readCancelled);
        // Stop while workers are blocked publishing into the bounded queue.
        files::FileSearch stopped(options, {L"needle"});
        std::this_thread::sleep_for(std::chrono::milliseconds(50)); stopped.Stop();
        files::FileSearchResult result; while (stopped.Poll(result)) {}
        Check(stopped.Done());
        constexpr size_t blockBytes = 64 * 1024;
        const auto boundaryText = std::make_shared<const std::string>(std::string(blockBytes - 1, 'x') + "\r\nneedle\rneedle\nneedle");
        const auto boundaryPath = root / L"boundary.test";
        files::WriteAtomic(boundaryPath, {*boundaryText});
        options.filter = L"*.test"; pattern = {L"\\n|needle", true, true};
        const auto boundary = Collect(options, pattern).at(boundaryPath);
        const auto snapshot = large::Document::FromUtf8(boundaryText)->Capture();
        std::atomic<bool> active{false};
        const auto hits = files::SearchSnapshot(snapshot, pattern, active).archive->Page(0, 6);
        const files::FileSearchMatch expected[] = {
            {blockBytes, blockBytes + 1, 0, 0},
            {blockBytes + 1, blockBytes + 7, 1, blockBytes + 1},
            {blockBytes + 8, blockBytes + 14, 2, blockBytes + 8},
            {blockBytes + 14, blockBytes + 15, 2, blockBytes + 8},
            {blockBytes + 15, blockBytes + 21, 3, blockBytes + 15},
        };
        Check(Hits(boundary).size() == std::size(expected) && hits.size() == std::size(expected));
        for (size_t index = 0; index < std::size(expected); ++index) {
            const auto& match = expected[index];
            const auto disk = Hits(boundary)[index];
            const auto& openHit = hits[index];
            Check(disk.start == match.start && disk.end == match.end && disk.line == match.line && disk.lineStart == match.lineStart);
            Check(openHit.start == match.start && openHit.end == match.end && openHit.line == match.line && openHit.lineStart == match.lineStart);
        }
        // Large files and dense hits retain disk archives, not one allocation per hit or full file.
        files::WriteAtomic(root / L"large.archive", {std::string(2 * 1024 * 1024, 'x') + "\r\nneedle\rneedle\n"});
        options.filter = L"*.archive"; pattern = {L"needle", false, true};
        auto archived = Collect(options, pattern);
        const auto& large = archived.at(root / L"large.archive");
        Check(large.archive && large.archive->Count() == 2);
        Check(large.archive->Page(0, 2)[0].line == 1 && large.archive->Page(1, 1)[0].line == 2);
        Check(large::Document::Read(*large.snapshot, 2 * 1024 * 1024 + 2, 6) == "needle");
        std::string dense; for (int i = 0; i < 5000; ++i) dense += "needle\n";
        files::WriteAtomic(root / L"dense.archive", {dense});
        auto denseResults = Collect(options, pattern);
        const auto& many = denseResults.at(root / L"dense.archive");
        Check(many.archive->Count() == 5000);
        Check(many.archive->Page(4999, 1)[0].line == 4999 && many.archive->Page(4999, 1)[0].start == 4999 * 7);
        // Published snapshots are stable after the original path is replaced.
        files::WriteAtomic(root / L"large.archive", {"changed"});
        Check(large::Document::Read(*large.snapshot, 2 * 1024 * 1024 + 2, 6) == "needle");
        // Exact literal streams retain overlap and line coordinates across decoder chunks.
        const auto streamedPath = root / L"streamed.literal";
        for (auto encoding : {files::Encoding::Utf8, files::Encoding::Utf16LE, files::Encoding::Utf16BE}) {
            const std::string content = std::string(1024 * 1024 - 3, 'x') + "needle\r\nneedle\rneedle\n";
            files::WriteAtomic(streamedPath, {content, encoding});
            options.filter = L"*.literal"; pattern = {L"needle", false, true};
            auto streamed = Collect(options, pattern); const auto& result = streamed.at(streamedPath);
            Check(result.archive->Count() == 3 && Text(result) == content);
            auto direct = files::SearchSnapshot(large::Document::FromUtf8(std::make_shared<const std::string>(content))->Capture(), pattern, active);
            const auto expectedHits = Hits(direct), actualHits = Hits(result);
            for (size_t i = 0; i < expectedHits.size(); ++i) Check(actualHits[i].start == expectedHits[i].start && actualHits[i].line == expectedHits[i].line && actualHits[i].lineStart == expectedHits[i].lineStart);
            files::WriteAtomic(streamedPath, {"replacement"}); std::filesystem::remove(streamedPath); Check(Text(result) == content);
        }
        files::WriteAtomic(streamedPath, {"needle" + std::string(2 * 1024 * 1024, 'x') + std::string(1, '\0')});
        Check(Collect(options, pattern).empty());
        // A malformed UTF-8 suffix after provisional hits must publish nothing.
        {
            std::ofstream output(streamedPath, std::ios::binary | std::ios::trunc);
            output << "\xEF\xBB\xBF" << "needle" << std::string(2 * 1024 * 1024, 'x') << "\xFF";
        }
        {
            files::FileSearch invalidSuffix(options, pattern);
            while (!invalidSuffix.Done()) {
                files::FileSearchResult provisional; Check(!invalidSuffix.Poll(provisional)); std::this_thread::yield();
            }
            Check(invalidSuffix.Errors() == 1);
        }
        const auto legacy = files::FromCodePage(1252);
        files::WriteAtomic(streamedPath, {"# coding: windows-1252\nneedle" + std::string(2 * 1024 * 1024, 'x') + "é", legacy});
        Check(Collect(options, pattern).at(streamedPath).archive->Count() == 1);

        // Regression: item-count backpressure bounds queue depth and still delivers all matches.
        {
            const auto bpDir = root / L"bp_items";
            std::filesystem::create_directories(bpDir);
            for (int i = 0; i < 20; ++i)
                files::WriteAtomic(bpDir / (std::to_wstring(i) + L".txt"), {"needle\n"});
            files::DirectorySearchOptions bpOpts{bpDir, L"*.txt"};
            bpOpts.workers = 4;
            bpOpts.maxQueuedResults = 3;
            bpOpts.maxQueuedBytes = 64 * 1024 * 1024;
            files::FileSearch bpSearch(bpOpts, {L"needle", false, true});
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            Check(bpSearch.QueuedCount() <= 3);
            size_t seen = 0;
            const auto bpDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            while (!bpSearch.Done()) {
                files::FileSearchResult r;
                while (bpSearch.Poll(r)) ++seen;
                Check(std::chrono::steady_clock::now() < bpDeadline);
                std::this_thread::yield();
            }
            Check(seen == 20 && bpSearch.Errors() == 0);
        }

        // Regression: snapshot-memory backpressure bounds queued bytes without deadlocking oversized items.
        {
            const auto memDir = root / L"bp_bytes";
            std::filesystem::create_directories(memDir);
            files::DirectorySearchOptions memOpts{memDir, L"*.txt"};
            memOpts.workers = 4;
            memOpts.maxQueuedResults = 64;
            memOpts.maxQueuedBytes = 128 * 1024;
            const auto checkBudget = [&](const std::string& payload, size_t snapshotBytes)
            {
                for (int i = 0; i < 10; ++i)
                {
                    files::WriteAtomic(memDir / (std::to_wstring(i) + L".txt"), {payload});
                }
                files::FileSearch search(memOpts, {L"needle", false, true});
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                // Give producers time to fill the queue. Only one snapshot plus its hit fits.
                std::this_thread::sleep_for(std::chrono::milliseconds(40));
                size_t seen = 0;
                while (!search.Done())
                {
                    if (search.HasQueuedResults())
                    {
                        Check(search.QueuedBytes() == snapshotBytes + 32);
                        files::FileSearchResult item;
                        Check(search.Poll(item));
                        ++seen;
                    }
                    Check(std::chrono::steady_clock::now() < deadline);
                    std::this_thread::yield();
                }
                Check(seen == 10 && search.Errors() == 0 && search.QueuedBytes() == 0);
            };
            checkBudget("needle\n" + std::string(1024 * 1024, 'a'), 64 * 1024);
            const std::string payload = "needle\n" + std::string(100 * 1024, 'a');
            checkBudget(payload, payload.size());

            // Single item larger than maxQueuedBytes must still publish when queue is empty, then Stop() unblocks waiters.
            memOpts.maxQueuedBytes = 1024;
            files::FileSearch cancelSearch(memOpts, {L"needle", false, true});
            std::this_thread::sleep_for(std::chrono::milliseconds(40));
            Check(cancelSearch.QueuedCount() == 1);
            const auto stopBegin = std::chrono::steady_clock::now();
            cancelSearch.Stop();
            Check(std::chrono::steady_clock::now() - stopBegin < std::chrono::milliseconds(200));
            files::FileSearchResult r;
            while (cancelSearch.Poll(r)) {}
            Check(cancelSearch.Done());
        }

        // Regression: coalesced notification flag reset race never loses wakeups across 8 workers.
        {
            const auto raceDir = root / L"wakeup_race";
            std::filesystem::create_directories(raceDir);
            for (int i = 0; i < 150; ++i)
                files::WriteAtomic(raceDir / (std::to_wstring(i) + L".txt"), {"needle\n"});
            files::DirectorySearchOptions raceOpts{raceDir, L"*.txt"};
            raceOpts.workers = 8;
            raceOpts.maxQueuedResults = 16;
            for (int round = 0; round < 3; ++round) {
                std::mutex wakeMutex;
                std::condition_variable wakeCv;
                std::atomic<bool> pending{false};
                bool wakeSignal = false;
                size_t notifyCalls = 0;
                auto notify = [&] {
                    if (pending.load(std::memory_order_seq_cst)) return;
                    std::lock_guard guard(wakeMutex);
                    if (pending.load(std::memory_order_relaxed)) return;
                    pending.store(true, std::memory_order_seq_cst);
                    wakeSignal = true;
                    ++notifyCalls;
                    wakeCv.notify_one();
                };
                files::FileSearch search(raceOpts, {L"needle", false, true}, {}, notify);
                notify();
                size_t collected = 0;
                const auto raceDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
                for (;;) {
                    {
                        std::unique_lock lock(wakeMutex);
                        Check(wakeCv.wait_until(lock, raceDeadline, [&] { return wakeSignal; }));
                        wakeSignal = false;
                        pending.store(false, std::memory_order_seq_cst);
                    }
                    files::FileSearchResult r;
                    size_t batch = 0;
                    while (batch < 5 && search.Poll(r)) {
                        ++collected;
                        ++batch;
                    }
                    if (search.HasQueuedResults()) {
                        notify();
                        continue;
                    }
                    if (search.Done()) break;
                }
                Check(collected == 150 && search.Errors() == 0 && notifyCalls > 0);
            }
        }

        // Regression: extended streaming parity vs SearchSnapshot across cross-chunk Unicode, word boundaries, CRLF, zero-length, and bounded regex.
        {
            const auto parityDir = root / L"parity";
            std::filesystem::create_directories(parityDir);
            std::string body(130 * 1024, 'x');
            // Place multi-byte UTF-8, word boundaries, CRLF, and pattern hits directly on 64 KiB boundaries.
            body.replace(65533, 6, "😀\r\n");
            body.replace(65536 + 3, 18, "NEEDLE needlework ");
            body.replace(65536 - 6, 12, "alpha needle");
            std::string full = "alpha Café needle\r\n" + body + "\r\nitem_0042\rNEEDLE";
            const auto utf8Path = parityDir / L"cross_chunk.txt";
            const auto emptyPath = parityDir / L"empty.txt";
            const auto utf16Path = parityDir / L"utf16.txt";
            const auto legacyPath = parityDir / L"win1252.txt";
            files::WriteAtomic(utf8Path, {full, files::Encoding::Utf8Bom});
            files::WriteAtomic(emptyPath, {""});
            files::WriteAtomic(utf16Path, {"中文 NEEDLE café😀\r\nneedle\ritem_1234", files::Encoding::Utf16LE});
            files::WriteAtomic(legacyPath, {"café NEEDLE needlework\n", files::FromCodePage(1252)});

            const large::SearchOptions parityPatterns[] = {
                {L"needle", false, false, false, false, false},
                {L"needle", false, false, true, false, false},
                {L"need", false, false, false, true, false},
                {L"café", false, false, false, false, false},
                {L"😀", false, true, false, false, false},
                {L"needle|café", true, false, false, false, false},
                {L"\\bitem_[0-9]{4}\\b", true, true, false, false, false},
                {L"^NEEDLE$", true, true, false, false, false},
                {L"a?", true, true, false, false, false},
                {L"\\b", true, true, false, false, false},
                {L".", true, true, false, false, true},
                {L".", true, true, false, false, false},
                {L"needle.*item_0042", true, false, false, false, true},
                {L"(?=NEEDLE)", true, true, false, false, false},
                {L"(?<=alpha )needle", true, false, false, false, false},
            };
            files::DirectorySearchOptions parityOpts{parityDir, L"*.txt"};
            parityOpts.workers = 2;
            std::atomic<bool> inactive{false};
            for (const auto& pat : parityPatterns) {
                auto actualMap = Collect(parityOpts, pat);
                for (const auto& filePath : {utf8Path, emptyPath, utf16Path, legacyPath}) {
                    const auto decoded = std::make_shared<const std::string>(files::Read(filePath).utf8);
                    const auto snap = large::Document::FromUtf8(decoded)->Capture();
                    const auto expected = files::SearchSnapshot(snap, pat, inactive);
                    const auto expectedHits = Hits(expected);
                    if (expectedHits.empty()) {
                        Check(!actualMap.contains(filePath));
                    } else {
                        Check(actualMap.contains(filePath));
                        const auto actualHits = Hits(actualMap.at(filePath));
                        Check(actualHits.size() == expectedHits.size());
                        for (size_t i = 0; i < expectedHits.size(); ++i) {
                            Check(actualHits[i].start == expectedHits[i].start &&
                                  actualHits[i].end == expectedHits[i].end &&
                                  actualHits[i].line == expectedHits[i].line &&
                                  actualHits[i].lineStart == expectedHits[i].lineStart);
                        }
                    }
                }
            }

            // NUL byte and invalid UTF-8 suffix after provisional hits must publish nothing in extended streaming modes.
            const auto badDir = root / L"parity_bad";
            std::filesystem::create_directories(badDir);
            files::DirectorySearchOptions badOpts{badDir, L"*.txt"};
            const auto binaryPath = badDir / L"embedded-null.txt";
            files::WriteAtomic(binaryPath, {"needle\n" + std::string(128 * 1024, 'x') + std::string(1, '\0')});
            for (const auto& pat : {large::SearchOptions{L"needle", false, false, true},
                                    large::SearchOptions{L"needle|other", true, false, false}}) {
                Check(Collect(badOpts, pat).empty());
            }
            std::filesystem::remove(binaryPath);
            {
                std::ofstream out(badDir / L"badutf8.txt", std::ios::binary | std::ios::trunc);
                out << "\xEF\xBB\xBF" << "needle\n" << std::string(128 * 1024, 'x') << "\xFF";
            }
            for (const auto& pat : {large::SearchOptions{L"needle", false, false, true},
                                    large::SearchOptions{L"needle|other", true, false, false}}) {
                files::FileSearch badSearch(badOpts, pat);
                while (!badSearch.Done()) {
                    files::FileSearchResult item;
                    Check(!badSearch.Poll(item));
                    std::this_thread::yield();
                }
                Check(badSearch.Errors() == 1);
            }
        }

        // Regression: open-document hardlink alias priority even when the disk file is locked, plus mid-search change detection.
        {
            const auto guardDir = root / L"guard";
            std::filesystem::create_directories(guardDir);
            const auto primary = guardDir / L"primary.txt";
            const auto alias = guardDir / L"alias.txt";
            files::WriteAtomic(primary, {"NEEDLE on disk\n"});
            Check(CreateHardLinkW(alias.c_str(), primary.c_str(), nullptr));
            {
                struct Locked {
                    HANDLE file = INVALID_HANDLE_VALUE;
                    ~Locked() {
                        if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
                    }
                } locked;
                locked.file = CreateFileW(alias.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
                Check(locked.file != INVALID_HANDLE_VALUE);
                files::DirectorySearchOptions aliasOpts{guardDir, L"alias.txt"};
                auto openRes = Collect(aliasOpts, {L"absent", false, false, true}, {primary});
                Check(openRes.size() == 1 && openRes.at(alias).openDocument);
            }

            // Mid-search in-place modification and same-size/same-time atomic replacement must both be rejected.
            for (bool sameSizeAndTime : {false, true}) {
                files::WriteAtomic(primary, {"NEEDLE in file\n"});
                struct HookState {
                    std::filesystem::path target;
                    bool sameMeta;
                    bool mutated = false;
                } hookState{primary, sameSizeAndTime};
                {
                    std::lock_guard guard(files::testing::verifyHookMutex);
                    files::testing::verifyHookContext = &hookState;
                    files::testing::verifyHook = [](void* ctx, const std::filesystem::path& p) {
                        auto* state = static_cast<HookState*>(ctx);
                        if (state->mutated || p != state->target) return;
                        state->mutated = true;
                        if (state->sameMeta) {
                            const auto times = files::GetTimes(p);
                            const auto temp = p.wstring() + L".swap";
                            files::WriteAtomic(temp, {"OTHER  in file\n"});
                            files::SetTimes(temp, times);
                            Check(MoveFileExW(temp.c_str(), p.c_str(),
                                              MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH));
                        } else {
                            files::WriteAtomic(p, {"NEEDLE modified mid-search\n"});
                        }
                    };
                }
                files::DirectorySearchOptions midOpts{guardDir, L"primary.txt"};
                files::FileSearch midSearch(midOpts, {L"needle", false, false, true});
                while (!midSearch.Done()) {
                    files::FileSearchResult item;
                    Check(!midSearch.Poll(item));
                    std::this_thread::yield();
                }
                {
                    std::lock_guard guard(files::testing::verifyHookMutex);
                    files::testing::verifyHook = nullptr;
                    files::testing::verifyHookContext = nullptr;
                }
                Check(hookState.mutated && midSearch.Errors() == 1);
            }
        }

        std::filesystem::remove_all(root); std::cout << "File search tests passed.\n"; return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n'; std::filesystem::remove_all(root); return 1;
    }
}
