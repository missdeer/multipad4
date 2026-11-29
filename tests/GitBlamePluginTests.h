#pragma once
#include "QAArtifacts.h"

inline void RunGitBlamePluginTests(MainFrame& frame, EditorDocument& original) {
    if (frame.plugins.onlyModule != L"__bundled__") return;
    auto require = [](bool ok, std::source_location where = std::source_location::current()) {
        if (!ok) throw std::runtime_error("Git blame integration failed at " + std::to_string(where.line()));
    };
    const auto plugin = std::ranges::find_if(frame.plugins.plugins, [](const auto& p) { return p.module == L"GitBlame.dll"; });
    require(plugin != frame.plugins.plugins.end() && plugin->count == 3);
    const auto previousArtifacts = qaArtifactDirectory;
    if (qaArtifactDirectory.empty()) qaArtifactDirectory = std::filesystem::current_path() / L"tmp/git-blame-artifacts";
    struct RestoreArtifacts { std::filesystem::path path; ~RestoreArtifacts() { qaArtifactDirectory = path; } } restore{previousArtifacts};
    const auto source = std::filesystem::path(__FILE__).parent_path().parent_path() / L"src" / L"FileIO.h";
    require(frame.Open(source));
    auto* document = frame.Active();
    const auto text = document->Text();
    auto wait = [&](auto predicate, std::source_location where = std::source_location::current()) {
        const auto deadline = GetTickCount64() + 20000;
        while (!predicate() && GetTickCount64() < deadline) {
            MSG message{};
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        }
        require(predicate(), where);
    };
    document->Send(SCI_GOTOPOS, 0);
    wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0; });
    const auto style = document->Send(SCI_EOLANNOTATIONGETSTYLEOFFSET);
    require(style >= 256 && document->Send(SCI_STYLEGETFORE, style) == RGB(120, 125, 180));
    require(document->Send(SCI_STYLEGETSIZEFRACTIONAL, style) == document->Send(SCI_STYLEGETSIZEFRACTIONAL, STYLE_DEFAULT));
    require(document->Text() == text && !document->Modified());
    const bool visible = IsWindowVisible(frame) != FALSE;
    frame.ShowWindow(SW_SHOWNORMAL); frame.UpdateLayout();
    const auto child = frame.tabs.GetPageHWND(frame.tabs.GetActivePage());
    SendMessageW(frame.m_hWndMDIClient, WM_MDIACTIVATE, reinterpret_cast<WPARAM>(child), 0);
    frame.MDIMaximize(child);
    SetForegroundWindow(frame); SetFocus(document->hwnd);
    MSG queued{};
    while (PeekMessageW(&queued, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&queued); DispatchMessageW(&queued); }
    require(frame.plugins.Execute(plugin->items[1]._cmdID));
    HWND popup = nullptr;
    wait([&] { popup = FindWindowW(L"MultiPad4.GitBlame.Popup", L"Git Blame"); return popup && IsWindowVisible(popup); });
    CaptureQAWindow(document->hwnd, L"GitBlame-inline");
    CaptureQAWindow(popup, L"GitBlame-details");
    SendMessageW(popup, WM_CLOSE, 0, 0);
    document->Send(SCI_GOTOLINE, 1);
    wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 1) > 0; });
    require(document->Send(SCI_EOLANNOTATIONGETTEXT, 0) == 0);
    document->Send(SCI_INSERTTEXT, 0, reinterpret_cast<LPARAM>("new uncommitted line\n"));
    document->Send(SCI_GOTOPOS, 0);
    wait([&] { return document->Send(SCI_EOLANNOTATIONGETTEXT, 0) > 0; });
    char label[512]{}; document->Send(SCI_EOLANNOTATIONGETTEXT, 0, reinterpret_cast<LPARAM>(label));
    require(std::string_view(label).find("Not Committed Yet") != std::string::npos);
    require(frame.plugins.Execute(plugin->items[0]._cmdID));
    require(document->Send(SCI_EOLANNOTATIONGETTEXT, 0) == 0);
    document->Send(SCI_UNDO); require(document->Text() == text);
    document->Send(SCI_SETSAVEPOINT);
    require(frame.Close(frame.tabs.GetActivePage()));
    const auto position = frame.plugins.Message(NPPM_GETPOSFROMBUFFERID, frame.plugins.Buffer(&original), 0);
    frame.tabs.SetActivePage(static_cast<int>(position)); frame.Refresh();
    if (!visible) frame.ShowWindow(SW_HIDE);
}
