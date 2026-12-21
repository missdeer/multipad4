#pragma once
#include "../plugins/GitBlame/Blame.h"
#include "../plugins/LSPClient/Protocol.h"
#include "../plugins/PluginApi.h"
#include "AsyncBaselineResources.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <psapi.h>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

inline void RunP108Benchmark(MainFrame& frame, const std::filesystem::path& outPath, bool lspOnly = false) {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("P1-08 benchmark failed at line " + std::to_string(where.line()));
    };
    auto elapsedMs = [](Clock::time_point start) {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    auto fnv = [](std::string_view sv) {
        uint64_t h = 14695981039346656037ULL;
        for (unsigned char c : sv) {
            h ^= c;
            h *= 1099511628211ULL;
        }
        return h;
    };
    auto summarize = [](std::vector<double> samples) {
        std::sort(samples.begin(), samples.end());
        const size_t n = samples.size();
        const double median = (n % 2 == 1) ? samples[n / 2] : 0.5 * (samples[n / 2 - 1] + samples[n / 2]);
        const size_t p95Idx = (std::min)(n - 1, static_cast<size_t>(0.95 * static_cast<double>(n - 1)));
        return std::tuple{median, samples[p95Idx], samples.back()};
    };
    auto peakPrivate = []() -> SIZE_T {
        PROCESS_MEMORY_COUNTERS_EX pmc{};
        pmc.cb = sizeof(pmc);
        if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
            return pmc.PrivateUsage;
        return 0;
    };

    const auto root = fs::temp_directory_path() / (L"multipad-p108-bench-" + std::to_wstring(GetCurrentProcessId()));
    fs::create_directories(root);
    struct Cleanup {
        fs::path path;
        ~Cleanup() {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    } cleanup{root};

    std::ostringstream report;

    // --- Part 1: LSPClient incremental sync, hover, and format-on-save ---
    {
        auto lspPlugin =
            std::ranges::find_if(frame.plugins.plugins, [](const auto& p) { return p.module == L"LSPClient.dll"; });
        require(lspPlugin != frame.plugins.plugins.end());
        auto lspItem = [&](std::wstring_view label) -> FuncItem& {
            for (int i = 0; i < lspPlugin->count; ++i) {
                const std::wstring_view name(lspPlugin->items[i]._itemName);
                if (label == name.substr(0, name.find(L'\t'))) return lspPlugin->items[i];
            }
            throw std::runtime_error("Missing LSP command");
        };
        const auto savedConfig = frame.plugins.config;
        struct RestoreLsp {
            PluginHost& host;
            fs::path config;
            PFUNCPLUGINCMD stop;
            ~RestoreLsp() {
                stop();
                host.config = std::move(config);
            }
        } restoreLsp{frame.plugins, savedConfig, lspItem(L"Stop")._pFunc};

        const auto lspDir = root / L"lsp";
        fs::create_directories(lspDir / L".lsp-bench-root");
        frame.plugins.config = lspDir;
        wchar_t exe[32768]{};
        GetModuleFileNameW(nullptr, exe, _countof(exe));
        const auto server = fs::path(exe).parent_path() / L"plugins/LSPClient/lsp_tests.exe";
        const lsp::Json settings{
            {"servers",
             lsp::Json::array({{{"languageId", "test"},
                                {"extensions", lsp::Json::array({".lsptest"})},
                                {"rootMarkers", lsp::Json::array({".lsp-bench-root"})},
                                {"command", lsp::Json::array({files::ToUtf8(server.wstring()), "--bench-lsp"})}}})}};
        files::WriteAtomic(lspDir / L"LSPClient.json", {settings.dump()});

        // Build a ~657 KiB UTF-8 document with ASCII, Chinese, emoji, and CRLF.
        std::string docText = "// fmtA\r\n";
        docText.reserve(700 * 1024);
        for (int i = 0; i < 18000; ++i) {
            docText += "int value_";
            docText += std::to_string(i);
            docText += " = 42; // 中文 😀\r\n";
        }
        docText += "int tailSymbol = 1;\r\n";
        require(docText.size() == 672920);
        const auto srcFile = lspDir / L"bench.lsptest";
        files::WriteAtomic(srcFile, {docText});

        lspItem(L"Stop")._pFunc();
        // Ensure Incremental + Format on save are enabled via commands before start.
        SCNotification ready{};
        ready.nmhdr.code = NPPN_READY;
        lspPlugin->notify(&ready);
        if (!(GetMenuState(GetSubMenu(lspPlugin->submenu, GetMenuItemCount(lspPlugin->submenu) - 1),
                           lspItem(L"Incremental document synchronization")._cmdID, MF_BYCOMMAND) &
              MF_CHECKED))
            lspItem(L"Incremental document synchronization")._pFunc();
        if (!(GetMenuState(GetSubMenu(lspPlugin->submenu, GetMenuItemCount(lspPlugin->submenu) - 1),
                           lspItem(L"Format on save")._cmdID, MF_BYCOMMAND) &
              MF_CHECKED))
            lspItem(L"Format on save")._pFunc();

        require(frame.Open(srcFile));
        auto* doc = frame.Active();
        frame.ShowWindow(SW_SHOWNORMAL);
        SetForegroundWindow(frame);
        SetFocus(doc->hwnd);

        auto pump = [&](auto predicate) {
            const auto end = GetTickCount64() + 15000;
            do {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (predicate()) return true;
                MsgWaitForMultipleObjects(0, nullptr, FALSE, 2, QS_ALLINPUT);
            } while (GetTickCount64() < end);
            return false;
        };
        // The mock server can answer hover only after didOpen. Exclude this probe from timing.
        {
            const auto pos = doc->Send(SCI_GETLENGTH) - 5;
            doc->Send(SCI_GOTOPOS, pos);
            SCNotification dwell{};
            dwell.nmhdr.hwndFrom = doc->hwnd;
            dwell.nmhdr.code = SCN_DWELLSTART;
            dwell.position = pos;
            const auto warmupDeadline = GetTickCount64() + 5000;
            while (!doc->Send(SCI_CALLTIPACTIVE) && GetTickCount64() < warmupDeadline) {
                frame.plugins.ScintillaNotification(dwell);
                const auto waitUntil = GetTickCount64() + 50;
                pump([&] { return doc->Send(SCI_CALLTIPACTIVE) != 0 || GetTickCount64() >= waitUntil; });
            }
            require(doc->Send(SCI_CALLTIPACTIVE) != 0);
            doc->Send(SCI_CALLTIPCANCEL);
        }

        std::unique_ptr<baseline::ResourceCounter> resourceCounter;
        if (lspOnly)
            resourceCounter = std::make_unique<baseline::ResourceCounter>();
        const auto resourceBefore = lspOnly ? resourceCounter->Sample(true) : baseline::Resources{};
        // Benchmark 1: Incremental edit near the end of the document + hover roundtrip.
        std::vector<double> syncHoverMs;
        uint64_t lastHash = 0;
        for (int it = 0; it < 20; ++it) {
            const auto tailPos = doc->Send(SCI_GETLENGTH) - 3;
            doc->Send(SCI_GOTOPOS, tailPos);
            const auto t0 = Clock::now();
            doc->Send(SCI_INSERTTEXT, tailPos, reinterpret_cast<LPARAM>("x"));
            const auto hoverPos = doc->Send(SCI_GETLENGTH) - 4;
            doc->Send(SCI_GOTOPOS, hoverPos);
            SCNotification dwell{};
            dwell.nmhdr.hwndFrom = doc->hwnd;
            dwell.nmhdr.code = SCN_DWELLSTART;
            dwell.position = hoverPos;
            frame.plugins.ScintillaNotification(dwell);
            require(pump([&] { return doc->Send(SCI_CALLTIPACTIVE) != 0; }));
            const double dt = elapsedMs(t0);
            syncHoverMs.push_back(dt);
            lastHash = fnv(doc->Text());
            doc->Send(SCI_CALLTIPCANCEL);
        }
        const auto [shMed, shP95, shMax] = summarize(syncHoverMs);
        for (size_t i = 0; i < syncHoverMs.size(); ++i)
            report << "sample,hover," << i << "," << syncHoverMs[i] << "\n";
        report << "lsp_sync_hover_657kib bytes=" << doc->Send(SCI_GETLENGTH) << " iters=" << syncHoverMs.size()
               << " median_ms=" << std::fixed << std::setprecision(3) << shMed
               << (lspOnly ? std::string{} : " p95_ms=" + std::to_string(shP95)) << " max_ms=" << shMax
               << " hash=" << std::hex << lastHash << std::dec << " private_bytes=" << peakPrivate() << "\n";

        // Benchmark 2: Format-on-save (includes workspace/configuration server request roundtrip).
        std::vector<double> fmtSaveMs;
        for (int it = 0; it < 15; ++it) {
            const auto tailPos = doc->Send(SCI_GETLENGTH) - 2;
            doc->Send(SCI_INSERTTEXT, tailPos, reinterpret_cast<LPARAM>("y"));
            const auto t0 = Clock::now();
            require(frame.Save(*doc));
            fmtSaveMs.push_back(elapsedMs(t0));
            const auto firstLine = doc->Range(0, 7);
            require(firstLine == (it % 2 == 0 ? "// fmtB" : "// fmtA"));
        }
        const auto [fsMed, fsP95, fsMax] = summarize(fmtSaveMs);
        const auto savedHash = fnv(doc->Text());
        for (size_t i = 0; i < fmtSaveMs.size(); ++i)
            report << "sample,format_save," << i << "," << fmtSaveMs[i] << "\n";
        report << "lsp_format_on_save_657kib bytes=" << doc->Send(SCI_GETLENGTH) << " iters=" << fmtSaveMs.size()
               << " median_ms=" << std::fixed << std::setprecision(3) << fsMed
               << (lspOnly ? std::string{} : " p95_ms=" + std::to_string(fsP95)) << " max_ms=" << fsMax
               << " hash=" << std::hex << savedHash << std::dec << " private_bytes=" << peakPrivate() << "\n";

        if (lspOnly) {
            const auto after = resourceCounter->Sample(true);
            report << "resources,plugin,cpu_tree_ms=" << baseline::CpuDelta(resourceBefore, after)
                   << ",context_switches_observed=" << after.contextSwitches - resourceBefore.contextSwitches
                   << ",threads_tree=" << after.threads << ",private_tree_bytes=" << after.privateBytes
                   << ",working_set_tree_bytes=" << after.workingSet << ",observer_cpu_ms=" << after.observerCpuMs
                   << "\n";
        }
        doc->Send(SCI_SETSAVEPOINT);
        require(frame.Close(frame.tabs.GetActivePage(), false));
    }

    // --- Part 2: GitBlame pipe execution, cancellation, and UI cursor rendering ---
    if (!lspOnly) {
        auto blamePlugin =
            std::ranges::find_if(frame.plugins.plugins, [](const auto& p) { return p.module == L"GitBlame.dll"; });
        require(blamePlugin != frame.plugins.plugins.end());
        const auto repoDir = root / L"blame";
        fs::create_directories(repoDir);
        std::atomic<unsigned> gen{0};
        auto git = [&](std::vector<std::wstring> args) { return blame::Git(repoDir, args, gen, 0); };
        git({L"init", L"-q"});
        git({L"config", L"user.name", L"Bench User"});
        git({L"config", L"user.email", L"bench@example.test"});
        git({L"config", L"commit.gpgsign", L"false"});

        const auto blameFile = repoDir / L"large_blame.cpp";
        std::string content;
        content.reserve(600 * 1024);
        for (int c = 0; c < 40; ++c) {
            for (int l = 0; l < 250; ++l) {
                content += "int line_";
                content += std::to_string(c * 250 + l);
                content += " = ";
                content += std::to_string(c);
                content += "; // 中文 😀\n";
            }
            files::WriteAtomic(blameFile, {content});
            git({L"add", L"--", blameFile.filename().wstring()});
            git({L"commit", L"-qm", L"Batch commit " + std::to_wstring(c)});
        }

        // Modified snapshot
        std::string modified = content;
        modified.insert(0, "// modified header\n");

        std::vector<double> loadUnmodMs, loadModMs;
        size_t linesCount = 0, commitsCount = 0;
        uint64_t modHash = 0;
        blame::Data lastUnmod;
        for (int it = 0; it < 7; ++it) {
            const auto t0 = Clock::now();
            auto d = blame::Load(blameFile, {content, files::Encoding::Utf8}, gen, 0);
            loadUnmodMs.push_back(elapsedMs(t0));
            linesCount = d.lines.size();
            commitsCount = d.commits.size();
            lastUnmod = std::move(d);
        }
        for (int it = 0; it < 7; ++it) {
            const auto t0 = Clock::now();
            auto d = blame::Load(blameFile, {modified, files::Encoding::Utf8}, gen, 0);
            loadModMs.push_back(elapsedMs(t0));
            require(d.lines.size() == lastUnmod.lines.size() + 1);
            require(d.lines[0] == std::string(40, '0'));
            for (size_t li = 0; li < lastUnmod.lines.size(); ++li)
                require(d.lines[li + 1] == lastUnmod.lines[li]);
            uint64_t h = 14695981039346656037ULL;
            for (const auto& lineHash : d.lines) {
                const bool uncommitted = lineHash.find_first_not_of('0') == std::string::npos;
                const std::string_view label = uncommitted ? "uncommitted" : d.commits.at(lineHash).summary;
                for (unsigned char c : label) {
                    h ^= c;
                    h *= 1099511628211ULL;
                }
                h ^= '\n';
                h *= 1099511628211ULL;
            }
            modHash = h;
        }
        const auto [buMed, buP95, buMax] = summarize(loadUnmodMs);
        const auto [bmMed, bmP95, bmMax] = summarize(loadModMs);
        report << "git_blame_load_unmodified bytes=" << content.size() << " lines=" << linesCount
               << " commits=" << commitsCount << " median_ms=" << std::fixed << std::setprecision(3) << buMed
               << " p95_ms=" << buP95 << " max_ms=" << buMax << "\n";
        report << "git_blame_load_modified bytes=" << modified.size() << " median_ms=" << std::fixed
               << std::setprecision(3) << bmMed << " p95_ms=" << bmP95 << " max_ms=" << bmMax << " hash=" << std::hex
               << modHash << std::dec << "\n";

        // UI cursor movement across 10,000 lines + details popup latency
        require(frame.Open(blameFile));
        auto* doc = frame.Active();
        auto waitUi = [&](auto predicate, std::source_location where = std::source_location::current()) {
            const auto end = GetTickCount64() + 15000;
            while (!predicate() && GetTickCount64() < end) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                if (!predicate()) MsgWaitForMultipleObjects(0, nullptr, FALSE, 2, QS_ALLINPUT);
            }
            require(predicate(), where);
        };
        doc->Send(SCI_GOTOPOS, 0);
        waitUi([&] { return doc->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0; });

        std::vector<double> renderMs;
        for (int i = 0; i < 400; ++i) {
            const LRESULT targetLine = (i * 25) % 10000;
            const auto t0 = Clock::now();
            doc->Send(SCI_GOTOLINE, targetLine);
            renderMs.push_back(elapsedMs(t0));
        }
        const auto [grMed, grP95, grMax] = summarize(renderMs);
        report << "git_blame_cursor_render iters=" << renderMs.size() << " median_ms=" << std::fixed
               << std::setprecision(3) << grMed << " p95_ms=" << grP95 << " max_ms=" << grMax << "\n";

        // Details popup open latency across 5 different commits
        std::vector<double> detailsMs;
        for (int i = 0; i < 5; ++i) {
            const LRESULT targetLine = i * 250 + 5;
            doc->Send(SCI_GOTOLINE, targetLine);
            waitUi([&] { return doc->Send(SCI_EOLANNOTATIONGETTEXT, targetLine) > 0; });
            const auto t0 = Clock::now();
            require(frame.plugins.Execute(blamePlugin->items[1]._cmdID));
            HWND popup = nullptr;
            waitUi([&] {
                popup = FindWindowW(L"MultiPad4.GitBlame.Popup", L"Git Blame");
                return popup && IsWindowVisible(popup);
            });
            detailsMs.push_back(elapsedMs(t0));
            SendMessageW(popup, WM_CLOSE, 0, 0);
        }
        const auto [gdMed, gdP95, gdMax] = summarize(detailsMs);
        report << "git_blame_details_popup iters=" << detailsMs.size() << " median_ms=" << std::fixed
               << std::setprecision(3) << gdMed << " p95_ms=" << gdP95 << " max_ms=" << gdMax
               << " private_bytes=" << peakPrivate() << "\n";

        require(frame.Close(frame.tabs.GetActivePage(), false));
    }

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc));
    report << "process_memory peak_working_set=" << pmc.PeakWorkingSetSize << " private_bytes=" << pmc.PrivateUsage
           << "\n";

    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    out << report.str();
}
