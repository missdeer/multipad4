#pragma once
#include "../src/MainFrame.h"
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

inline void RunFileSearchWakeupBenchmark(MainFrame& frame, const wchar_t* output) {
    using Clock = std::chrono::steady_clock;
    auto check = [](bool condition, std::source_location where = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("File search benchmark failed at line " + std::to_string(where.line()));
    };
    auto uiCpu = [&] {
        FILETIME created{}, exited{}, kernel{}, user{};
        check(GetThreadTimes(GetCurrentThread(), &created, &exited, &kernel, &user));
        auto ticks = [](FILETIME value) {
            return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime;
        };
        return (ticks(kernel) + ticks(user)) / 10000.0;
    };
    const auto root =
        std::filesystem::temp_directory_path() / (L"MultiPad4-fs-bench-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);

    const auto smallDir = root / L"small";
    const auto mediumDir = root / L"medium";
    const auto openDir = root / L"open";
    std::filesystem::create_directories(smallDir);
    std::filesystem::create_directories(mediumDir);
    std::filesystem::create_directories(openDir);

    for (int i = 0; i < 400; ++i) {
        const std::string body =
            (i % 2 == 0) ? "alpha needle beta\r\n中文 needle tail\n" : "prefix needle middle\nneedle suffix\r\n";
        files::WriteAtomic(smallDir / (std::to_wstring(i) + L".txt"), {body});
    }

    {
        std::string medBody(512 * 1024, 'x');
        for (int m = 0; m < 10; ++m) {
            const size_t pos = static_cast<size_t>(m) * 48 * 1024 + 100;
            medBody.replace(pos, 8, "needle\r\n");
        }
        for (int i = 0; i < 32; ++i)
            files::WriteAtomic(mediumDir / (std::to_wstring(i) + L".txt"), {medBody});
    }

    const auto openPath = openDir / L"large_open.txt";
    {
        std::string diskPlaceholder = "placeholder\n";
        files::WriteAtomic(openPath, {diskPlaceholder});
        for (int i = 0; i < 20; ++i)
            files::WriteAtomic(openDir / (L"extra_" + std::to_wstring(i) + L".txt"), {"needle one\nneedle two\n"});
    }

    std::string openText(32 * 1024 * 1024, 'a');
    for (int m = 0; m < 32; ++m) {
        const size_t pos = static_cast<size_t>(m) * 1000000 + 256;
        openText.replace(pos, 8, "needle\r\n");
    }

    frame.ShowWindow(SW_SHOWMAXIMIZED);
    frame.UpdateLayout();
    UpdateWindow(frame);
    check(IsWindowVisible(frame) && !IsIconic(frame));
    auto* openDoc = frame.NewDocument();
    check(openDoc != nullptr);
    openDoc->path = openPath;
    openDoc->Load({openText});
    openDoc->Send(SCI_SETSAVEPOINT);
    openText.clear();
    openText.shrink_to_fit();

    std::ofstream out{std::filesystem::path(output)};
    out << "workload,run,elapsed_ms,longest_callback_ms,p95_callback_ms,wakeup_dispatches,private_delta_bytes,sampled_"
           "peak_private_delta_bytes,hits,files,rows,first_applied_ms,input_ms,first_results_paint_ms,ui_cpu_ms\n";

    auto runOne = [&](const char* name, const std::filesystem::path& dir, size_t expectedHits, size_t expectedFiles,
                      int runs) {
        for (int run = 0; run < runs; ++run) {
            frame.ShowSearch(false);
            auto& dialog = frame.searchDialog;
            auto& results = frame.searchResults;
            results.Clear();
            dialog.SetPage(2);
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, dir.c_str());
            SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
            SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
            results.Reveal();
            frame.UpdateLayout();
            check(IsWindowVisible(results.editor) && IsWindowVisible(openDoc->hwnd));
            RECT resultRectangle{};
            check(GetClientRect(results.editor, &resultRectangle) && resultRectangle.right > 0 &&
                  resultRectangle.bottom > 0);
            RECT inputRectangle{};
            check(GetClientRect(openDoc->hwnd, &inputRectangle) && inputRectangle.right > 0 &&
                  inputRectangle.bottom > 0);
            openDoc->Send(SCI_GOTOPOS, 0);
            struct UiProbe {
                Clock::time_point start;
                HWND inputWindow, resultsWindow;
                double inputMs = -1, paintMs = -1;
                bool applied = false;
                static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR id,
                                                  DWORD_PTR data) {
                    auto& probe = *reinterpret_cast<UiProbe*>(data);
                    const bool update = message == WM_PAINT && GetUpdateRect(window, nullptr, FALSE);
                    const auto result = DefSubclassProc(window, message, w, l);
                    if (message == WM_KEYDOWN && w == VK_RIGHT && id == 1 && probe.inputMs < 0 &&
                        SendMessageW(window, SCI_GETCURRENTPOS, 0, 0) == 1)
                        probe.inputMs = std::chrono::duration<double, std::milli>(Clock::now() - probe.start).count();
                    if (update && id == 2 && probe.applied && probe.paintMs < 0 && IsWindowVisible(window) &&
                        !GetUpdateRect(window, nullptr, FALSE))
                        probe.paintMs = std::chrono::duration<double, std::milli>(Clock::now() - probe.start).count();
                    return result;
                }
                ~UiProbe() {
                    RemoveWindowSubclass(inputWindow, Procedure, 1);
                    RemoveWindowSubclass(resultsWindow, Procedure, 2);
                }
            } probe{{}, openDoc->hwnd, results.editor};
            check(SetWindowSubclass(probe.inputWindow, UiProbe::Procedure, 1, reinterpret_cast<DWORD_PTR>(&probe)));
            check(SetWindowSubclass(probe.resultsWindow, UiProbe::Procedure, 2, reinterpret_cast<DWORD_PTR>(&probe)));

            PROCESS_MEMORY_COUNTERS_EX before{}, after{};
            before.cb = sizeof(before);
            after.cb = sizeof(after);
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&before),
                                 sizeof(before));
            std::atomic<SIZE_T> peak{before.PrivateUsage};
            std::jthread sampler([&](const std::stop_token& stop) {
                while (!stop.stop_requested()) {
                    PROCESS_MEMORY_COUNTERS_EX sample{};
                    sample.cb = sizeof(sample);
                    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&sample),
                                         sizeof(sample));
                    peak.store((std::max)(peak.load(), sample.PrivateUsage));
                    Sleep(1);
                }
            });

            std::vector<double> slices;
            slices.reserve(256);
            const auto cpuBefore = uiCpu();
            const auto started = Clock::now();
            probe.start = started;
            double firstApplied = -1;
            auto observeApplication = [&] {
                if (firstApplied < 0 && dialog.foundFiles && results.lines.size() > 1) {
                    firstApplied = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
                    probe.applied = true;
                    InvalidateRect(results.editor, nullptr, FALSE);
                }
            };
            check(PostMessageW(openDoc->hwnd, WM_KEYDOWN, VK_RIGHT, 0));
            auto step = Clock::now();
            dialog.Execute(IDC_SEARCH_FILES);
            slices.push_back(std::chrono::duration<double, std::milli>(Clock::now() - step).count());
            observeApplication();
            const auto deadline = Clock::now() + std::chrono::seconds(60);
            while (dialog.fileRunning || firstApplied < 0 || probe.inputMs < 0 || probe.paintMs < 0) {
                check(Clock::now() < deadline);
                MSG message{};
                if (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    step = Clock::now();
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                    observeApplication();
                    slices.push_back(std::chrono::duration<double, std::milli>(Clock::now() - step).count());
                } else {
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 10, QS_ALLINPUT);
                }
            }
            const auto elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
            const auto cpu = uiCpu() - cpuBefore;
            sampler.request_stop();
            sampler.join();
            GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&after),
                                 sizeof(after));

            check(dialog.fileHits == expectedHits && dialog.foundFiles == expectedFiles && dialog.fileErrors == 0);
            std::sort(slices.begin(), slices.end());
            const double longest = slices.empty() ? 0.0 : slices.back();
            const double p95 = slices.empty() ? 0.0 : slices[(slices.size() - 1) * 95 / 100];
            const long long privateDelta =
                static_cast<long long>(after.PrivateUsage) - static_cast<long long>(before.PrivateUsage);
            const SIZE_T peakDelta = peak.load() > before.PrivateUsage ? peak.load() - before.PrivateUsage : 0;

            out << name << ',' << run << ',' << elapsed << ',' << longest << ',' << p95 << ',' << slices.size() << ','
                << privateDelta << ',' << peakDelta << ',' << dialog.fileHits << ',' << dialog.foundFiles << ','
                << results.lines.size() << ',' << firstApplied << ',' << probe.inputMs << ',' << probe.paintMs << ','
                << cpu << '\n';
            out.flush();
            dialog.Close();
        }
    };

    runOne("small_files_400", smallDir, 800, 400, 6);
    runOne("medium_files_32x512k", mediumDir, 320, 32, 6);
    runOne("open_doc_32m_plus_20", openDir, 72, 21, 6);

    // Measure cancellation latency on medium_files_32x512k.
    for (int run = 0; run < 5; ++run) {
        frame.ShowSearch(false);
        auto& dialog = frame.searchDialog;
        auto& results = frame.searchResults;
        results.Clear();
        dialog.SetPage(2);
        SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, mediumDir.c_str());
        SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
        SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
        dialog.Execute(IDC_SEARCH_FILES);
        const auto waitStart = Clock::now();
        while (dialog.fileRunning && dialog.foundFiles == 0 && Clock::now() - waitStart < std::chrono::seconds(5)) {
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
        const auto cancelMs = std::chrono::duration<double, std::milli>(Clock::now() - cancelStart).count();
        check(!dialog.fileRunning && !dialog.fileTask && !dialog.openSearch);
        out << "cancel_active," << run << ',' << cancelMs << ',' << cancelMs << ',' << cancelMs << ",1,0,0,"
            << dialog.fileHits << ',' << dialog.foundFiles << ',' << results.lines.size() << ",-1,-1,-1,-1\n";
        out.flush();
    }

    frame.searchResults.Clear();
    frame.searchResults.Hide();
    frame.searchResults.visible = false;
    openDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));
    std::filesystem::remove_all(root, ignored);
}

inline void RunFileSearchWakeupTests(MainFrame& frame) {
    using Clock = std::chrono::steady_clock;
    auto check = [](bool condition, std::source_location where = std::source_location::current()) {
        if (!condition)
            throw std::runtime_error("File search wakeup regression at line " + std::to_string(where.line()));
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
        const auto deadline = Clock::now() + std::chrono::seconds(15);
        while (!predicate()) {
            check(Clock::now() < deadline);
            pump();
        }
    };

    const auto root =
        std::filesystem::temp_directory_path() / (L"MultiPad4-fs-wakeup-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ignored;
    std::filesystem::remove_all(root, ignored);
    const auto diskDir = root / L"disk";
    const auto mixedDir = root / L"mixed";
    const auto mappedDir = root / L"mapped";
    std::filesystem::create_directories(diskDir);
    std::filesystem::create_directories(mixedDir);
    std::filesystem::create_directories(mappedDir);

    // 1. Pure event-driven wakeup completes 200 files without WM_TIMER polling.
    for (int i = 0; i < 200; ++i)
        files::WriteAtomic(diskDir / (std::to_wstring(i) + L".txt"), {"alpha needle\r\n中文 needle\n"});

    frame.ShowWindow(SW_SHOWNORMAL);
    auto* anchorDoc = frame.NewDocument();
    check(anchorDoc != nullptr);
    frame.ShowSearch(false);
    auto& dialog = frame.searchDialog;
    auto& results = frame.searchResults;
    dialog.SetPage(2);
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, diskDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_FILTER, L"*.txt");
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");

    results.Clear();
    const auto eventBegin = Clock::now();
    dialog.Execute(IDC_SEARCH_FILES);
    until([&] { return !dialog.fileRunning; });
    const auto eventElapsed = std::chrono::duration<double, std::milli>(Clock::now() - eventBegin).count();
    check(dialog.fileHits == 400 && dialog.foundFiles == 200 && dialog.fileErrors == 0);
    // Must complete dramatically faster than 200 * 10ms = 2000ms timer-polled baseline.
    check(eventElapsed < 1500.0);

    // 2. Time-budgeted open-document snapshot capture yields to input/paint and respects revision mismatch.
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

    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, mixedDir.c_str());
    SetDlgItemTextW(dialog.hwnd, IDC_FINDTEXT, L"needle");
    results.Clear();
    dialog.Execute(IDC_SEARCH_FILES);
    // Post input & invalidate paint while search is running; paint/input must not be starved by posted notifications.
    InvalidateRect(openDoc->hwnd, nullptr, FALSE);
    PostMessageW(openDoc->hwnd, WM_KEYDOWN, VK_RIGHT, 0);
    const auto inputDeadline = Clock::now() + std::chrono::seconds(2);
    while (openDoc->Send(SCI_GETCURRENTPOS) == 0 || GetUpdateRect(openDoc->hwnd, nullptr, FALSE)) {
        if (Clock::now() >= inputDeadline) {
            throw std::runtime_error("Input/paint stalled: pos=" + std::to_string(openDoc->Send(SCI_GETCURRENTPOS)) +
                                     " updateRect=" + std::to_string(GetUpdateRect(openDoc->hwnd, nullptr, FALSE)) +
                                     " visible=" + std::to_string(IsWindowVisible(openDoc->hwnd)) +
                                     " running=" + std::to_string(dialog.fileRunning) +
                                     " yielding=" + std::to_string(dialog.fileYielding));
        }
        pump();
    }
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileHits == 24 && dialog.foundFiles == 17 && dialog.fileErrors == 0);

    // 3. Revision mismatch while open-document SearchTask is in flight discards stale hits and completes disk files.
    results.Clear();
    bool editedDuringOpenSearch = false;
    struct InjectedFailure : std::exception
    {
    };
    try
    {
        ScopedTestHook hook(dialog.beforeOpenSearchLaunch,
                            [&]
                            {
                                editedDuringOpenSearch = true;
                            });
        dialog.Execute(IDC_SEARCH_FILES);
        until(
            [&]
            {
                return editedDuringOpenSearch || !dialog.fileRunning;
            });
        throw InjectedFailure{};
    }
    catch (const InjectedFailure&)
    {
        check(!dialog.beforeOpenSearchLaunch);
    }
    check(editedDuringOpenSearch);
    // Mutate the open document immediately (bumps style.revision while SearchTask may be running or ready).
    openDoc->Send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("edited "));
    ++openDoc->style.revision;
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileErrors == 1 && dialog.foundFiles == 16 && dialog.fileHits == 16);

    // 4. Revision mismatch mid-capture (before SearchTask is launched) aborts openSearch safely.
    openDoc->Send(SCI_SETSAVEPOINT);
    openDoc->Load({std::string(8 * 1024 * 1024, 'c') + "needle"});
    openDoc->Send(SCI_SETSAVEPOINT);
    results.Clear();
    {
        int editsDuringCapture = 0;
        ScopedTestHook hook(dialog.afterOpenSearchSlice,
                            [&]
                            {
                                const auto& task = dialog.openSearch;
                                if (task->identity == openDoc->searchIdentity &&
                                    task->revision == openDoc->style.revision && task->offset > 0 &&
                                    task->offset < task->length && !task->search.Valid())
                                {
                                    openDoc->Send(SCI_SETTARGETRANGE, 0, 1);
                                    openDoc->Send(SCI_REPLACETARGET, 1, reinterpret_cast<LPARAM>("X"));
                                    ++openDoc->style.revision;
                                    ++editsDuringCapture;
                                }
                            });
        dialog.Execute(IDC_SEARCH_FILES);
        until(
            [&]
            {
                return !dialog.fileRunning;
            });
        check(editsDuringCapture == 1 && openDoc->Send(SCI_GETCHARAT, 0) == 'X');
        check(dialog.fileErrors == 1 && dialog.foundFiles == 16 && dialog.fileHits == 16);
    }

    // 5. Mapped FastFileView open document completes via event wakeup without WM_TIMER polling.
    const auto mappedPath = mappedDir / L"mapped.txt";
    files::WriteAtomic(mappedPath, {"mapped needle one\nmapped needle two\n"});
    auto* mappedDoc = frame.NewDocument();
    check(mappedDoc != nullptr);
    mappedDoc->path = mappedPath;
    mappedDoc->OpenFastFile(mappedPath, {}, files::Encoding::Utf8);
    auto* child = frame.tabs.Child(frame.tabs.GetActivePage());
    child->m_hWndClient = mappedDoc->ViewWindow();
    SetParent(mappedDoc->ViewWindow(), child->m_hWnd);
    child->UpdateLayout();

    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, mappedDir.c_str());
    results.Clear();
    dialog.Execute(IDC_SEARCH_FILES);
    until([&] { return !dialog.fileRunning; });
    check(dialog.fileHits == 2 && dialog.foundFiles == 1 && dialog.fileErrors == 0);

    // 6. Window destruction during active search invalidates wakeup and leaves no dangling posts.
    SetDlgItemTextW(dialog.hwnd, IDC_SEARCH_DIRECTORY, diskDir.c_str());
    results.Clear();
    dialog.Execute(IDC_SEARCH_FILES);
    const auto destroyBegin = Clock::now();
    DestroyWindow(dialog.hwnd);
    check(Clock::now() - destroyBegin < std::chrono::milliseconds(100));
    check(!dialog.hwnd && !dialog.fileRunning && !dialog.fileWakeup && !dialog.fileTask && !dialog.openSearch);
    // Pump residual messages to confirm no invalid HWND dereference occurs.
    for (int i = 0; i < 20; ++i) pump();

    // Clean up open documents and temporary files.
    results.Clear();
    results.Hide();
    results.visible = false;
    mappedDoc->fastView->Model().MarkSaved();
    check(frame.Close(frame.tabs.GetActivePage()));
    openDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));
    anchorDoc->Send(SCI_SETSAVEPOINT);
    check(frame.Close(frame.tabs.GetActivePage()));
    std::filesystem::remove_all(root, ignored);
}
