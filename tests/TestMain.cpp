#include "../src/win32/Application.h"
#include "../src/win32/MainFrame.h"
#include "SmokeTest.h"
#include "DpiFontTests.h"
#include "ThemeEnumerationTests.h"
#include "PrintingSeparatorTests.h"
#include "DeferredQueueTests.h"
#include "PluginIndexTests.h"
#include "SearchRetirementTests.h"
#include "FileSearchWakeupTests.h"
#include "FileReplaceWakeupTests.h"
#include "TabStripTests.h"
#include "FrameRefreshTests.h"
#include "EditTransformTests.h"
#include "CommentTests.h"
#include "ModelinePreferenceTests.h"
#include "PrivateClipboard.h"
#include "RichTextTests.h"
#include "SessionCaptureTests.h"
#include "AutoSaveCaptureTests.h"
#include "SaveWhitespaceTests.h"
#include "StatusStatisticsTests.h"
#include "StatusPresentationTests.h"
#ifdef MULTIPAD4_INDENT_TEST
#include "IndentReadTests.h"
#endif
#include "OrdinarySearchTests.h"
#include "LargeFileTests.h"
#include "PluginFeatureTests.h"
#include "PluginShutdownTests.h"
#include "LexerBaselineTests.h"
#include "ConfigurationBenchmark.h"
#include "QAArtifacts.h"
#ifdef MULTIPAD4_TEST_LSP_CLIENT
#include "LSPPluginTests.h"
#endif
#if defined(MULTIPAD4_TEST_LSP_CLIENT) && defined(MULTIPAD4_TEST_GIT_BLAME)
#include "AsyncEditorBaseline.h"
#include "P108Benchmark.h"
#endif
#ifdef MULTIPAD4_TEST_WEB_TOOLS
#include "WebToolsBenchmark.h"
#endif
#include <shellapi.h>
#include <cstdio>
#include <fstream>
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int count = 0;
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> arguments(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    auto args = arguments.get();
    std::unique_ptr<PrivateClipboard> privateClipboard;
    if (count == 2 && (wcscmp(args[1], L"--rich-text-test") == 0 || wcscmp(args[1], L"--rich-text-benchmark") == 0 ||
                       wcscmp(args[1], L"--p0-05-benchmark") == 0)) {
        try {
            privateClipboard = std::make_unique<PrivateClipboard>();
        } catch (const std::exception& error) {
            fprintf(stderr, "%s\n", error.what());
            return 1;
        }
    }
    if (count == 3 && wcscmp(args[1], L"--app-update-test") == 0) {
        const auto updateRestart = TakeAppUpdateRestart();
        try {
            TestAppUpdate(args[2]);
        } catch (const std::exception& error) {
            fprintf(stderr, "%s\n", error.what());
            return 1;
        }
        return 0;
    }
    if (count == 5 && wcscmp(args[1], L"--ini-merge-worker") == 0) {
        try {
            const std::filesystem::path target = args[2];
            const std::wstring workerId = args[3];
            const int iterations = _wtoi(args[4]);
            for (int iter = 0; iter < iterations; ++iter) {
                AppSettings s;
                s.Initialize(true);
                s.path = target;
                s.persistent = true;
                s.WriteString(L"Workers", (L"W" + workerId + L".Key").c_str(), L"val-" + std::to_wstring(iter));
                s.WriteString(L"Workers", (L"W" + workerId + L".Temp").c_str(), L"temp");
                s.Set(61000u + static_cast<UINT>(_wtoi(workerId.c_str())), iter);
                if (!s.Save()) {
                    fprintf(stderr,
                            "INI merge worker %ls iteration %d initial save failed, Win32 error %lu, path %ls\n",
                            workerId.c_str(), iter, GetLastError(), target.c_str());
                    return 2;
                }
                s.DeleteKey(L"Workers", (L"W" + workerId + L".Temp").c_str());
                if (!s.Save()) {
                    fprintf(stderr, "INI merge worker %ls iteration %d delete save failed, Win32 error %lu, path %ls\n",
                            workerId.c_str(), iter, GetLastError(), target.c_str());
                    return 3;
                }
            }
            return 0;
        } catch (const std::exception& error) {
            fprintf(stderr, "INI merge worker exception: %s\n", error.what());
            return 4;
        } catch (...) {
            fprintf(stderr, "INI merge worker unknown exception\n");
            return 4;
        }
    }
    bool pluginTest = count == 2 && wcscmp(args[1], L"--plugin-test") == 0;
    bool ordinaryTest =
        count == 2 && (wcscmp(args[1], L"--ordinary-search-test") == 0 || wcscmp(args[1], L"--ascii-search-test") == 0);
    bool ordinaryBenchmark = count == 3 && wcscmp(args[1], L"--ordinary-search-benchmark") == 0;
    bool tabStripTest = (count == 3 && wcscmp(args[1], L"--tab-strip-test") == 0) ||
                        (count == 2 && wcscmp(args[1], L"--tab-strip-layout-test") == 0);
    bool searchRetirementTest = count == 2 && wcscmp(args[1], L"--search-retirement-test") == 0;
    bool fileSearchWakeupTest = (count == 2 && wcscmp(args[1], L"--file-search-wakeup-test") == 0) ||
                                (count == 3 && wcscmp(args[1], L"--file-search-wakeup-benchmark") == 0);
    bool fileSearchBenchmark = count == 3 && wcscmp(args[1], L"--file-search-benchmark") == 0;
    bool fileReplaceWakeupTest = (count == 2 && wcscmp(args[1], L"--file-replace-wakeup-test") == 0) ||
                                 (count == 3 && wcscmp(args[1], L"--file-replace-wakeup-benchmark") == 0);
    bool fileReplaceBenchmark = count == 3 && wcscmp(args[1], L"--file-replace-benchmark") == 0;
    bool statusTest = count == 2 && wcscmp(args[1], L"--status-statistics-test") == 0;
    bool statusBenchmark = count == 3 && wcscmp(args[1], L"--status-statistics-benchmark") == 0;
    bool commentTest = count == 2 && wcscmp(args[1], L"--comment-test") == 0;
    bool commentBenchmark = count == 2 && wcscmp(args[1], L"--comment-benchmark") == 0;
    bool statusPresentation = count == 2 && wcscmp(args[1], L"--status-presentation-test") == 0;
    bool statusPresentationBenchmark = count == 2 && wcscmp(args[1], L"--status-presentation-benchmark") == 0;
    bool indentTest = false, indentBenchmark = false;
#ifdef MULTIPAD4_INDENT_TEST
    indentTest = count == 2 && wcscmp(args[1], L"--indent-read-test") == 0;
    indentBenchmark = count == 2 && wcscmp(args[1], L"--indent-read-benchmark") == 0;
#endif
    bool largeTest = count == 2 && wcscmp(args[1], L"--large-file-test") == 0;
    bool p203Benchmark = count == 3 && wcscmp(args[1], L"--p2-03-benchmark") == 0;
    bool noPluginsTest = count == 2 && wcscmp(args[1], L"--no-plugins-test") == 0;
    bool lexerBaseline = count == 3 && (wcscmp(args[1], L"--export-lexer-baseline") == 0 ||
                                        wcscmp(args[1], L"--check-lexer-baseline") == 0);
    bool printingSeparatorTest = count == 3 && wcscmp(args[1], L"--printing-separator-test") == 0;
    bool deferredQueueTest = count == 3 && wcscmp(args[1], L"--deferred-queue-test") == 0;
    bool pluginIndexTest = count == 3 && wcscmp(args[1], L"--plugin-index-test") == 0;
    bool settingsProfileTest = count == 3 && wcscmp(args[1], L"--settings-profile-test") == 0;
    bool configurationTest = count == 4 && wcscmp(args[1], L"--configuration-test") == 0;
    bool themeReport = count == 4 && wcscmp(args[1], L"--theme-report") == 0;
    bool benchmark = count == 3 && wcscmp(args[1], L"--configuration-benchmark") == 0;
    bool configurationMode = configurationTest || themeReport || benchmark;
    bool refreshTest = count == 2 && wcscmp(args[1], L"--frame-refresh-test") == 0;
    bool refreshBenchmark = count == 3 && wcscmp(args[1], L"--frame-refresh-benchmark") == 0;
    bool p005Benchmark = count == 2 && wcscmp(args[1], L"--p0-05-benchmark") == 0;
    bool modelineTest = count == 2 && wcscmp(args[1], L"--modeline-preference-test") == 0;
    bool modelineBenchmark = count == 2 && wcscmp(args[1], L"--modeline-preference-benchmark") == 0;
    bool transformTest = count == 2 && wcscmp(args[1], L"--edit-transform-test") == 0;
    bool transformBenchmark = count == 2 && wcscmp(args[1], L"--edit-transform-benchmark") == 0;
    bool saveWhitespaceTest = count == 2 && (wcscmp(args[1], L"--save-whitespace-test") == 0 ||
                                             wcscmp(args[1], L"--save-whitespace-benchmark") == 0);
    bool sessionCaptureTest = count == 2 && (wcscmp(args[1], L"--session-capture-test") == 0 ||
                                             wcscmp(args[1], L"--session-capture-benchmark") == 0);
    bool dpiFontTest = count == 2 && wcscmp(args[1], L"--dpi-font-test") == 0;
    bool themeEnumerationTest = count == 2 && (wcscmp(args[1], L"--theme-enumeration-test") == 0 ||
                                               wcscmp(args[1], L"--theme-enumeration-benchmark") == 0);
    bool autosaveCaptureTest = count == 2 && (wcscmp(args[1], L"--autosave-capture-test") == 0 ||
                                              wcscmp(args[1], L"--autosave-capture-benchmark") == 0);
    bool richTextTest = count == 2 && wcscmp(args[1], L"--rich-text-test") == 0;
    bool richTextBenchmark = count == 2 && wcscmp(args[1], L"--rich-text-benchmark") == 0;
    bool replacementTest = count == 2 && wcscmp(args[1], L"--file-replacement-test") == 0;
    bool lspTest = count == 3 && wcscmp(args[1], L"--lsp-test") == 0;
    bool asyncBaseline = count == 3 && wcscmp(args[1], L"--async-ui-baseline") == 0;
    bool p108Benchmark = asyncBaseline || (count == 3 && wcscmp(args[1], L"--p1-08-benchmark") == 0);
    bool webToolsTest = false, webToolsBenchmark = false;
#ifdef MULTIPAD4_TEST_WEB_TOOLS
    webToolsTest = count == 2 && wcscmp(args[1], L"--web-tools-test") == 0;
    webToolsBenchmark = count == 2 && wcscmp(args[1], L"--web-tools-benchmark") == 0;
#endif
    const bool pluginShutdownTest = count == 2 && wcscmp(args[1], L"--plugin-shutdown-test") == 0;
    PluginShutdownState pluginShutdownState;
    bool smoke = pluginShutdownTest || lspTest || p108Benchmark || webToolsTest || webToolsBenchmark || dpiFontTest ||
                 pluginIndexTest || settingsProfileTest || sessionCaptureTest || saveWhitespaceTest ||
                 themeEnumerationTest || autosaveCaptureTest || richTextTest || richTextBenchmark || modelineTest ||
                 modelineBenchmark || tabStripTest || transformTest || transformBenchmark || searchRetirementTest ||
                 fileSearchWakeupTest || fileSearchBenchmark || fileReplaceWakeupTest || fileReplaceBenchmark ||
                 refreshTest || refreshBenchmark || p005Benchmark || indentTest || indentBenchmark || replacementTest ||
                 statusTest || statusBenchmark || ordinaryTest || ordinaryBenchmark || configurationMode ||
                 lexerBaseline || noPluginsTest || (count == 2 && wcscmp(args[1], L"--smoke-test") == 0) ||
                 printingSeparatorTest || deferredQueueTest;
    bool report = count == 3 && wcscmp(args[1], L"--migration-report") == 0;
    if (statusPresentation || statusPresentationBenchmark) smoke = true;
    const bool fileWindowsTest = count == 2 && wcscmp(args[1], L"--file-windows-test") == 0;
    bool render = count == 3 && (wcscmp(args[1], L"--qa-render") == 0 || wcscmp(args[1], L"--qa-file-dialogs") == 0);
    if (commentTest || commentBenchmark) smoke = true;
    if (render) qaArtifactDirectory = std::filesystem::absolute(args[2]);
    ApplicationStartup startup;
    startup.isolated = fileWindowsTest || largeTest || p203Benchmark || smoke || report || render || pluginTest;
    startup.pluginsEnabled =
        !fileWindowsTest &&
        !(themeEnumerationTest || autosaveCaptureTest || sessionCaptureTest || saveWhitespaceTest || richTextTest ||
          richTextBenchmark || modelineTest || modelineBenchmark || tabStripTest || transformTest ||
          transformBenchmark || searchRetirementTest || fileSearchWakeupTest || fileSearchBenchmark ||
          fileReplaceWakeupTest || fileReplaceBenchmark || refreshTest || refreshBenchmark || p005Benchmark ||
          indentTest || indentBenchmark || statusTest || statusBenchmark || ordinaryTest || ordinaryBenchmark ||
          largeTest || p203Benchmark || report || lexerBaseline || configurationMode);
    if (statusPresentation || statusPresentationBenchmark) startup.pluginsEnabled = false;
    if (smoke || render) {
        startup.onlyPlugin = noPluginsTest || pluginShutdownTest ? L"__no_plugins__.dll" : L"__bundled__";
        startup.bundledModules = bundledTestModules;
    }
    if (lspTest) startup.onlyPlugin = L"LSPClient.dll";
    if (p108Benchmark) {
        static constexpr std::wstring_view p108Modules[] = {L"LSPClient", L"GitBlame"};
        startup.onlyPlugin = L"__bundled__";
        startup.bundledModules = p108Modules;
    }
    if (webToolsTest || webToolsBenchmark) startup.onlyPlugin = L"WebTools.dll";
    if (commentTest || commentBenchmark) startup.pluginsEnabled = false;
    if (startup.isolated)
        startup.run = [&](MainFrame& frame) {
            int result = 0;

            if (pluginTest) {
                frame.ShowWindow(SW_SHOWNORMAL);
                frame.ShowWindow(SW_SHOWNORMAL);
                frame.NewDocument();
            }
            frame.plugins.Ready();
            try {
                if (pluginShutdownTest) {
                    RunPluginShutdownTests(frame, pluginShutdownState);
                } else
#ifdef MULTIPAD4_INDENT_TEST
                    if (indentTest || indentBenchmark) {
                    RunIndentReadTests(frame, indentBenchmark);
                } else
#endif
#ifdef MULTIPAD4_TEST_LSP_CLIENT
                    if (lspTest) {
                    RunLSPPluginTests(frame, args[2]);
                } else
#endif
#if defined(MULTIPAD4_TEST_LSP_CLIENT) && defined(MULTIPAD4_TEST_GIT_BLAME)
                    if (p108Benchmark) {
                    if (asyncBaseline) {
                        const std::filesystem::path directory(args[2]);
                        std::filesystem::create_directories(directory);
                        baseline::RunEditorBaseline(frame, directory / L"editor.csv");
                        if (!GetEnvironmentVariableW(L"MULTIPAD4_PIPELINE_ONLY", nullptr, 0))
                            RunP108Benchmark(frame, directory / L"plugin.txt", true);
                    } else
                        RunP108Benchmark(frame, args[2]);
                } else
#endif
#ifdef MULTIPAD4_TEST_WEB_TOOLS
                    if (webToolsTest) {
                    auto* doc = frame.NewDocument();
                    if (!doc) throw std::runtime_error("Cannot create WebTools test document.");
                    RunWebToolsPluginTests(frame, *doc);
                    doc->Send(SCI_SETSAVEPOINT);
                    doc->encodingDirty = false;
                    frame.Close(frame.tabs.GetActivePage(), false);
                } else if (webToolsBenchmark) {
                    RunWebToolsBenchmarks(frame);
                } else
#endif
                    if (tabStripTest) {
                    RunTabStripTests(frame, count == 3 ? args[2] : nullptr);
                } else if (searchRetirementTest) {
                    RunSearchRetirementTests(frame);
                } else if (fileSearchWakeupTest) {
                    RunFileSearchWakeupTests(frame, count == 3 ? args[2] : nullptr);
                } else if (fileSearchBenchmark) {
                    RunFileSearchWakeupBenchmark(frame, args[2]);
                } else if (fileReplaceWakeupTest) {
                    RunFileReplaceWakeupTests(frame, count == 3 ? args[2] : nullptr);
                } else if (fileReplaceBenchmark) {
                    RunFileReplaceWakeupBenchmark(frame, args[2]);
                } else if (modelineTest || modelineBenchmark) {
                    RunModelinePreferenceTests(frame, modelineBenchmark);
                } else if (transformTest || transformBenchmark) {
                    RunEditTransformTests(frame, transformBenchmark);
                } else if (saveWhitespaceTest) {
                    RunSaveWhitespaceTests(frame, wcscmp(args[1], L"--save-whitespace-benchmark") == 0);
                } else if (dpiFontTest) {
                    RunDpiFontTests(frame);
                } else if (sessionCaptureTest) {
                    RunSessionCaptureTests(frame, wcscmp(args[1], L"--session-capture-benchmark") == 0);
                } else if (themeEnumerationTest) {
                    RunThemeEnumerationTests(frame, wcscmp(args[1], L"--theme-enumeration-benchmark") == 0);
                } else if (autosaveCaptureTest) {
                    RunAutoSaveCaptureTests(frame, wcscmp(args[1], L"--autosave-capture-benchmark") == 0);
                } else if (richTextTest || richTextBenchmark) {
                    RunRichTextTests(frame, richTextBenchmark);
                } else if (refreshTest) {
                    RunFrameRefreshTests(frame);
                } else if (refreshBenchmark) {
                    RunFrameRefreshBenchmark(frame, wcscmp(args[2], L"baseline") == 0);
                } else if (p005Benchmark) {
                    RunP005Benchmarks(frame);
                } else if (statusPresentation || statusPresentationBenchmark) {
                    RunStatusPresentationTests(frame, statusPresentationBenchmark);
                } else if (statusTest || statusBenchmark) {
                    RunStatusStatisticsTests(frame, statusBenchmark ? args[2] : nullptr);
                } else if (commentTest || commentBenchmark) {
                    RunCommentTests(frame, commentBenchmark);
                } else if (ordinaryTest) {
                    if (wcscmp(args[1], L"--ascii-search-test") == 0)
                        RunAsciiSearchTests(frame);
                    else
                        RunOrdinarySearchTests(frame);
                } else if (ordinaryBenchmark) {
                    RunOrdinarySearchBenchmark(frame, args[2]);
                } else if (printingSeparatorTest) {
                    RunPrintingSeparatorTests(frame, args[2]);
                } else if (deferredQueueTest) {
                    RunDeferredQueueTests(frame, args[2]);
                } else if (pluginIndexTest) {
                    RunPluginIndexTests(frame, args[2]);
                } else if (settingsProfileTest) {
                    RunSettingsProfileTests(args[2]);
                } else if (configurationTest) {
                    RunConfigurationFeatureTests(frame, args[2], args[3]);
                } else if (themeReport) {
                    RunThemeValidationReport(frame, args[2], args[3]);
                } else if (replacementTest) {
                    RunSearchDialogFeatureTests(frame);
                } else if (benchmark) {
                    RunConfigurationBenchmark(frame, args[2]);
                } else if (lexerBaseline) {
                    RunLexerBaseline(frame, args[2], wcscmp(args[1], L"--check-lexer-baseline") == 0);
                } else if (largeTest) {
                    RunLargeFileTests(frame);
                } else if (p203Benchmark) {
                    RunP203SegmentedBenchmark(frame, args[2]);
                } else if (pluginTest) {
                    RunPluginFeatureTests(frame);
                } else if (fileWindowsTest) {
                    RunFileWindowsTests(frame);
                } else if (smoke || render) {
                    if (render) frame.ShowWindow(SW_SHOWNORMAL);
                    if (render && wcscmp(args[1], L"--qa-file-dialogs") == 0)
                        RunFileDialogTests(frame);
                    else
                        RunSmokeTest(frame);
                } else {
                    frame.NewDocument();
                    std::ofstream out{std::filesystem::path(args[2])};
                    out << "{\n";
                    for (UINT id = 40000; id < 40800; ++id) {
                        auto state = frame.State(id);
                        out << (id == 40000 ? "" : ",\n") << "\"" << id
                            << "\": {\"supported\":" << (state.supported ? "true" : "false")
                            << ",\"enabled\":" << (state.enabled ? "true" : "false") << "}";
                    }
                    out << "\n}\n";
                }
            } catch (const std::exception& error) {
                fprintf(stderr, "%s\n", error.what());
                result = 4;
            }
            frame.plugins.Shutdown();
            if ((smoke || render) && MatepathTestWindow()) {
                fprintf(stderr, "Matepath plugin window survived shutdown\n");
                result = 4;
            }
            if ((smoke || render) && OpenDocumentsTestWindow()) {
                fprintf(stderr, "OpenDocuments plugin window survived shutdown\n");
                result = 4;
            }
            if (frame.IsWindow()) frame.DestroyWindow();
            return result;
        };
    if (smoke || render || privateClipboard)
        startup.beforeOleShutdown = [&](int result) {
            if ((smoke || render) && (MatepathTestWindow() || GetModuleHandleW(L"Matepath.dll") ||
                                      OpenDocumentsTestWindow() || GetModuleHandleW(L"OpenDocuments.dll"))) {
                fprintf(stderr, "Bundled pane plugin did not unload after frame destruction.\n");
                result = 4;
            }
            if (pluginShutdownTest &&
                (pluginShutdownState.returnedAfterShutdown != 1 || GetModuleHandleW(L"PluginShutdownFixture.dll"))) {
                fprintf(stderr, "Plugin callback did not return safely or its module did not unload.\n");
                result = 4;
            }
            if (privateClipboard && !privateClipboard->RestoreClipboard()) {
                fprintf(stderr, "Cannot restore private test clipboard.\n");
                return 4;
            }
            return result;
        };
    return RunApplication(instance, show, startup);
}
