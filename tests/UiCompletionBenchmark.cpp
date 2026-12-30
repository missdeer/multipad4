#include "../src/win32/Application.h"
#include "../src/win32/MainFrame.h"
#include "../src/win32/AutoSave.h"
#include "AutoSaveCaptureHooks.h"
#include "AutoSaveCaptureTests.h"
#include <fstream>
#include <shellapi.h>

namespace {
using Clock = std::chrono::steady_clock;
struct PaintProbe {
    HWND window;
    unsigned count = 0;
    static LRESULT CALLBACK Proc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) {
        if (m == WM_PAINT && IsWindowVisible(h)) ++reinterpret_cast<PaintProbe*>(data)->count;
        return DefSubclassProc(h, m, w, l);
    }
    explicit PaintProbe(HWND target) : window(target) {
        autosavecapturetest::Require(IsWindowVisible(window));
        autosavecapturetest::Require(SetWindowSubclass(window, Proc, 0x225, reinterpret_cast<DWORD_PTR>(this)) != 0);
    }
    ~PaintProbe() { RemoveWindowSubclass(window, Proc, 0x225); }
};
void Pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}
template <class F> void Until(F done) {
    const auto deadline = GetTickCount64() + 10000;
    while (!done()) {
        autosavecapturetest::Require(GetTickCount64() < deadline);
        Pump();
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
    }
}
unsigned long long Cpu() {
    FILETIME c{}, e{}, k{}, u{};
    autosavecapturetest::Require(GetThreadTimes(GetCurrentThread(), &c, &e, &k, &u) != 0);
    return ((static_cast<unsigned long long>(k.dwHighDateTime) << 32) | k.dwLowDateTime) +
           ((static_cast<unsigned long long>(u.dwHighDateTime) << 32) | u.dwLowDateTime);
}
void ValidateRetiredCleanup(MainFrame& frame, const std::filesystem::path& folder) {
    using autosavecapturetest::Require;
    auto* document = frame.NewDocument();
    Require(document != nullptr);
    document->path = folder / L"retired-owner.txt";
    files::WriteNew(document->path, {"original"});
    document->Load({"backup"});
    document->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("x"));
    frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 1);
    auto release = std::make_shared<std::atomic<bool>>(false);
    auto entered = std::make_shared<std::atomic<bool>>(false);
    auto exited = std::make_shared<std::atomic<bool>>(false);
    autosavetest::notifyCompletion = [release, entered, exited] {
        *entered = true;
        const auto deadline = GetTickCount64() + 5000;
        while (!release->load() && GetTickCount64() < deadline)
            Sleep(1);
        *exited = true;
    };
    autosavecapturetest::StartWrite(frame, *document);
    auto owner = frame.runtime.autoSaveWrites.front();
    struct ReleaseOnExit {
        std::shared_ptr<std::atomic<bool>> release;
        ~ReleaseOnExit() { *release = true; }
    } releaseOnExit{release};
    frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 0);
    frame.KillTimer(3);
    frame.runtime.workTimerArmed = false;
    CancelDocumentBackup(frame, *document);
    const auto deadline = GetTickCount64() + 5000;
    while (!entered->load()) {
        Require(GetTickCount64() < deadline);
        Sleep(1);
    }
    std::filesystem::path snapshot;
    for (const auto& file : std::filesystem::directory_iterator(folder))
        if (file.path().filename().native().starts_with(L"retired-owner.txt ") && file.path().extension() != L".ini")
            snapshot = file.path();
    Require(!snapshot.empty());
    PumpDocumentBackup(frame);
    Require(frame.runtime.autoSaveWrites.empty() && !std::filesystem::exists(snapshot) && !exited->load());
    Until([&] { return owner.use_count() == 1; });
    files::WriteNew(snapshot, {"replacement"});
    *release = true;
    auto destroy = work::Submit([owner = std::move(owner)]() mutable { owner.reset(); });
    Until([&] { return destroy.Ready(); });
    destroy.Get();
    Require(files::Read(snapshot).utf8 == "replacement");
    autosavetest::notifyCompletion = {};
    document->Send(SCI_SETSAVEPOINT);
    Require(frame.Close(frame.tabs.GetActivePage(), false));
}
void Run(MainFrame& frame, const std::filesystem::path& report, bool cleanupOnly) {
    using autosavecapturetest::Require;
    const auto folder =
        report.parent_path() / (cleanupOnly ? L"fixture-" + std::to_wstring(GetCurrentProcessId()) : L"fixture");
    std::filesystem::create_directories(folder);
    frame.settings = AppSettings{};
    frame.settings.Initialize(true);
    frame.settings.path = folder / L"settings.ini";
    frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 0);
    frame.ShowWindow(SW_SHOWNORMAL);
    if (!IsWindowVisible(frame)) frame.ShowWindow(SW_SHOWNORMAL);
    Require(IsWindowVisible(frame));
    frame.UpdateWindow();
    Require(SetWindowPos(frame, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW) !=
            0);
    if (cleanupOnly) {
        frame.settings.WriteString(L"AutoSave", L"PeriodMilliseconds", L"1");
        autosavetest::completionExperiment = true;
        ValidateRetiredCleanup(frame, folder);
        autosavetest::completionExperiment = false;
        return;
    }
    const auto mapped = folder / L"mapped.txt";
    files::WriteNew(mapped, {std::string(8 * 1024 * 1024, 'x') + "needle"});
    std::ofstream out(report);
    FastFileView::NotificationTestHooks::measuring = true;
    autosavetest::measureCompletion = true;
    out << "run,workload,mode,ready_apply_ms,timers,notifications,ui_cpu_ms,input_paint_ms\n";
    for (int run = -1; run < 20; ++run)
        for (bool callback : {false, true})
            for (bool fast : {true, false}) {
                auto* d = frame.NewDocument();
                Require(d != nullptr);
                size_t notifications = 0;
                struct Dispatcher {
                    MainFrame& frame;
                    size_t& notifications;
                } dispatcher{frame, notifications};
                std::shared_ptr<CompletionWakeup> wakeup;
                auto release = std::make_shared<std::atomic<bool>>(false);
                auto exited = std::make_shared<std::atomic<bool>>(false);
                HWND dispatch = CreateWindowW(L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
                Require(dispatch != nullptr);
                constexpr UINT Completed = WM_APP + 0x275;
                Require(SetWindowSubclass(
                            dispatch,
                            [](HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR data) -> LRESULT {
                                if (m == Completed) {
                                    auto& dispatcher = *reinterpret_cast<Dispatcher*>(data);
                                    ++dispatcher.notifications;
                                    PumpDocumentBackup(dispatcher.frame);
                                    return 0;
                                }
                                return DefSubclassProc(h, m, w, l);
                            },
                            1, reinterpret_cast<DWORD_PTR>(&dispatcher)) != 0);
                if (fast) {
                    d->OpenFastFile(mapped, {}, files::Encoding::Utf8);
                    auto* child = frame.tabs.Child(frame.tabs.GetActivePage());
                    child->m_hWndClient = d->ViewWindow();
                    SetParent(d->ViewWindow(), child->m_hWnd);
                    child->UpdateLayout();
                    ShowWindow(d->ViewWindow(), SW_SHOW);
                    frame.MDIMaximize(child->m_hWnd);
                    frame.UpdateLayout();
                    FastFileView::NotificationTestHooks::enabled = callback;
                    FastFileView::NotificationTestHooks::timers = FastFileView::NotificationTestHooks::notifications =
                        0;
                } else {
                    d->Load({std::string(4 * 1024 * 1024, 'a')});
                    d->Send(SCI_APPENDTEXT, 1, reinterpret_cast<LPARAM>("x"));
                    frame.settings.WriteString(L"AutoSave", L"PeriodMilliseconds", L"1");
                    autosavetest::completionExperiment = callback;
                    wakeup = std::make_shared<CompletionWakeup>(dispatch, Completed);
                    autosavetest::notifyCompletion = [wakeup, release, exited, run] {
                        wakeup->Notify();
                        const auto deadline = GetTickCount64() + 5000;
                        if (run == -1)
                            while (!release->load() && GetTickCount64() < deadline)
                                Sleep(1);
                        *exited = true;
                    };
                    autosavetest::workTimerCount = 0;
                }
                Pump();
                if (!fast) frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 1);
                const auto cpu = Cpu();
                const auto start = Clock::now();
                if (fast)
                    d->fastView->StartFind(L"needle", false, true, false, false);
                else
                    QueueDocumentBackups(frame);
                bool done = false;
                Until([&] {
                    done = fast ? !d->fastView->TaskPendingForTest()
                                : d->runtime.lastRecoveryRevision == d->style.revision;
                    return done;
                });
                const auto finished =
                    fast ? FastFileView::NotificationTestHooks::finished : autosavetest::writeFinished;
                const auto applied = fast ? FastFileView::NotificationTestHooks::applied : autosavetest::applied;
                const auto delay = std::chrono::duration<double, std::milli>(applied - finished).count();
                Require(delay >= 0);
                if (!fast && callback) {
                    if (run == -1) Require(!exited->load());
                    *release = true;
                    Until([&] { return exited->load(); });
                }
                PaintProbe paints(d->hwnd);
                const auto input = Clock::now();
                d->Send(SCI_GOTOPOS, 1);
                d->Send(SCI_REPLACESEL, 0, reinterpret_cast<LPARAM>("z"));
                RedrawWindow(d->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
                const auto paint = std::chrono::duration<double, std::milli>(Clock::now() - input).count();
                Require(paints.count > 0);
                frame.settings.Set(IDM_SET_FILE_AUTOSAVE, 0);
                while (std::chrono::duration<double, std::milli>(Clock::now() - start).count() < 160) {
                    Pump();
                    MsgWaitForMultipleObjects(0, nullptr, FALSE, 5, QS_ALLINPUT);
                }
                const auto timers = fast ? FastFileView::NotificationTestHooks::timers : autosavetest::workTimerCount;
                const auto posts = fast ? FastFileView::NotificationTestHooks::notifications : notifications;
                if (run >= 0)
                    out << run << ',' << (fast ? "fast_view" : "autosave") << ',' << (callback ? "callback" : "timer")
                        << ',' << delay << ',' << timers << ',' << posts << ',' << (Cpu() - cpu) / 10000.0 << ','
                        << paint << '\n';
                if (wakeup) wakeup->Invalidate();
                DestroyWindow(dispatch);
                autosavetest::notifyCompletion = {};
                d->Send(SCI_SETSAVEPOINT);
                d->encodingDirty = false;
                Require(frame.Close(frame.tabs.GetActivePage(), false));
            }
    FastFileView::NotificationTestHooks::enabled = true;
    FastFileView::NotificationTestHooks::measuring = false;
    autosavetest::measureCompletion = false;
    autosavetest::completionExperiment = true;
    Require(out.good());
    RunAutoSaveCaptureTests(frame, false);
    ValidateRetiredCleanup(frame, folder);
    autosavetest::completionExperiment = false;
}
} // namespace
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int count = 0;
    std::unique_ptr<wchar_t*, decltype(&LocalFree)> args(CommandLineToArgvW(GetCommandLineW(), &count), LocalFree);
    if (count != 2 && count != 3) return 2;
    const bool cleanupOnly = count == 3;
    if (cleanupOnly && std::wstring_view(args.get()[2]) != L"--cleanup-only") return 2;
    const std::filesystem::path output(args.get()[1]);
    std::filesystem::create_directories(output.parent_path());
    ApplicationStartup startup;
    startup.isolated = true;
    startup.pluginsEnabled = false;
    startup.run = [&](MainFrame& frame) {
        int result = 0;
        try {
            Run(frame, output, cleanupOnly);
        } catch (const std::exception& e) {
            auto errorPath = output;
            errorPath += L".error";
            std::ofstream(errorPath) << e.what();
            result = 1;
        }
        frame.DestroyWindow();
        return result;
    };
    return RunApplication(instance, show, startup);
}
