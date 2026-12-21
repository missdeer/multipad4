#pragma once
#include "QAArtifacts.h"
#include "../plugins/GitBlame/Blame.h"

inline void RunGitBlamePluginTests(MainFrame& frame, EditorDocument& original) {
    if (frame.plugins.onlyModule != L"__bundled__") return;
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Git blame integration failed at " + std::to_string(where.line()));
    };
    const auto plugin =
        std::ranges::find_if(frame.plugins.plugins, [](const auto& p) { return p.module == L"GitBlame.dll"; });
    require(plugin != frame.plugins.plugins.end() && plugin->count == 3);
    const auto previousArtifacts = qaArtifactDirectory;
    if (qaArtifactDirectory.empty()) qaArtifactDirectory = std::filesystem::current_path() / L"tmp/git-blame-artifacts";
    struct RestoreArtifacts {
        std::filesystem::path path;
        ~RestoreArtifacts() { qaArtifactDirectory = path; }
    } restore{previousArtifacts};
    const auto repository =
        std::filesystem::temp_directory_path() / (L"multipad-blame-ui-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(repository);
    struct RemoveRepository {
        std::filesystem::path path;
        ~RemoveRepository() {
            std::error_code error;
            std::filesystem::remove_all(path, error);
        }
    } removeRepository{repository};
    const auto source = repository / L"fixture.h";
    files::WriteAtomic(source, {"#pragma once\n// Git blame fixture\n"});
    std::string commitMessage = "Exercise wrapped commit details\n\n";
    for (int i = 0; i < 600; ++i)
        commitMessage += "wrapped words ";
    files::WriteAtomic(repository / L"message.txt", {commitMessage});
    std::atomic<unsigned> gitGeneration{0};
    auto git = [&](std::vector<std::wstring> arguments) { return blame::Git(repository, arguments, gitGeneration, 0); };
    git({L"init", L"-q"});
    git({L"add", L"--", L"fixture.h"});
    git({L"-c", L"user.name=BlameTest", L"-c", L"user.email=blame@example.test", L"-c", L"commit.gpgsign=false",
         L"commit", L"-q", L"-F", L"message.txt"});
    require(frame.Open(source));
    auto* document = frame.Active();
    const auto text = document->Text();
    auto wait = [&](auto predicate, std::source_location where = std::source_location::current()) {
        const auto deadline = GetTickCount64() + 20000;
        while (!predicate() && GetTickCount64() < deadline) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        }
        require(predicate(), where);
    };
    const auto hasBlame = [&]
    {
        return document->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0;
    };
    document->Send(SCI_GOTOPOS, 0);
    wait(hasBlame);
    // Keep the clean editor unchanged while the file is replaced externally.
    document->runtime.directoryWatch.reset();
    files::WriteAtomic(source, {"// replaced outside the editor\n"});
    require(frame.plugins.Execute(plugin->items[2]._cmdID));
    wait(hasBlame);
    std::string refreshed(document->Send(SCI_EOLANNOTATIONGETTEXT, 0), '\0');
    document->Send(SCI_EOLANNOTATIONGETTEXT, 0, reinterpret_cast<LPARAM>(refreshed.data()));
    require(refreshed.find("BlameTest: ") != std::string::npos);
    require(document->Text() == text && !document->Modified());
    frame.plugins.Notify(NPPN_FILEOPENED, frame.plugins.Buffer(&original));
    require(hasBlame());
    require(frame.Save(*document));
    wait(hasBlame);
    const auto style = document->Send(SCI_EOLANNOTATIONGETSTYLEOFFSET);
    require(style >= 256 && document->Send(SCI_STYLEGETFORE, style) == RGB(120, 125, 180));
    require(document->Send(SCI_STYLEGETSIZEFRACTIONAL, style) ==
            document->Send(SCI_STYLEGETSIZEFRACTIONAL, STYLE_DEFAULT));
    require(document->Text() == text && !document->Modified());
    const bool visible = IsWindowVisible(frame) != FALSE;
    frame.ShowWindow(SW_SHOWNORMAL);
    frame.UpdateLayout();
    const auto child = frame.tabs.GetPageHWND(frame.tabs.GetActivePage());
    SendMessageW(frame.m_hWndMDIClient, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(child), 0);
    frame.MDIMaximize(child);
    SetForegroundWindow(frame);
    SetFocus(document->hwnd);
    MSG queued{};
    while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&queued);
        DispatchMessageW(&queued);
    }
    document->Send(SCI_SETCARETLINEFRAME, 1);
    document->Send(SCI_SETCARETLINEVISIBLEALWAYS, TRUE);
    document->Send(SCI_SETCARETLINELAYER, SC_LAYER_BASE);
    document->Send(SCI_SETELEMENTCOLOUR, SC_ELEMENT_CARET_LINE_BACK, 0xFFA0A0A0);
    const auto end = document->Send(SCI_GETLINEENDPOSITION, 0);
    const int noteX =
        static_cast<int>(document->Send(SCI_POINTXFROMPOSITION, 0, end) +
                         document->Send(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>("            ")));
    RECT client{};
    GetClientRect(document->hwnd, &client);
    const int lineHeight = static_cast<int>(document->Send(SCI_TEXTHEIGHT, 0));
    HDC windowDc = GetDC(document->hwnd), memoryDc = CreateCompatibleDC(windowDc);
    HBITMAP bitmap = CreateCompatibleBitmap(windowDc, client.right, lineHeight);
    const auto previousBitmap = SelectObject(memoryDc, bitmap);
    bool frameIntact = true;
    const auto buffered = document->Send(SCI_GETBUFFEREDDRAW);
    for (bool useBuffer : {false, true}) {
        document->Send(SCI_SETBUFFEREDDRAW, useBuffer);
        for (int layer : {SC_LAYER_BASE, SC_LAYER_UNDER_TEXT, SC_LAYER_OVER_TEXT}) {
            document->Send(SCI_SETCARETLINELAYER, layer);
            for (int width : {1, 2}) {
                document->Send(SCI_SETCARETLINEFRAME, width);
                for (int phase : {SC_PHASES_ONE, SC_PHASES_TWO, SC_PHASES_MULTIPLE}) {
                    document->Send(SCI_SETPHASESDRAW, phase);
                    PrintWindow(document->hwnd, memoryDc, PW_CLIENTONLY);
                    for (int x = noteX; x < client.right - width; x += 11) {
                        for (int y = 0; y < width; ++y) {
                            frameIntact &= GetPixel(memoryDc, x, y) == RGB(160, 160, 160) &&
                                           GetPixel(memoryDc, x, lineHeight - 1 - y) == RGB(160, 160, 160);
                        }
                    }
                }
            }
        }
    }
    document->Send(SCI_SETBUFFEREDDRAW, buffered);
    document->Send(SCI_SETCARETLINELAYER, SC_LAYER_UNDER_TEXT);
    document->Send(SCI_SETCARETLINEFRAME, 1);
    SelectObject(memoryDc, previousBitmap);
    DeleteObject(bitmap);
    DeleteDC(memoryDc);
    ReleaseDC(document->hwnd, windowDc);
    require(frameIntact);
    require(frame.plugins.Execute(plugin->items[1]._cmdID));
    HWND popup = nullptr;
    wait([&] {
        popup = FindWindowW(L"MultiPad4.GitBlame.Popup", L"Git Blame");
        return popup && IsWindowVisible(popup);
    });
    RECT card{};
    GetWindowRect(popup, &card);
    require(card.bottom - card.top <= MulDiv(504, GetDpiForWindow(document->hwnd), 96));
    const auto message = FindWindowExW(popup, nullptr, L"Scintilla", nullptr);
    require(message && SendMessageW(message, SCI_GETREADONLY, 0, 0));
    require(card.bottom - card.top == MulDiv(504, GetDpiForWindow(document->hwnd), 96));
    require(SendMessageW(message, SCI_GETVSCROLLBAR, 0, 0));
    require(SendMessageW(message, SCI_WRAPCOUNT, 6, 0) > 1);
    const auto length = SendMessageW(message, SCI_GETLENGTH, 0, 0);
    std::string details(static_cast<size_t>(length) + 1, '\0');
    SendMessageW(message, SCI_GETTEXT, details.size(), reinterpret_cast<LPARAM>(details.data()));
    require(details.starts_with("commit ") && details.find("Author: ") != std::string::npos &&
            details.find("Date: ") != std::string::npos);
    require(details.find("\t") != std::string::npos);
    require(SendMessageW(message, SCI_GETSTYLEINDEXAT, 16, 0) == 1);
    require(SendMessageW(message, SCI_STYLEGETHOTSPOT, 1, 0));
    require(SendMessageW(message, SCI_STYLEGETBACK, STYLE_DEFAULT, 0) ==
            document->Send(SCI_STYLEGETBACK, STYLE_DEFAULT));
    char inlineLabel[2048]{};
    document->Send(SCI_EOLANNOTATIONGETTEXT, 0, reinterpret_cast<LPARAM>(inlineLabel));
    require(std::string_view(inlineLabel).find(": ") != std::string::npos);
    CaptureQAWindow(document->hwnd, L"GitBlame-inline");
    CaptureQAWindow(popup, L"GitBlame-details");
    SCNotification link{};
    link.nmhdr.hwndFrom = message;
    link.nmhdr.code = SCN_HOTSPOTCLICK;
    link.position = 16;
    SendMessageW(popup, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&link));
    wait([&] { return frame.Active() != document && frame.Active()->Send(SCI_GETREADONLY); });
    require(frame.Active()->Text().starts_with("commit ") &&
            frame.Active()->Text().find("diff --git") != std::string::npos);
    require(!frame.Active()->Modified() && document->Text() == text);
    require(frame.Close(frame.tabs.GetActivePage()));
    require(frame.Active() == document);
    SendMessageW(popup, WM_CLOSE, 0, 0);
    document->Send(SCI_GOTOLINE, 1);
    wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 1) > 0; });
    require(document->Send(SCI_EOLANNOTATIONGETTEXT, 0) == 0);
    unsigned annotationUpdates = 0;
    const auto parent = GetParent(document->hwnd);
    const SUBCLASSPROC countAnnotations = [](HWND window, UINT m, WPARAM w, LPARAM l, UINT_PTR,
                                             DWORD_PTR ref) -> LRESULT {
        if (m == WM_NOTIFY) {
            const auto& n = *reinterpret_cast<const SCNotification*>(l);
            if (n.nmhdr.code == SCN_MODIFIED && (n.modificationType & SC_MOD_CHANGEEOLANNOTATION))
                ++*reinterpret_cast<unsigned*>(ref);
        }
        return DefSubclassProc(window, m, w, l);
    };
    require(SetWindowSubclass(parent, countAnnotations, 0x4742, reinterpret_cast<DWORD_PTR>(&annotationUpdates)));
    document->Send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("new uncommitted line\n"));
    RemoveWindowSubclass(parent, countAnnotations, 0x4742);
    // Clearing blame during BEFOREINSERT must not walk the whole document or leave a shifted annotation.
    require(annotationUpdates <= 2);
    document->Send(SCI_GOTOPOS, 0);
    wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0; });
    require(document->Send(SCI_EOLANNOTATIONGETTEXT, 2) == 0);
    char label[512]{};
    document->Send(SCI_EOLANNOTATIONGETTEXT, 0, reinterpret_cast<LPARAM>(label));
    require(std::string_view(label).find("Not Committed Yet") != std::string_view::npos);
    // Verify event-driven hover (SCN_DWELLSTART), scroll, layout resize, and error retry semantics.
    {
        SetForegroundWindow(frame);
        document->Send(SCI_GOTOLINE, 1);
        wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 1) > 0; });
        const auto line1End = document->Send(SCI_GETLINEENDPOSITION, 1);
        SCNotification dwell{};
        dwell.nmhdr.hwndFrom = document->hwnd;
        dwell.nmhdr.code = SCN_DWELLSTART;
        dwell.position = -1;
        dwell.x = static_cast<int>(document->Send(SCI_POINTXFROMPOSITION, 0, line1End) +
                                   document->Send(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>("   ")));
        dwell.y = static_cast<int>(document->Send(SCI_POINTYFROMPOSITION, 0, line1End) + 2);
        frame.plugins.ScintillaNotification(dwell);
        wait([&] { return popup && IsWindowVisible(popup); });
        // Scroll event must hide unpinned popup.
        SendMessageW(document->hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        require(!IsWindowVisible(popup));
        // Re-open via SCN_DWELLSTART and verify layout WM_SIZE hides popup.
        frame.plugins.ScintillaNotification(dwell);
        wait([&] { return popup && IsWindowVisible(popup); });
        RECT editorRc{};
        GetClientRect(document->hwnd, &editorRc);
        SendMessageW(document->hwnd, WM_SIZE, SIZE_RESTORED, MAKELPARAM(editorRc.right, editorRc.bottom));
        require(!IsWindowVisible(popup));
        // Re-open via SCN_DWELLSTART and verify cursor movement to another line with same commit uses cache cleanly.
        frame.plugins.ScintillaNotification(dwell);
        wait([&] { return popup && IsWindowVisible(popup); });
        document->Send(SCI_GOTOLINE, 2);
        wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 2) > 0; });
        require(!IsWindowVisible(popup));
    }
    // Verify error retry semantics: open untracked file -> fail -> commit -> Refresh -> succeeds.
    {
        const auto untracked = repository / L"untracked_retry.h";
        files::WriteAtomic(untracked, {"// untracked\n"});
        require(frame.Open(untracked));
        auto* retryDoc = frame.Active();
        retryDoc->Send(SCI_GOTOPOS, 0);
        const auto waitUntracked = GetTickCount64() + 1200;
        while (GetTickCount64() < waitUntracked) {
            MSG m{};
            while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&m);
                DispatchMessageW(&m);
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        }
        require(retryDoc->Send(SCI_EOLANNOTATIONGETTEXT, 0) == 0);
        git({L"add", L"--", L"untracked_retry.h"});
        git({L"-c", L"user.name=RetryUser", L"-c", L"user.email=retry@example.test", L"-c", L"commit.gpgsign=false",
             L"commit", L"-qm", L"Track retry file"});
        require(frame.plugins.Execute(plugin->items[2]._cmdID)); // Refresh
        wait([&] { return retryDoc->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0; });
        require(frame.Close(frame.tabs.GetActivePage()));
        require(frame.Active() == document);
    }
    require(frame.plugins.Execute(plugin->items[0]._cmdID));
    require(document->Send(SCI_EOLANNOTATIONGETTEXT, 0) == 0);
    document->Send(SCI_UNDO);
    require(document->Text() == text);
    document->Send(SCI_SETSAVEPOINT);
    require(frame.Close(frame.tabs.GetActivePage()));
    const auto position = frame.plugins.Message(NPPM_GETPOSFROMBUFFERID, frame.plugins.Buffer(&original), 0);
    frame.tabs.SetActivePage(static_cast<int>(position));
    frame.Refresh();
    if (!visible) frame.ShowWindow(SW_HIDE);
}
