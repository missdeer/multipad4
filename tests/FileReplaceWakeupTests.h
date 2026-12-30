#pragma once
#include "../src/win32/MainFrame.h"
#include "FileWakeupProbe.h"
#include "ScopedTestHook.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <psapi.h>
#include <source_location>
#include <thread>
#include <vector>

inline void RunFileReplaceWakeupBenchmark(MainFrame& frame, const wchar_t* output) {
    using Clock = std::chrono::steady_clock;
    auto check = [](bool condition, std::source_location where = std::source_location::current()) {
        if (!condition) throw std::runtime_error("File replace benchmark failed at line " + std::to_string(where.line()));
    };
    auto fnv1a = [](uint64_t hash, std::string_view data) {
        for (unsigned char c : data) hash = (hash ^ c) * 1099511628211ULL;
        return hash;
    };
    auto hashDirectory = [&](const std::filesystem::path& dir) {
        std::vector<std::filesystem::path> files;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(dir))
            if (entry.is_regular_file()) files.push_back(entry.path());
        std::sort(files.begin(), files.end());
        uint64_t hash = 1469598103934665603ULL;
        for (const auto& path : files) {
            const auto rel = std::filesystem::relative(path, dir).generic_string();
            hash = fnv1a(hash, rel);
            hash = fnv1a(hash, files::Read(path).utf8);
        }
        return hash;
    };
    auto confirmAndStart = [&](SearchDialog& dialog) {
        const auto timer = SetTimer(nullptr, 0, 1, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
                wchar_t title[64]{};
                GetWindowTextW(window, title, 64);
                if (std::wstring(title) == L"Replace in Files" && GetDlgItem(window, IDOK))
                    PostMessageW(window, WM_COMMAND, IDOK, 0);
                return TRUE;
            }, 0);
        });
        check(timer != 0);
        dialog.Execute(IDC_SEARCH_REPLACE_FILES);
        KillTimer(nullptr, timer);
    };

    const auto root =
        std::filesystem::temp_directory_path() / (L"MultiPad4-fr-bench-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    std::filesystem::create_directories(root);

    std::ofstream out{std::filesystem::path(output)};
    out << "workload,run,elapsed_ms,longest_callback_ms,p95_callback_ms,wakeup_dispatches,private_delta_bytes,"
           "sampled_peak_private_delta_bytes,hits,files,errors,hash\n";

    frame.ShowWindow(SW_SHOWNORMAL);

    auto runDiskWorkload = [&](const char* name, auto populate, size_t expectedHits, size_t expectedFiles, int runs) {
        const auto dir = root / files::FromUtf8(name);
        for (int run = 0; run < runs; ++run) {
            std::filesystem::remove_all(dir, ignored);
            std::filesystem::create_directories(dir);
            populate(dir);

            frame.ShowSearch(false);
            auto& dialog = frame.searchDialog;
            auto& results = frame.searchResults;
            results.Clear();
            dialog.SetPage(2);
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, dir.c_str());
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
            SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
            SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");

            PROCESS_MEMORY_COUNTERS_EX before{}, after{};
            before.cb = sizeof(before);
            after.cb = sizeof(after);
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&before), sizeof(before));
            std::atomic<SIZE_T> peak{before.PrivateUsage};
            std::jthread sampler([&](std::stop_token stop) {
                while (!stop.stop_requested()) {
                    PROCESS_MEMORY_COUNTERS_EX sample{};
                    sample.cb = sizeof(sample);
                    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&sample),
                                         sizeof(sample));
                    peak.store((std::max)(peak.load(), sample.PrivateUsage));
                    Sleep(1);
                }
            });

            confirmAndStart(dialog);
            const auto started = Clock::now();
            std::vector<double> slices;
            slices.reserve(512);
            const auto deadline = Clock::now() + std::chrono::seconds(120);
            while (dialog.fileRunning) {
                check(Clock::now() < deadline);
                MSG message{};
                if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    const auto step = Clock::now();
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                    slices.push_back(std::chrono::duration<double, std::milli>(Clock::now() - step).count());
                } else {
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
                }
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            sampler.request_stop();
            sampler.join();
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after), sizeof(after));

            check(dialog.fileHits == expectedHits && dialog.foundFiles == expectedFiles && dialog.fileErrors == 0);
            const uint64_t hash = hashDirectory(dir);
            std::sort(slices.begin(), slices.end());
            const double longest = slices.empty() ? 0.0 : slices.back();
            const double p95 = slices.empty() ? 0.0 : slices[(slices.size() - 1) * 95 / 100];
            const long long privateDelta =
                static_cast<long long>(after.PrivateUsage) - static_cast<long long>(before.PrivateUsage);
            const SIZE_T peakDelta = peak.load() > before.PrivateUsage ? peak.load() - before.PrivateUsage : 0;

            out << name << ',' << run << ',' << elapsed << ',' << longest << ',' << p95 << ',' << slices.size() << ','
                << privateDelta << ',' << peakDelta << ',' << dialog.fileHits << ',' << dialog.foundFiles << ','
                << dialog.fileErrors << ',' << hash << '\n';
            out.flush();
            dialog.Close();
        }
        std::filesystem::remove_all(dir, ignored);
    };

    runDiskWorkload(
        "small_mixed_400",
        [](const std::filesystem::path& dir) {
            for (int i = 0; i < 400; ++i) {
                const std::string body = (i % 4 == 0)
                                             ? "alpha needle beta\r\n中文 needle tail\n"
                                             : "alpha plain beta\r\n中文 plain tail\n";
                files::WriteAtomic(dir / (std::to_wstring(i) + L".txt"), {body});
            }
        },
        200, 100, 5);

    runDiskWorkload(
        "zero_hit_400",
        [](const std::filesystem::path& dir) {
            const std::string body(4096, 'x');
            for (int i = 0; i < 400; ++i)
                files::WriteAtomic(dir / (std::to_wstring(i) + L".txt"), {body});
        },
        0, 0, 5);

    runDiskWorkload(
        "medium_32x512k",
        [](const std::filesystem::path& dir) {
            std::string body(512 * 1024, 'x');
            for (int m = 0; m < 10; ++m) {
                const size_t pos = static_cast<size_t>(m) * 48 * 1024 + 100;
                body.replace(pos, 8, "needle\r\n");
            }
            for (int i = 0; i < 32; ++i)
                files::WriteAtomic(dir / (std::to_wstring(i) + L".txt"), {body});
        },
        320, 32, 5);

    // Open 16 MiB Scintilla document + 20 disk files.
    {
        const auto openDir = root / L"open_16m";
        std::string openTemplate(16 * 1024 * 1024, 'a');
        for (int m = 0; m < 16; ++m) {
            const size_t pos = static_cast<size_t>(m) * 900000 + 256;
            openTemplate.replace(pos, 8, "needle\r\n");
        }
        for (int run = 0; run < 5; ++run) {
            std::filesystem::remove_all(openDir, ignored);
            std::filesystem::create_directories(openDir);
            const auto openPath = openDir / L"large_open.txt";
            files::WriteAtomic(openPath, {"placeholder\n"});
            for (int i = 0; i < 20; ++i)
                files::WriteAtomic(openDir / (L"extra_" + std::to_wstring(i) + L".txt"), {"needle one\nneedle two\n"});

            auto* openDoc = frame.NewDocument();
            check(openDoc != nullptr);
            openDoc->path = openPath;
            openDoc->Load({openTemplate});
            openDoc->Send(SCI_SETSAVEPOINT);

            frame.ShowSearch(false);
            auto& dialog = frame.searchDialog;
            auto& results = frame.searchResults;
            results.Clear();
            dialog.SetPage(2);
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, openDir.c_str());
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
            SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
            SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");

            PROCESS_MEMORY_COUNTERS_EX before{}, after{};
            before.cb = sizeof(before);
            after.cb = sizeof(after);
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&before), sizeof(before));
            std::atomic<SIZE_T> peak{before.PrivateUsage};
            std::jthread sampler([&](std::stop_token stop) {
                while (!stop.stop_requested()) {
                    PROCESS_MEMORY_COUNTERS_EX sample{};
                    sample.cb = sizeof(sample);
                    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&sample),
                                         sizeof(sample));
                    peak.store((std::max)(peak.load(), sample.PrivateUsage));
                    Sleep(1);
                }
            });

            confirmAndStart(dialog);
            const auto started = Clock::now();
            std::vector<double> slices;
            slices.reserve(512);
            const auto deadline = Clock::now() + std::chrono::seconds(120);
            while (dialog.fileRunning) {
                check(Clock::now() < deadline);
                MSG message{};
                if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    const auto step = Clock::now();
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                    slices.push_back(std::chrono::duration<double, std::milli>(Clock::now() - step).count());
                } else {
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
                }
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            sampler.request_stop();
            sampler.join();
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after), sizeof(after));

            check(dialog.fileHits == 56 && dialog.foundFiles == 21 && dialog.fileErrors == 0);
            uint64_t hash = hashDirectory(openDir);
            hash = fnv1a(hash, openDoc->Text());
            std::sort(slices.begin(), slices.end());
            const double longest = slices.empty() ? 0.0 : slices.back();
            const double p95 = slices.empty() ? 0.0 : slices[(slices.size() - 1) * 95 / 100];
            const long long privateDelta =
                static_cast<long long>(after.PrivateUsage) - static_cast<long long>(before.PrivateUsage);
            const SIZE_T peakDelta = peak.load() > before.PrivateUsage ? peak.load() - before.PrivateUsage : 0;

            out << "open_16m_plus_20," << run << ',' << elapsed << ',' << longest << ',' << p95 << ',' << slices.size()
                << ',' << privateDelta << ',' << peakDelta << ',' << dialog.fileHits << ',' << dialog.foundFiles << ','
                << dialog.fileErrors << ',' << hash << '\n';
            out.flush();

            dialog.Close();
            openDoc->Send(SCI_SETSAVEPOINT);
            check(frame.Close(frame.tabs.GetActivePage()));
        }
        std::filesystem::remove_all(openDir, ignored);
    }

    // Active cancellation latency & retirement on medium_32x512k.
    {
        const auto cancelDir = root / L"cancel_32x512k";
        std::string body(512 * 1024, 'x');
        for (int m = 0; m < 10; ++m) {
            const size_t pos = static_cast<size_t>(m) * 48 * 1024 + 100;
            body.replace(pos, 8, "needle\r\n");
        }
        for (int run = 0; run < 5; ++run) {
            std::filesystem::remove_all(cancelDir, ignored);
            std::filesystem::create_directories(cancelDir);
            for (int i = 0; i < 32; ++i)
                files::WriteAtomic(cancelDir / (std::to_wstring(i) + L".txt"), {body});

            frame.ShowSearch(false);
            auto& dialog = frame.searchDialog;
            auto& results = frame.searchResults;
            results.Clear();
            dialog.SetPage(2);
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, cancelDir.c_str());
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
            SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
            SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");
            confirmAndStart(dialog);

            const auto waitStart = Clock::now();
            while (dialog.fileRunning && dialog.foundFiles < 2 &&
                   Clock::now() - waitStart < std::chrono::seconds(5)) {
                MSG message{};
                if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                } else {
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                }
            }
            const auto cancelStart = Clock::now();
            dialog.Close();
            const auto cancelUiMs = std::chrono::duration<double, std::milli>(Clock::now() - cancelStart).count();
            const auto retireDeadline = Clock::now() + std::chrono::seconds(10);
            while (dialog.HasPendingReplacement() && Clock::now() < retireDeadline) {
                MSG message{};
                if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                } else {
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                }
                dialog.ServiceReplacement();
            }
            check(!dialog.HasPendingReplacement());
            const auto retireMs = std::chrono::duration<double, std::milli>(Clock::now() - cancelStart).count();
            out << "cancel_active," << run << ',' << retireMs << ',' << cancelUiMs << ',' << cancelUiMs << ",1,0,0,"
                << dialog.fileHits << ',' << dialog.foundFiles << ',' << dialog.fileErrors << ",0\n";
            out.flush();
        }
        std::filesystem::remove_all(cancelDir, ignored);
    }

    frame.searchResults.Clear();
    frame.searchResults.Hide();
    frame.searchResults.visible = false;
    std::filesystem::remove_all(root, ignored);
}

inline void RunFileReplaceWakeupTests(MainFrame& frame, const wchar_t* output)
{
    using Clock = std::chrono::steady_clock;
    auto check = [](bool condition, std::source_location where = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("File replace wakeup regression at line " + std::to_string(where.line()));
    };
    auto pump = [&] {
        MSG message{};
        if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
            return true;
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
        return false;
    };
    auto until = [&](auto predicate) {
        const auto deadline = Clock::now() + std::chrono::seconds(20);
        while (!predicate()) {
            check(Clock::now() < deadline);
            pump();
        }
    };
    auto confirmAndStart = [&](SearchDialog& dialog) {
        const auto timer = SetTimer(nullptr, 0, 1, [](HWND, UINT, UINT_PTR, DWORD) {
            EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
                wchar_t title[64]{};
                GetWindowTextW(window, title, 64);
                if (std::wstring(title) == L"Replace in Files" && GetDlgItem(window, IDOK))
                    PostMessageW(window, WM_COMMAND, IDOK, 0);
                return TRUE;
            }, 0);
        });
        check(timer != 0);
        dialog.Execute(IDC_SEARCH_REPLACE_FILES);
        KillTimer(nullptr, timer);
    };

    const auto root =
        std::filesystem::temp_directory_path() / (L"MultiPad4-fr-wakeup-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const FileWakeupCleanup cleanup{root};
    const auto zeroDir = root / L"zero";
    const auto diskDir = root / L"disk";
    const auto aliasDir = root / L"alias";
    const auto openAliasDir = root / L"open_alias";
    const auto mixedDir = root / L"mixed";
    const auto commitDir = root / L"commit_guard";
    const auto conflictDir = root / L"version_conflict";
    const auto boundedDir = root / L"bounded";
    for (const auto& d : {zeroDir, diskDir, aliasDir, openAliasDir, mixedDir, commitDir, conflictDir, boundedDir})
        std::filesystem::create_directories(d);

    frame.ShowWindow(SW_SHOWNORMAL);
    auto* anchorDoc = frame.NewDocument();
    check(anchorDoc != nullptr);
    frame.ShowSearch(false);
    auto& dialog = frame.searchDialog;
    FileWakeupProbe probe(dialog, output);
    auto& results = frame.searchResults;
    auto ensureDialog = [&] {
        if (!dialog.hwnd || !IsWindow(dialog.hwnd)) {
            frame.ShowSearch(false);
            dialog.SetPage(2);
        }
    };
    dialog.SetPage(2);

    // 1. 0-hit batch (200 files) completes via event-driven wakeup.
    for (int i = 0; i < 200; ++i)
        files::WriteAtomic(zeroDir / (std::to_wstring(i) + L".txt"), {"plain content\r\nno match here\n"});
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, zeroDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");
    results.Clear();
    {
        size_t prepared = 0;
        ScopedTestHook hook(dialog.beforeReplacePrepare,
                            [&](const std::filesystem::path&)
                            {
                                ++prepared;
                            });
        probe.RunDiskBatch("replace_zero_200", 1500,
                           [&]
                           {
                               confirmAndStart(dialog);
                           });
        check(prepared == 200);
    }
    check(dialog.fileHits == 0 && dialog.foundFiles == 0 && dialog.fileErrors == 0);
    for (int i = 0; i < 200; ++i)
    {
        check(files::Read(zeroDir / (std::to_wstring(i) + L".txt")).utf8 == "plain content\r\nno match here\n");
    }

    // 2. Multi-file replace (200 files with matches) completes cleanly without WM_TIMER polling.
    for (int i = 0; i < 200; ++i)
        files::WriteAtomic(diskDir / (std::to_wstring(i) + L".txt"), {"alpha needle\r\n中文 needle\n"});
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, diskDir.c_str());
    results.Clear();
    probe.RunDiskBatch("replace_200", 10000,
                       [&]
                       {
                           confirmAndStart(dialog);
                       });
    check(dialog.fileHits == 400 && dialog.foundFiles == 200 && dialog.fileErrors == 0);
    for (int i = 0; i < 200; ++i)
    {
        check(files::Read(diskDir / (std::to_wstring(i) + L".txt")).utf8 == "alpha REPLACED\r\n中文 REPLACED\n");
    }

    // 3. Hard-link alias files pointing to the same physical file are serialized with zero conflict errors.
    const auto basePath = aliasDir / L"a_base.txt";
    const auto alias1Path = aliasDir / L"b_alias1.txt";
    const auto alias2Path = aliasDir / L"c_alias2.txt";
    files::WriteAtomic(basePath, {"needle one\n"});
    check(CreateHardLinkW(alias1Path.c_str(), basePath.c_str(), nullptr) != FALSE);
    check(CreateHardLinkW(alias2Path.c_str(), basePath.c_str(), nullptr) != FALSE);
    for (int i = 0; i < 6; ++i)
        files::WriteAtomic(aliasDir / (L"other_" + std::to_wstring(i) + L".txt"), {"needle other\n"});
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, aliasDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"needle_x");
    results.Clear();
    confirmAndStart(dialog);
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileErrors == 0 && dialog.foundFiles == 9 && dialog.fileHits == 9);
    check(files::Read(basePath).utf8 == "needle_x_x_x one\n");
    check(files::Read(alias1Path).utf8 == "needle_x_x_x one\n");

    // 4. Hard-link alias pointing to an open Scintilla document is also serialized without conflict.
    const auto openAliasBase = openAliasDir / L"open_base.txt";
    const auto openAliasLink = openAliasDir / L"open_link.txt";
    files::WriteAtomic(openAliasBase, {"disk stale\n"});
    check(CreateHardLinkW(openAliasLink.c_str(), openAliasBase.c_str(), nullptr) != FALSE);
    auto* aliasOpenDoc = frame.NewDocument();
    check(aliasOpenDoc != nullptr);
    aliasOpenDoc->path = openAliasBase;
    aliasOpenDoc->Load({"needle in buffer\n"});
    aliasOpenDoc->Send(SCI_SETSAVEPOINT);
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, openAliasDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");
    results.Clear();
    confirmAndStart(dialog);
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileErrors == 0 && dialog.foundFiles == 1 && dialog.fileHits == 1);
    check(aliasOpenDoc->Text() == "REPLACED in buffer\n");
    aliasOpenDoc->Send(SCI_UNDO);
    check(aliasOpenDoc->Text() == "needle in buffer\n");
    aliasOpenDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));

    // 5. Open 16 MiB document + 16 disk files: QS_INPUT | QS_PAINT non-starvation, single undo, and revision mismatch.
    const auto openPath = mixedDir / L"open_target.txt";
    files::WriteAtomic(openPath, {"disk placeholder\n"});
    for (int i = 0; i < 16; ++i)
        files::WriteAtomic(mixedDir / (std::to_wstring(i) + L".txt"), {"needle one\n"});
    std::string line(127, 'b');
    line += '\n';
    std::string largeText;
    largeText.reserve(16 * 1024 * 1024);
    while (largeText.size() + line.size() <= 16 * 1024 * 1024) largeText += line;
    for (int m = 0; m < 8; ++m)
        largeText.replace(static_cast<size_t>(m) * 1500000 + 64, 6, "needle");
    auto* openDoc = frame.NewDocument();
    check(openDoc != nullptr);
    openDoc->path = openPath;
    openDoc->Load({largeText});
    openDoc->Send(SCI_SETSAVEPOINT);
    largeText.clear();
    largeText.shrink_to_fit();

    ensureDialog();
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, mixedDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"REPLACED");
    results.Clear();
    confirmAndStart(dialog);
    InvalidateRect(openDoc->hwnd, nullptr, FALSE);
    PostMessageW(openDoc->hwnd, WM_KEYDOWN, VK_RIGHT, 0);
    const auto inputDeadline = Clock::now() + std::chrono::seconds(20);
    while (openDoc->Send(SCI_GETCURRENTPOS) == 0 || GetUpdateRect(openDoc->hwnd, nullptr, FALSE)) {
        check(Clock::now() < inputDeadline);
        pump();
    }
    check(dialog.fileRunning);
    until([&] { return !dialog.fileRunning; });
    if (dialog.fileHits != 24 || dialog.foundFiles != 17 || dialog.fileErrors != 0)
        throw std::runtime_error("Open+mixed replacement mismatch: hits=" + std::to_string(dialog.fileHits) +
                                 " files=" + std::to_string(dialog.foundFiles) +
                                 " errors=" + std::to_string(dialog.fileErrors));
    openDoc->Send(SCI_UNDO);
    check(openDoc->Text().find("REPLACED") == std::string::npos);
    openDoc->Send(SCI_SETSAVEPOINT);

    // Edit after capture, before the worker prepares the stale snapshot.
    openDoc->Load({std::string(12 * 1024 * 1024, 'c') + "REPLACED"});
    openDoc->Send(SCI_SETSAVEPOINT);
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"REPLACED");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"AGAIN");
    results.Clear();
    {
        int editsBeforePrepare = 0;
        ScopedTestHook hook(dialog.beforeReplacePrepare,
                            [&](const std::filesystem::path& path)
                            {
                                if (path == openPath)
                                {
                                    // Keep the length unchanged so size validation cannot mask a missing revision check.
                                    openDoc->Send(SCI_SETTARGETRANGE, 0, 1);
                                    openDoc->Send(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>("X"));
                                    ++openDoc->style.revision;
                                    ++editsBeforePrepare;
                                }
                            });
        confirmAndStart(dialog);
        until(
            [&]
            {
                return !dialog.fileRunning;
            });
        check(editsBeforePrepare == 1);
        const auto edited = openDoc->Text();
        check(edited.starts_with('X') && edited.ends_with("REPLACED") && edited.find("AGAIN") == std::string::npos);
    }
    check(dialog.fileErrors == 1 && dialog.foundFiles == 16 && dialog.fileHits == 16);
    openDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));

    // 6. Multi-task CommittingReplacement() and deferredOpens: opens wait until ALL in-flight commits finish.
    const auto commitA = commitDir / L"a.txt";
    const auto commitB = commitDir / L"b.txt";
    const auto queuedOpen = root / L"queued_after_all_commits.txt";
    files::WriteAtomic(commitA, {"needle a\n"});
    files::WriteAtomic(commitB, {"needle b\n"});
    files::WriteAtomic(queuedOpen, {"queued content\n"});
    struct CommitHook
    {
        SearchDialog& dialog;
        UniqueHandle gateA, gateB;
        ~CommitHook()
        {
            dialog.onReplaceCommitLaunch = nullptr;
            if (dialog.fileRunning)
            {
                dialog.FinishFiles(true, false);
            }
            if (gateA)
            {
                SetEvent(gateA.get());
            }
            if (gateB)
            {
                SetEvent(gateB.get());
            }
            // The worker owns a copy of the hook until its task completes.
            for (const auto& task : dialog.replaceTasks)
            {
                task->task.Wait();
            }
        }
    };
    const auto gate = []
    {
        return UniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    };
    const int pageCountBeforeDefer = frame.tabs.GetPageCount();
    struct InjectedFailure : std::exception
    {
    };
    for (bool inject : {true, false})
    {
        std::atomic<int> released{0};
        try
        {
            std::atomic<int> enteredCommits{0};
            CommitHook hook{dialog, gate(), gate()};
            check(hook.gateA && hook.gateB);
            dialog.onReplaceCommitLaunch = [&enteredCommits, &released, a = hook.gateA.get(),
                                            b = hook.gateB.get()](const std::filesystem::path& path)
            {
                const auto name = path.filename();
                if (name == L"a.txt" || name == L"b.txt")
                {
                    ++enteredCommits;
                    if (WaitForSingleObject(name == L"a.txt" ? a : b, 10000) == WAIT_OBJECT_0)
                    {
                        ++released;
                    }
                }
            };
            ensureDialog();
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, commitDir.c_str());
            SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
            SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"DONE");
            results.Clear();
            confirmAndStart(dialog);
            until(
                [&]
                {
                    return enteredCommits.load() == 2;
                });
            check(dialog.CommittingReplacement());
            if (inject)
            {
                throw InjectedFailure{};
            }
            check(!frame.Open(queuedOpen) && frame.tabs.GetPageCount() == pageCountBeforeDefer);
            // Release only commit A; commit B is still in flight so deferredOpens must NOT replay yet!
            SetEvent(hook.gateA.get());
            const auto holdEnd = Clock::now() + std::chrono::milliseconds(80);
            while (Clock::now() < holdEnd)
            {
                pump();
            }
            check(dialog.CommittingReplacement());
            check(frame.tabs.GetPageCount() == pageCountBeforeDefer);
            // Release commit B; now all in-flight commits finish and queuedOpen must open!
            SetEvent(hook.gateB.get());
            until(
                [&]
                {
                    return !dialog.fileRunning;
                });
        }
        catch (const InjectedFailure&)
        {
            check(!dialog.onReplaceCommitLaunch && !dialog.fileRunning);
            check(std::all_of(dialog.replaceTasks.begin(), dialog.replaceTasks.end(),
                              [](const auto& task)
                              {
                                  return task->task.Ready();
                              }));
            dialog.ServiceReplacement();
            check(!dialog.HasPendingReplacement());
        }
        check(released.load() == 2);
    }
    check(!dialog.CommittingReplacement());
    check(frame.tabs.GetPageCount() == pageCountBeforeDefer + 1 && frame.Active()->path == queuedOpen);
    check(files::Read(commitA).utf8 == "DONE a\n" && files::Read(commitB).utf8 == "DONE b\n");
    check(frame.Close(frame.tabs.GetActivePage()));

    // 7. ReplacementVersion mismatch between Prepare and Commit retains external modification.
    const auto conflictFile = conflictDir / L"external_conflict.txt";
    const auto cleanFile = conflictDir / L"clean.txt";
    files::WriteAtomic(conflictFile, {"needle initial\n"});
    files::WriteAtomic(cleanFile, {"needle clean\n"});
    {
        CommitHook hook{dialog, {}, {}};
        dialog.onReplaceCommitLaunch = [](const std::filesystem::path& path)
        {
            if (path.filename() == L"external_conflict.txt")
            {
                files::WriteAtomic(path, {"external winner\n"});
            }
        };
        ensureDialog();
        SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, conflictDir.c_str());
        SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
        SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"LOST");
        results.Clear();
        confirmAndStart(dialog);
        until(
            [&]
            {
                return !dialog.fileRunning;
            });
    }
    check(dialog.fileErrors == 1 && dialog.foundFiles == 1 && dialog.fileHits == 1);
    check(files::Read(conflictFile).utf8 == "external winner\n");
    check(files::Read(cleanFile).utf8 == "LOST clean\n");

    // 8. Byte-budget bounded concurrency handles >32 MiB corpus cleanly within bounds.
    {
        std::string largeFile(4 * 1024 * 1024, 'z');
        largeFile.replace(100, 6, "needle");
        largeFile.replace(3 * 1024 * 1024, 6, "needle");
        for (int i = 0; i < 12; ++i)
            files::WriteAtomic(boundedDir / (std::to_wstring(i) + L".txt"), {largeFile});
    }
    ensureDialog();
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, boundedDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"BOUNDED");
    results.Clear();
    confirmAndStart(dialog);
    size_t peakTasks = 0;
    const auto boundDeadline = Clock::now() + std::chrono::seconds(20);
    while (dialog.fileRunning) {
        check(Clock::now() < boundDeadline);
        peakTasks = (std::max)(peakTasks, dialog.replaceTasks.size());
        pump();
    }
    check(peakTasks <= 8);
    check(dialog.fileErrors == 0 && dialog.foundFiles == 12 && dialog.fileHits == 24);
    check(files::Read(boundedDir / L"0.txt").utf8.substr(100, 7) == "BOUNDED");

    // Verify 24 MiB in-flight + 16 MiB pending does not spin UI wakeup messages while waiting on byte budget.
    const auto throttleDir = root / L"throttle_budget";
    std::filesystem::create_directories(throttleDir);
    {
        std::string file24(24 * 1024 * 1024, 'q');
        file24.replace(64, 6, "needle");
        std::string file16(16 * 1024 * 1024, 'r');
        file16.replace(64, 6, "needle");
        files::WriteAtomic(throttleDir / L"0_first_24m.txt", {file24});
        files::WriteAtomic(throttleDir / L"1_second_16m.txt", {file16});
    }
    {
        std::atomic<bool> throttleEntered{false};
        CommitHook hook{dialog, gate(), {}};
        check(hook.gateA != nullptr);
        dialog.onReplaceCommitLaunch = [&throttleEntered, event = hook.gateA.get()](const std::filesystem::path& path)
        {
            if (path.filename() == L"0_first_24m.txt")
            {
                throttleEntered.store(true);
                WaitForSingleObject(event, 10000);
            }
        };
        SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, throttleDir.c_str());
        SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
        SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"THROTTLED");
        results.Clear();
        confirmAndStart(dialog);
        until(
            [&]
            {
                return throttleEntered.load();
            });
        size_t idleWakeups = 0;
        const auto idleEnd = Clock::now() + std::chrono::milliseconds(100);
        while (Clock::now() < idleEnd)
        {
            MSG message{};
            if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE))
            {
                if (message.message == SearchDialog::FileSearchNotifyMessage)
                {
                    ++idleWakeups;
                }
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            else
            {
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
            }
        }
        check(idleWakeups <= 2);
        SetEvent(hook.gateA.get());
        until(
            [&]
            {
                return !dialog.fileRunning;
            });
    }
    check(dialog.fileErrors == 0 && dialog.foundFiles == 2 && dialog.fileHits == 2);
    check(files::Read(throttleDir / L"1_second_16m.txt").utf8.substr(64, 9) == "THROTTLED");

    // Verify *.* filter skips this process's staging/rollback files while still replacing user .tmp files.
    const auto stagingDir = root / L"staging_filter";
    std::filesystem::create_directories(stagingDir);
    const auto pidText = std::to_wstring(GetCurrentProcessId());
    const auto stagingTmp = stagingDir / (L"target.txt.multipad4-" + pidText + L"-0.tmp");
    const auto stagingBak = stagingDir / (L"target.txt.multipad4-rollback-" + pidText + L"-0.bak");
    const auto userTmp = stagingDir / L"user.tmp";
    files::WriteAtomic(stagingDir / L"target.txt", {"needle target\n"});
    files::WriteAtomic(userTmp, {"needle user\n"});
    files::WriteAtomic(stagingTmp, {"needle staging\n"});
    files::WriteAtomic(stagingBak, {"needle rollback\n"});
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, stagingDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.*");
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"CLEAN");
    results.Clear();
    confirmAndStart(dialog);
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileErrors == 0 && dialog.foundFiles == 2 && dialog.fileHits == 2);
    check(files::Read(stagingDir / L"target.txt").utf8 == "CLEAN target\n");
    check(files::Read(userTmp).utf8 == "CLEAN user\n");
    check(files::Read(stagingTmp).utf8 == "needle staging\n");
    check(files::Read(stagingBak).utf8 == "needle rollback\n");
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");

    // Release each failing candidate and its successor only after the first disk commit.
    const auto first = root / L"first.txt";
    const auto last = root / L"last.txt";
    const auto legacy = root / L"legacy.txt";
    const auto rejected = root / L"rejected.txt";
    files::WriteAtomic(legacy, {"needle\n"});
    files::WriteAtomic(rejected, {"needle\n"});
    auto* mapped = frame.NewDocument();
    check(mapped != nullptr);
    mapped->path = legacy;
    mapped->OpenFastFile(legacy, {}, files::Latin1);
    check(mapped->FastView() && mapped->encoding == files::Latin1);
    check(frame.Active() == mapped);
    auto verifyFailure = [&](const std::filesystem::path& failed, const char* reason, const std::string& needle,
                             const std::string& replacement)
    {
        const auto before = mapped->fastView->Model().Capture();
        files::WriteAtomic(first, {needle + " " + needle + "\n", files::Encoding::Utf8Bom});
        files::WriteAtomic(last, {needle + "\n", files::Encoding::Utf8Bom});
        results.Clear();
        SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, root.c_str());
        SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, files::FromUtf8(needle).c_str());
        SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, files::FromUtf8(replacement).c_str());
        confirmAndStart(dialog);
        check(dialog.fileRunning);
        dialog.replaceWalkDone = true;
        dialog.replacePendingPaths.push_back({first});
        dialog.replaceBlockedAliases = {{failed}, {last}};
        {
            // Keep committed rows unpublished across UI time slices.
            SearchResultsPane::Batch batch(results);
            const auto deadline = Clock::now() + std::chrono::seconds(10);
            while (dialog.fileRunning)
            {
                check(Clock::now() < deadline);
                dialog.FileStep();
                Sleep(1);
            }
        }
        check(dialog.fileHits == 3 && dialog.foundFiles == 2 && dialog.fileErrors == 1);
        check(!dialog.HasPendingReplacement() && dialog.replaceBlockedAliases.empty() &&
              dialog.replacePendingPaths.empty());
        check(files::Read(first).utf8 == replacement + " " + replacement + "\n");
        check(files::Read(last).utf8 == replacement + "\n");
        check(files::Read(failed).utf8 == "needle\n" && mapped->Range(0, 7) == "needle\n");
        check(mapped->fastView->Model().Capture().root == before.root);
        check(!mapped->fastView->CanUndo() && !mapped->fastView->CanRedo());
        std::string rows(static_cast<size_t>(SendMessageW(results.editor, SCI_GETLENGTH, 0, 0)) + 1, '\0');
        SendMessageW(results.editor, SCI_GETTEXT, rows.size(), reinterpret_cast<LPARAM>(rows.data()));
        const auto skipped = rows.find("Skipped " + files::ToUtf8(failed.wstring()) + ": ");
        check(skipped != std::string::npos && rows.find("first.txt") < skipped &&
              rows.find("last.txt", skipped) != std::string::npos);
        check(rows.find(reason, skipped) != std::string::npos);
    };
    {
        ScopedTestHook hook(dialog.beforeReplacePrepare,
                            [rejected](const std::filesystem::path& path)
                            {
                                if (path == rejected)
                                {
                                    throw std::runtime_error("Injected prepare failure");
                                }
                            });
        verifyFailure(rejected, "Injected prepare failure", "needle", "中");
    }
    verifyFailure(legacy, "cannot represent", "needle", "中");
    verifyFailure(legacy, "cannot represent", "文", "中");
    FastFileView::SeekTestHooks::failSeekDecode = true;
    verifyFailure(legacy, "Injected FastFileView decode failure", "needle", "X");
    mapped->fastView->SetReadOnly(true);
    verifyFailure(legacy, "read-only", "needle", "中");
    check(frame.Close(frame.tabs.GetActivePage()));

    // 9. Window destruction during active replacement invalidates wakeup and retires cleanly.
    ensureDialog();
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, boundedDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"BOUNDED");
    SetDlgItemTextW(dialog.hwnd, IDC_REPLACETEXT, L"FINAL");
    results.Clear();
    confirmAndStart(dialog);
    probe.DestroyActiveWindow();
    check(!dialog.hwnd && !dialog.fileRunning && !dialog.fileWakeup);
    until([&] {
        dialog.ServiceReplacement();
        return !dialog.HasPendingReplacement();
    });
    for (int i = 0; i < 20; ++i) pump();

    results.Clear();
    results.Hide();
    results.visible = false;
    anchorDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));
}
