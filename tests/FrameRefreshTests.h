#pragma once
#include "../src/win32/MainFrame.h"
#include "../src/win32/UpstreamUI.h"
#include "../src/win32/FrameCommands.h"
#include "../src/win32/StyleManager.h"
#include "../plugins/PluginApi.h"
#include <chrono>
#include <source_location>
#include <psapi.h>
inline std::vector<std::pair<UINT, UINT_PTR>> frameRefreshNotifications;
inline void __cdecl FrameRefreshNotification(SCNotification* notification) {
    if (notification->nmhdr.code == MPN_DOCUMENTSCHANGED || notification->nmhdr.code == NPPN_BUFFERACTIVATED)
        frameRefreshNotifications.emplace_back(notification->nmhdr.code, notification->nmhdr.idFrom);
}
inline void RunFrameRefreshTests(MainFrame& frame) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) { if (!ok) throw std::runtime_error("Frame refresh regression line " + std::to_string(where.line())); };
    PluginHost::Plugin observer; observer.notify = FrameRefreshNotification; frame.plugins.plugins.push_back(std::move(observer));
    struct RemoveObserver { MainFrame& frame; ~RemoveObserver() { frame.plugins.plugins.pop_back(); } } remove{frame};
    auto* first = frame.NewDocument(); auto* second = frame.NewDocument(); require(first && second); frame.Refresh();
    auto verifyOrder = [&] {
        require(frame.publishedDocuments.size() == static_cast<size_t>(frame.tabs.GetPageCount()));
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i) require(frame.publishedDocuments[i].first == static_cast<EditorDocument*>(frame.tabs.GetPageData(i))->searchIdentity);
    };
    verifyOrder(); frameRefreshNotifications.clear();
    first->Send(SCI_ADDTEXT, 4, reinterpret_cast<LPARAM>("test")); frame.Refresh();
    require(frame.tabs.GetPageTitle(0).starts_with(L"* "));
    require(std::any_of(frameRefreshNotifications.begin(), frameRefreshNotifications.end(), [](const auto& event) { return event.first == MPN_DOCUMENTSCHANGED && event.second == 0; }));
    frameRefreshNotifications.clear(); frame.Refresh(); require(frameRefreshNotifications.empty());
    require(frame.GetMDITabCtrl().MoveItem(0, 1)); frame.Refresh(); verifyOrder();
    require(frame.publishedDocuments[1].first == first->searchIdentity);
    first->untitled = L"renamed inactive"; first->Send(SCI_SETSAVEPOINT); frame.Refresh(); require(frame.tabs.GetPageTitle(1) == L"renamed inactive");
    frameRefreshNotifications.clear(); frame.tabs.SetActivePage(1); frame.Refresh();
    auto activated = std::find_if(frameRefreshNotifications.begin(), frameRefreshNotifications.end(), [](const auto& event) { return event.first == NPPN_BUFFERACTIVATED; });
    auto documents = std::find_if(frameRefreshNotifications.begin(), frameRefreshNotifications.end(), [](const auto& event) { return event.first == MPN_DOCUMENTSCHANGED; });
    require(activated != frameRefreshNotifications.end() && documents != frameRefreshNotifications.end() && activated < documents);
    first->Send(SCI_SELECTALL);
    struct Popup {
        bool edit = false, bar = false;
    };
    const SUBCLASSPROC inspectMenu = [](HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR,
                                        DWORD_PTR data) -> LRESULT {
        if (message == WM_INITMENUPOPUP) {
            const auto popup = reinterpret_cast<HMENU>(w);
            auto& found = *reinterpret_cast<Popup*>(data);
            found.edit = !(GetMenuState(popup, IDM_EDIT_COPY, MF_BYCOMMAND) & MF_GRAYED) &&
                         GetMenuState(popup, IDM_EDIT_PASTE, MF_BYCOMMAND) != UINT(-1);
            found.bar = GetMenuState(popup, IDM_VIEW_STATUSBAR, MF_BYCOMMAND) != UINT(-1);
            EndMenu();
        }
        return DefSubclassProc(window, message, w, l);
    };
    const auto checkPopup = [&](HWND target, bool keyboard = false) {
        Popup found;
        require(SetWindowSubclass(frame, inspectMenu, 0, reinterpret_cast<DWORD_PTR>(&found)));
        if (keyboard) {
            ::SendMessageW(target, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(target), -1);
        } else {
            const LPARAM point = MAKELPARAM(first->Send(SCI_POINTXFROMPOSITION, 0, 2), 8);
            ::SendMessageW(target, WM_RBUTTONDOWN, MK_RBUTTON, point);
            ::SendMessageW(target, WM_RBUTTONUP, 0, point);
        }
        require(RemoveWindowSubclass(frame, inspectMenu, 0));
        require(found.edit == (target == first->hwnd) && found.bar == (target == frame.m_hWndStatusBar));
    };
    checkPopup(first->hwnd);
    frame.tabs.SetActivePage(0);
    require(frame.Active() == second);
    checkPopup(first->hwnd, true);
    checkPopup(frame.m_hWndStatusBar);
    require(frame.Active() == first && !first->Send(SCI_GETSELECTIONEMPTY));
    first->Send(SCI_GOTOPOS, 4);
    HMENU menu = CreatePopupMenu(); require(menu != nullptr);
    HMENU nested = CreatePopupMenu(); require(nested != nullptr);
    const auto nativeRoot = frame.runtime.mainMenu ? frame.runtime.mainMenu : frame.GetMenu();
    require(AppendMenuW(nested, MF_STRING, IDM_EDIT_REDO, L"Dynamic redo"));
    require(AppendMenuW(menu, MF_STRING, IDM_EDIT_UNDO, L"Dynamic undo"));
    require(AppendMenuW(menu, MF_STRING, IDM_VIEW_WORDWRAP, L"Dynamic wrap"));
    require(AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(nested), L"Nested"));
    require(AppendMenuW(nativeRoot, MF_POPUP, reinterpret_cast<UINT_PTR>(menu), L"Dynamic test"));
    first->Send(SCI_EMPTYUNDOBUFFER);
    frame.Refresh();
    // Refresh updates toolbar state immediately without recursively traversing unopened menus.
    require(!::SendMessageW(frame.m_hWndToolBar, TB_ISBUTTONENABLED, IDT_EDIT_UNDO, 0));
    require(!(GetMenuState(menu, IDM_EDIT_UNDO, MF_BYCOMMAND) & MF_GRAYED));
    frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(menu), 0);
    require(GetMenuState(menu, IDM_EDIT_UNDO, MF_BYCOMMAND) & MF_GRAYED);
    require(!(GetMenuState(nested, IDM_EDIT_REDO, MF_BYCOMMAND) & MF_GRAYED));
    frame.SendMessage(WM_COMMAND, IDM_EDIT_UNDO);
    require(first->Text() == "test");
    first->Send(SCI_ADDTEXT, 1, reinterpret_cast<LPARAM>("a"));
    frame.Refresh();
    require(::SendMessageW(frame.m_hWndToolBar, TB_ISBUTTONENABLED, IDT_EDIT_UNDO, 0));
    require(frame.State(IDM_EDIT_UNDO).enabled);
    // Keyboard/command routing enforces enablement directly without needing menu traversal.
    frame.SendMessage(WM_COMMAND, IDM_EDIT_UNDO);
    require(first->Text() == "test");
    first->Send(SCI_ADDTEXT, 1, reinterpret_cast<LPARAM>("a"));
    const bool wasWrapped = frame.State(IDM_VIEW_WORDWRAP).checked;
    frame.SendMessage(WM_COMMAND, IDM_VIEW_WORDWRAP);
    frame.Refresh();
    require((::SendMessageW(frame.m_hWndToolBar, TB_ISBUTTONCHECKED, IDT_VIEW_WORDWRAP, 0) != 0) == !wasWrapped);
    frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(menu), 0);
    require(!(GetMenuState(menu, IDM_EDIT_UNDO, MF_BYCOMMAND) & MF_GRAYED));
    require(((GetMenuState(menu, IDM_VIEW_WORDWRAP, MF_BYCOMMAND) & MF_CHECKED) != 0) == !wasWrapped);
    frame.SendMessage(WM_COMMAND, IDM_VIEW_WORDWRAP);
    // Nested submenus update when their own WM_INITMENUPOPUP fires, and WM_INITMENU updates direct bar commands only.
    frame.SendMessage(WM_COMMAND, IDM_EDIT_UNDO);
    frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(nested), 0);
    require(!(GetMenuState(nested, IDM_EDIT_REDO, MF_BYCOMMAND) & MF_GRAYED));
    frame.SendMessage(WM_COMMAND, IDM_EDIT_REDO);
    frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(nested), 0);
    require(GetMenuState(nested, IDM_EDIT_REDO, MF_BYCOMMAND) & MF_GRAYED);
    HMENU topBar = CreateMenu(); require(topBar != nullptr);
    HMENU topChild = CreatePopupMenu(); require(topChild != nullptr);
    require(AppendMenuW(topChild, MF_STRING, IDM_EDIT_UNDO, L"Child undo"));
    require(AppendMenuW(topBar, MF_STRING, IDM_EDIT_UNDO, L"Top undo"));
    require(AppendMenuW(topBar, MF_POPUP, reinterpret_cast<UINT_PTR>(topChild), L"Top popup"));
    EnableMenuItem(topBar, IDM_EDIT_UNDO, MF_GRAYED);
    EnableMenuItem(topChild, IDM_EDIT_UNDO, MF_GRAYED);
    frame.SendMessage(WM_INITMENU, reinterpret_cast<WPARAM>(topBar), 0);
    require(!(GetMenuState(topBar, 0, MF_BYPOSITION) & MF_GRAYED));
    require(GetMenuState(topChild, IDM_EDIT_UNDO, MF_BYCOMMAND) & MF_GRAYED);
    DestroyMenu(topBar);
    require(RemoveMenu(nativeRoot, GetMenuItemCount(nativeRoot) - 1, MF_BYPOSITION)); DestroyMenu(menu);
    frame.settings.Set(IDM_VIEW_SHOWEXCERPT, 1); first->Load({"first line\nsecond"}); frame.Refresh();
    const auto excerptRevision = first->excerptRevision; const auto caption = frame.publishedCaption;
    first->Send(SCI_SETSEL, 1, 1); frame.SendMessage(WM_DOCUMENT_CHANGED, 1); require(first->excerptRevision == excerptRevision && frame.publishedCaption == caption);
    first->Send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("new ")); frame.SendMessage(WM_DOCUMENT_CHANGED, 1); require(first->excerptRevision != excerptRevision && frame.publishedCaption != caption);
    const auto directory = std::filesystem::temp_directory_path() / (L"multipad-refresh-" + std::to_wstring(GetCurrentProcessId())); std::filesystem::create_directories(directory);
    first->path = directory / L"attributes.txt"; files::WriteAtomic(first->path, {"content"}); SnapshotDocument(*first); frame.Refresh();
    require(frame.State(IDM_FILE_READONLY_FILE).enabled && !frame.State(IDM_FILE_READONLY_FILE).checked);
    require(SetFileAttributesW(first->path.c_str(), FILE_ATTRIBUTE_READONLY)); SnapshotDocument(*first); frame.Refresh(); require(frame.State(IDM_FILE_READONLY_FILE).checked);
    frame.SendMessage(WM_COMMAND, IDM_FILE_READONLY_FILE); require(!(GetFileAttributesW(first->path.c_str()) & FILE_ATTRIBUTE_READONLY));
    require(SetFileAttributesW(first->path.c_str(), FILE_ATTRIBUTE_READONLY)); // Command refreshes an older cached normal state.
    require(!frame.State(IDM_FILE_READONLY_FILE).checked); // State reads the cached normal attributes until an observable refresh.
    frame.SendMessage(WM_COMMAND, IDM_FILE_READONLY_FILE); require(!(GetFileAttributesW(first->path.c_str()) & FILE_ATTRIBUTE_READONLY));
    std::string mappedText = "one\n"; for (int i = 0; i < 20000; ++i) mappedText += "later line\n";
    files::WriteAtomic(first->path, {mappedText}); first->OpenFastFile(first->path, {}, files::Encoding::Utf8);
    auto* child = frame.tabs.Child(frame.tabs.GetActivePage()); child->m_hWndClient = first->ViewWindow();
    SetParent(first->ViewWindow(), child->m_hWnd); ShowWindow(first->ViewWindow(), SW_SHOW); child->UpdateLayout(); frame.Refresh();
    const auto mappedCaption = frame.publishedCaption;
    first->fastView->Seek(first->fastView->Size(), true); frame.SendMessage(WM_DOCUMENT_CHANGED, 1);
    require(frame.publishedCaption != mappedCaption);
    frame.settings.Set(IDM_VIEW_SHOWEXCERPT, 0); first->Send(SCI_SETSAVEPOINT); second->Send(SCI_SETSAVEPOINT);
    while (frame.tabs.GetPageCount()) require(frame.Close(frame.tabs.GetPageCount() - 1, false)); std::filesystem::remove_all(directory);
}
inline void BaselineFrameRefresh(MainFrame& frame) {
    auto Active = [&] { return frame.Active(); };
    auto& plugins = frame.plugins; auto& searchDialog = frame.searchDialog; auto& tabs = frame.tabs;
    auto& publishedActive = frame.publishedActive; auto& publishedDocuments = frame.publishedDocuments;
    auto& runtime = frame.runtime; auto& settings = frame.settings; auto m_hWnd = frame.m_hWnd;
    auto GetMenu = [&] { return frame.GetMenu(); };
    auto UpdateStatus = [&] { frame.UpdateStatus(); }; auto UpdateCommandUI = [&] { frame.UpdateCommandUI(); };
    auto* active = Active();
    plugins.Activated();
    searchDialog.SyncDocument();
    std::vector<std::pair<UINT_PTR, std::wstring>> currentDocuments;
    for (int i = 0; i < tabs.GetPageCount(); ++i) {
        auto* d = static_cast<EditorDocument*>(tabs.GetPageData(i));
        auto title = d->Title();
        currentDocuments.emplace_back(d->searchIdentity, title);
        if (title != tabs.GetPageTitle(i)) tabs.SetPageTitle(i, title.c_str());
    }
    const auto currentActive = active ? active->searchIdentity : 0;
    const bool activeChanged = currentActive != publishedActive;
    publishedActive = currentActive;
    if (currentDocuments != publishedDocuments) {
        publishedDocuments = std::move(currentDocuments);
        if (plugins.ready) plugins.Notify(MPN_DOCUMENTSCHANGED);
    } else if (activeChanged && plugins.ready) {
        plugins.Notify(MPN_DOCUMENTSCHANGED, currentActive);
    }
    std::wstring title = L"MultiPad4";
    if (!runtime.titleOverride.empty()) title = runtime.titleOverride + L" — MultiPad4";
    else if (active) {
        std::wstring name = active->Title();
        int format = settings.Get(IDM_VIEW_SHOWFILENAMEONLY);
        if (!active->path.empty() && format == 1) name += L" (" + active->path.parent_path().wstring() + L")";
        else if (!active->path.empty() && format == 2) name = (active->Modified() ? L"* " : L"") + active->path.wstring();
        if (settings.Get(IDM_VIEW_SHOWEXCERPT)) {
            auto length = min<LRESULT>(124, active->Send(SCI_GETLINEENDPOSITION, 0));
            std::string text(static_cast<size_t>(length) + 1, '\0');
            active->Send(SCI_GETTEXT, length, reinterpret_cast<LPARAM>(text.data())); text.resize(length);
            auto boundary = min<size_t>(120, text.size());
            while (boundary && boundary < text.size() && (static_cast<unsigned char>(text[boundary]) & 0xC0) == 0x80) --boundary;
            try { name += L" — " + files::FromUtf8(text.substr(0, boundary)); } catch (...) {}
        }
        title = name + L" — MultiPad4";
    }
    SetWindowTextW(m_hWnd, title.c_str());
    UpdateStatus(); UpdateMenuCommands(frame, runtime.mainMenu ? runtime.mainMenu : GetMenu(), true); UpdateCommandUI();
}

inline size_t frameRefreshCaptionWrites = 0;
inline LRESULT CALLBACK FrameRefreshCaptionCounter(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_SETTEXT) ++frameRefreshCaptionWrites;
    return DefSubclassProc(window, message, w, l);
}
inline void RunFrameRefreshBenchmark(MainFrame& frame, bool baseline) {
    using Clock = std::chrono::steady_clock;
    for (int i = 0; i < 500; ++i) if (!frame.NewDocument()) throw std::runtime_error("Cannot create benchmark tabs.");
    auto* document = frame.Active(); std::string corpus = "first line\n";
    for (int line = 0; line < 200; ++line) corpus += std::string(100, 'x') + "\n";
    document->Load({corpus});
    frame.ShowWindow(SW_SHOWNORMAL); frame.Refresh(); frame.UpdateWindow();
    if (!SetWindowSubclass(frame.m_hWnd, FrameRefreshCaptionCounter, 0x45, 0)) throw std::runtime_error("Cannot instrument benchmark caption.");
    struct RemoveCounter { HWND window; ~RemoveCounter() { RemoveWindowSubclass(window, FrameRefreshCaptionCounter, 0x45); } } remove{frame.m_hWnd};
    std::map<std::pair<bool, bool>, std::string> pairedStates;
    for (bool measuredBaseline : {baseline, !baseline}) for (bool excerpt : {false, true}) for (bool typing : {false, true}) {
        document->Load({corpus}); document->Send(SCI_SETFIRSTVISIBLELINE, 0);
        // The copied baseline bypasses publication caches; reset those outside measurement.
        document->publishedTitle.clear(); frame.publishedCaption.clear();
        frame.settings.Set(IDM_VIEW_SHOWEXCERPT, excerpt); frame.Refresh(); frame.UpdateWindow();
        std::vector<double> callbacks, paints;
        frameRefreshCaptionWrites = 0;
        FILETIME created{}, exited{}, kernelStart{}, userStart{}, kernelEnd{}, userEnd{};
        GetThreadTimes(GetCurrentThread(), &created, &exited, &kernelStart, &userStart);
        for (int i = 0; i < 100; ++i) {
            const auto inputBegin = Clock::now();
            if (typing) SendMessageW(document->hwnd, WM_CHAR, 'a', 1);
            else SendMessageW(document->hwnd, WM_VSCROLL, SB_LINEDOWN, 0);
            const auto begin = Clock::now();
            if (measuredBaseline) {
                MSG message{}; bool lightweight = true;
                while (PeekMessageW(&message, frame.m_hWnd, WM_DOCUMENT_CHANGED, WM_DOCUMENT_CHANGED, PM_REMOVE)) lightweight &= message.wParam != 0;
                if (!lightweight || excerpt) BaselineFrameRefresh(frame); else { frame.UpdateStatus(); frame.UpdateCommandUI(); }
                if (!frame.runtime.workTimerArmed && std::any_of(frame.documents.begin(), frame.documents.end(), [](const auto& d) { return d->style.occurrencePending; })) {
                    frame.SetTimer(3, 30); frame.runtime.workTimerArmed = true;
                }
            } else frame.SendMessage(WM_DOCUMENT_CHANGED, 1);
            callbacks.push_back(std::chrono::duration<double,std::milli>(Clock::now()-begin).count());
            RedrawWindow(frame.m_hWnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOCHILDREN);
            RedrawWindow(document->ViewWindow(), nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            UpdateWindow(frame.GetMDITabCtrl()); UpdateWindow(frame.m_hWndStatusBar);
            paints.push_back(std::chrono::duration<double,std::milli>(Clock::now()-inputBegin).count());
        }
        GetThreadTimes(GetCurrentThread(), &created, &exited, &kernelEnd, &userEnd);
        auto ticks = [](FILETIME time) { return (static_cast<unsigned long long>(time.dwHighDateTime) << 32) | time.dwLowDateTime; };
        auto cpu = (ticks(kernelEnd) + ticks(userEnd) - ticks(kernelStart) - ticks(userStart)) / 10000.0;
        std::sort(callbacks.begin(), callbacks.end()); std::sort(paints.begin(), paints.end());
        PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory); GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        std::string observed;
        auto number = [&](unsigned long long value) { observed += std::to_string(value) + ";"; };
        auto text = [&](const std::wstring& value) { const auto utf8 = files::ToUtf8(value); number(utf8.size()); observed += utf8; };
        number(document->Send(SCI_GETCURRENTPOS)); number(document->Send(SCI_GETANCHOR));
        number(document->Send(SCI_GETFIRSTVISIBLELINE)); number(document->Send(SCI_GETMODIFY));
        for (const auto& item : frame.documents) { const auto bytes = item->Text(); number(bytes.size()); observed += bytes; }
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i) text(frame.tabs.GetPageTitle(i));
        for (const auto& item : frame.publishedDocuments) { number(item.first); text(item.second); }
        wchar_t caption[512]{}; GetWindowTextW(frame.m_hWnd, caption, 512); text(caption);
        for (const auto& item : frame.statusText) text(item);
        for (const auto& [id, state] : frame.toolbarState) { number(id); number(state.first); number(state.second); }
        const auto mainMenu = frame.runtime.mainMenu ? frame.runtime.mainMenu : frame.GetMenu();
        if (!measuredBaseline) {
            frame.SendMessage(WM_INITMENU, reinterpret_cast<WPARAM>(mainMenu), 0);
            auto popupInit = [&](auto&& self, HMENU menu) -> void {
                for (int i = 0; i < GetMenuItemCount(menu); ++i)
                    if (const auto child = GetSubMenu(menu, i)) {
                        frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(child), i);
                        self(self, child);
                    }
            };
            popupInit(popupInit, mainMenu);
        }
        auto menuState = [&](auto&& self, HMENU menu) -> void {
            for (int i = 0; i < GetMenuItemCount(menu); ++i) {
                number(GetMenuItemID(menu, i)); number(GetMenuState(menu, i, MF_BYPOSITION));
                if (const auto child = GetSubMenu(menu, i)) self(self, child);
            }
        };
        menuState(menuState, mainMenu);
        const auto [previous, inserted] = pairedStates.emplace(std::pair{excerpt, typing}, observed);
        if (!inserted && previous->second != observed) throw std::runtime_error("Frame benchmark paired state mismatch.");
        if (typing && document->Text() != std::string(100, 'a') + corpus) throw std::runtime_error("WM_CHAR benchmark did not insert expected text.");
        if (!typing && document->Send(SCI_GETFIRSTVISIBLELINE) != 100) throw std::runtime_error("WM_VSCROLL benchmark did not scroll expected lines.");
        unsigned long long stateHash = 1469598103934665603ULL;
        for (unsigned char c : observed) stateHash = (stateHash ^ c) * 1099511628211ULL;
        printf("%s,excerpt=%d,%s,tabs=500,callback_median_ms=%.3f,callback_p95_ms=%.3f,callback_p99_ms=%.3f,callback_max_ms=%.3f,paint_median_ms=%.3f,paint_p95_ms=%.3f,paint_p99_ms=%.3f,ui_cpu_ms=%.3f,peak_private=%zu,caption_writes=%zu,state_hash=%llu\n",measuredBaseline ? "baseline" : "optimized",excerpt,typing ? "typing" : "scrolling",callbacks[49],callbacks[94],callbacks[98],callbacks[99],paints[49],paints[94],paints[98],cpu,memory.PeakPagefileUsage,frameRefreshCaptionWrites,stateHash); fflush(stdout);
    }
    document->Send(SCI_SETSAVEPOINT);
    while (frame.tabs.GetPageCount()) frame.Close(frame.tabs.GetPageCount()-1, false);
}

inline void RunP005Benchmarks(MainFrame& frame) {
    using Clock = std::chrono::steady_clock;
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("P0-05 benchmark assertion line " + std::to_string(where.line()));
    };
    auto percentile = [](std::vector<double>& values, double fraction) {
        std::sort(values.begin(), values.end());
        const size_t index = (std::min)(values.size() - 1, static_cast<size_t>(fraction * (values.size() - 1)));
        return values[index];
    };
    auto peakPrivate = [] {
        PROCESS_MEMORY_COUNTERS_EX memory{}; memory.cb = sizeof(memory);
        GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&memory), sizeof(memory));
        return static_cast<size_t>(memory.PeakPagefileUsage);
    };
    // 1. Frame Refresh vs on-demand popup menu update (64 tabs; stays within PrivateClipboard desktop heap).
    for (int i = 0; i < 64; ++i) require(frame.NewDocument() != nullptr);
    auto* document = frame.Active();
    document->Load({"int alpha() {\n    return 1;\n}\n"});
    frame.ShowWindow(SW_SHOWNORMAL); frame.Refresh(); frame.UpdateWindow();
    const auto mainMenu = frame.runtime.mainMenu ? frame.runtime.mainMenu : frame.GetMenu();
    for (int pair = 0; pair < 3; ++pair) {
        for (bool baseline : {pair % 2 == 0, pair % 2 != 0}) {
            std::vector<double> samples;
            for (int i = 0; i < 50; ++i) {
                document->Send(SCI_SETREADONLY, i % 2);
                const auto begin = Clock::now();
                if (baseline) BaselineFrameRefresh(frame);
                else {
                    frame.Refresh();
                    if (i % 10 == 0) frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(GetSubMenu(mainMenu, 1)), 0);
                }
                samples.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
            }
            printf("refresh,variant=%s,pair=%d,tabs=64,median_ms=%.3f,p95_ms=%.3f,peak_private=%zu\n",
                   baseline ? "baseline" : "candidate", pair, percentile(samples, 0.5), percentile(samples, 0.95), peakPrivate());
        }
    }
    document->Send(SCI_SETREADONLY, FALSE);
    while (frame.tabs.GetPageCount() > 1) require(frame.Close(frame.tabs.GetPageCount() - 1, false));
    document = frame.Active();

    // 2. highlightBlock & cursor-move style configuration.
    std::string cpp;
    for (int b = 0; b < 250; ++b) {
        cpp += "int fn_" + std::to_string(b) + "() {\n";
        for (int line = 0; line < 18; ++line) cpp += "    int value_" + std::to_string(line) + " = " + std::to_string(line) + ";\n";
        cpp += "}\n";
    }
    document->path = L"bench.cpp";
    document->Load({cpp});
    ConfigureDocumentStyle(*document);
    document->Send(SCI_COLOURISE, 0, -1);
    document->style.highlightBlock = true;
    document->style.matchBraces = false;
    document->style.markOccurrences = 0;
    struct HighlightTrace {
        SciFnDirect original = nullptr; HWND window = nullptr; LRESULT current = 0;
        size_t styleSets = 0, clears = 0, fills = 0;
        intptr_t clearBytes = 0, fillBytes = 0;
    };
    static thread_local HighlightTrace* hlTrace = nullptr;
    HighlightTrace trace{document->directFunction, document->hwnd};
    auto hook = [](sptr_t ptr, unsigned msg, uptr_t w, sptr_t l) -> sptr_t {
        auto& t = *hlTrace;
        if (msg == SCI_SETINDICATORCURRENT) t.current = static_cast<LRESULT>(w);
        if (t.current == 11 || w == 11) {
            if (msg == SCI_INDICSETSTYLE || msg == SCI_INDICSETFORE || msg == SCI_INDICSETALPHA) ++t.styleSets;
            if (msg == SCI_INDICATORCLEARRANGE) { ++t.clears; t.clearBytes += static_cast<intptr_t>(l); }
            if (msg == SCI_INDICATORFILLRANGE) { ++t.fills; t.fillBytes += static_cast<intptr_t>(l); }
        }
        return t.original ? t.original(ptr, msg, w, l) : SendMessageW(t.window, msg, w, l);
    };
    document->directFunction = hook;
    hlTrace = &trace;
    struct RestoreHighlight { EditorDocument& doc; SciFnDirect orig; ~RestoreHighlight() { doc.directFunction = orig; hlTrace = nullptr; } } restoreHl{*document, trace.original};
    auto runBaselineHighlight = [&](EditorDocument& d) {
        auto originalIndicator = d.Send(SCI_GETINDICATORCURRENT);
        auto pos = d.Send(SCI_GETCURRENTPOS);
        d.Send(SCI_SETINDICATORCURRENT, 11);
        d.Send(SCI_INDICATORCLEARRANGE, 0, d.Send(SCI_GETLENGTH));
        d.Send(SCI_INDICSETSTYLE, 11, INDIC_STRAIGHTBOX);
        d.Send(SCI_INDICSETFORE, 11, RGB(80, 120, 200));
        d.Send(SCI_INDICSETALPHA, 11, 12);
        auto line = d.Send(SCI_LINEFROMPOSITION, pos);
        if (!(d.Send(SCI_GETFOLDLEVEL, line) & SC_FOLDLEVELHEADERFLAG)) line = d.Send(SCI_GETFOLDPARENT, line);
        if (line >= 0) {
            auto endLine = d.Send(SCI_GETLASTCHILD, line, -1), start = d.Send(SCI_POSITIONFROMLINE, line),
                 end = d.Send(SCI_GETLINEENDPOSITION, endLine);
            d.Send(SCI_INDICATORFILLRANGE, start, end - start);
        }
        auto start = d.Send(SCI_GETSELECTIONSTART), end = d.Send(SCI_GETSELECTIONEND);
        if (start == end) {
            start = d.Send(SCI_WORDSTARTPOSITION, pos, TRUE);
            end = d.Send(SCI_WORDENDPOSITION, pos, TRUE);
        }
        d.Send(SCI_SETINDICATORCURRENT, originalIndicator);
    };
    SCNotification update{}; update.nmhdr.code = SCN_UPDATEUI;
    for (bool sameBlock : {true, false}) {
        std::vector<LRESULT> positions;
        for (int i = 0; i < 200; ++i) {
            const LRESULT line = sameBlock ? (1 + (i % 16)) : (1 + (i % 250) * 20);
            positions.push_back(document->Send(SCI_POSITIONFROMLINE, line));
        }
        std::vector<std::pair<LRESULT, LRESULT>> baselineSpan, candidateSpan;
        for (int pair = 0; pair < 2; ++pair) {
            for (bool baseline : {pair % 2 == 0, pair % 2 != 0}) {
                ClearBlockHighlight(*document);
                document->Send(SCI_SETINDICATORCURRENT, 11);
                document->Send(SCI_INDICATORCLEARRANGE, 0, document->Send(SCI_GETLENGTH));
                trace.styleSets = trace.clears = trace.fills = 0; trace.clearBytes = trace.fillBytes = 0;
                std::vector<double> samples;
                auto& spans = baseline ? baselineSpan : candidateSpan;
                spans.clear();
                for (LRESULT pos : positions) {
                    document->Send(SCI_GOTOPOS, pos);
                    const auto begin = Clock::now();
                    if (baseline) runBaselineHighlight(*document);
                    else HandleStyleNotification(*document, update);
                    samples.push_back(std::chrono::duration<double, std::micro>(Clock::now() - begin).count());
                    spans.emplace_back(document->Send(SCI_INDICATORSTART, 11, pos), document->Send(SCI_INDICATOREND, 11, pos));
                }
                printf("highlight_block,mode=%s,variant=%s,pair=%d,median_us=%.3f,p95_us=%.3f,style_sets=%zu,clears=%zu,clear_bytes=%lld,fills=%zu,fill_bytes=%lld\n",
                       sameBlock ? "same_block" : "cross_block", baseline ? "baseline" : "candidate", pair,
                       percentile(samples, 0.5), percentile(samples, 0.95), trace.styleSets, trace.clears,
                       static_cast<long long>(trace.clearBytes), trace.fills, static_cast<long long>(trace.fillBytes));
            }
            require(baselineSpan == candidateSpan);
        }
    }
    document->directFunction = trace.original;
    hlTrace = nullptr;

    // 3. CopyAll: d.Text() + SCI_COPYTEXT vs SCI_COPYRANGE.
    struct CopyBenchTrace {
        SciFnDirect original = nullptr; HWND window = nullptr;
        size_t getText = 0, copyText = 0, copyRange = 0;
    };
    static thread_local CopyBenchTrace* cpTrace = nullptr;
    CopyBenchTrace copyTrace{document->directFunction, document->hwnd};
    auto copyHook = [](sptr_t ptr, unsigned msg, uptr_t w, sptr_t l) -> sptr_t {
        auto& t = *cpTrace;
        if (msg == SCI_GETTEXT) ++t.getText;
        if (msg == SCI_COPYTEXT) ++t.copyText;
        if (msg == SCI_COPYRANGE) ++t.copyRange;
        return t.original ? t.original(ptr, msg, w, l) : SendMessageW(t.window, msg, w, l);
    };
    document->directFunction = copyHook;
    cpTrace = &copyTrace;
    struct RestoreCopyBench { EditorDocument& doc; SciFnDirect orig; ~RestoreCopyBench() { doc.directFunction = orig; cpTrace = nullptr; } } restoreCp{*document, copyTrace.original};
    auto readClipboardBytes = [&]() -> std::string {
        require(OpenEditClipboard(document->hwnd));
        struct Close { ~Close() { CloseClipboard(); } } close;
        auto mem = GetClipboardData(CF_UNICODETEXT); require(mem != nullptr);
        auto* wide = static_cast<const wchar_t*>(GlobalLock(mem)); require(wide != nullptr);
        std::wstring text(wide);
        GlobalUnlock(mem);
        return files::ToUtf8(text);
    };
    for (int targetMiB : {2, 8}) {
        std::string payload;
        const std::string line = "line_prefix_中文_😀_suffix\r\n";
        payload.reserve(static_cast<size_t>(targetMiB) * 1024 * 1024 + 64);
        while (payload.size() < static_cast<size_t>(targetMiB) * 1024 * 1024) payload += line;
        document->Load({payload});
        document->Send(SCI_SETSEL, 3, 12);
        std::string baselineClip, candidateClip;
        for (int pair = 0; pair < 3; ++pair) {
            for (bool baseline : {pair % 2 == 0, pair % 2 != 0}) {
                copyTrace.getText = copyTrace.copyText = copyTrace.copyRange = 0;
                std::vector<double> samples;
                for (int round = 0; round < 5; ++round) {
                    const auto begin = Clock::now();
                    if (baseline) {
                        const auto text = document->Text();
                        document->Send(SCI_COPYTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
                    } else {
                        ExecuteEditorCommand(*document, IDM_EDIT_COPYALL);
                    }
                    samples.push_back(std::chrono::duration<double, std::milli>(Clock::now() - begin).count());
                }
                (baseline ? baselineClip : candidateClip) = readClipboardBytes();
                require(document->Send(SCI_GETSELECTIONSTART) == 3 && document->Send(SCI_GETSELECTIONEND) == 12);
                printf("copy_all,size_mib=%d,variant=%s,pair=%d,median_ms=%.3f,p95_ms=%.3f,get_text=%zu,copy_text=%zu,copy_range=%zu,peak_private=%zu\n",
                       targetMiB, baseline ? "baseline" : "candidate", pair, percentile(samples, 0.5),
                       percentile(samples, 0.95), copyTrace.getText, copyTrace.copyText, copyTrace.copyRange, peakPrivate());
            }
            require(baselineClip == payload && candidateClip == payload);
        }
    }
    fflush(stdout);
    document->Send(SCI_SETSAVEPOINT); document->encodingDirty = false;
    while (frame.tabs.GetPageCount()) frame.Close(frame.tabs.GetPageCount() - 1, false);
}
