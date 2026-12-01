#pragma once
#include "RuntimeDialogTests.h"
inline void RunFileWindowsTests(MainFrame& frame) {
    auto require = [](bool ok, std::source_location where = std::source_location::current()) { if (!ok) throw std::runtime_error("File Windows regression failed at " + std::to_string(where.line())); };
    require(frame.tabs.GetPageCount() == 0);
    auto requireMenuEnabled = [&] {
        frame.SendMessage(WM_INITMENUPOPUP, reinterpret_cast<WPARAM>(frame.windowMenu), 0);
        const auto state = GetMenuState(frame.windowMenu, ID_FILE_WINDOWS, MF_BYCOMMAND);
        require(state != UINT(-1) && !(state & (MF_DISABLED | MF_GRAYED)));
    };
    requireMenuEnabled();
    auto* first = frame.NewDocument(); first->untitled = L"zeta";
    auto* second = frame.NewDocument(); second->untitled = L"alpha";
    const auto directory = std::filesystem::temp_directory_path() / (L"MultiPad4-file-windows-" + std::to_wstring(GetCurrentProcessId()));
    std::filesystem::create_directories(directory);
    first->path = directory / L"zeta.txt"; second->path = directory / L"alpha.txt";
    first->Send(SCI_ADDTEXT, 10, reinterpret_cast<LPARAM>("0123456789"));
    second->Send(SCI_ADDTEXT, 2, reinterpret_cast<LPARAM>("ab"));
    requireMenuEnabled();
    runtimedialogtest::Run(frame, [&] { frame.SendMessage(WM_COMMAND, ID_FILE_WINDOWS); }, [&](HWND dialog) {
        const HWND list = GetDlgItem(dialog, IDC_FILE_WINDOWS_LIST);
        require(ListView_GetItemCount(list) == 2);
        ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED);
        SendMessageW(dialog, WM_COMMAND, IDC_FILE_WINDOWS_SAVE, 0);
        require(!first->Modified() && !second->Modified());
        require(files::Read(first->path).utf8 == "0123456789" && files::Read(second->path).utf8 == "ab");
        NMLISTVIEW click{}; click.hdr.idFrom = IDC_FILE_WINDOWS_LIST; click.hdr.code = LVN_COLUMNCLICK; click.iSubItem = 3;
        SendMessageW(dialog, WM_NOTIFY, 0, reinterpret_cast<LPARAM>(&click));
        wchar_t text[80]{}; ListView_GetItemText(list, 0, 0, text, 80); require(wcscmp(text, L"alpha.txt") == 0);
        SendMessageW(dialog, WM_COMMAND, IDC_FILE_WINDOWS_SORT, 0);
        require(frame.tabs.GetPageData(0) == second && frame.tabs.GetPageData(1) == first);
        require(frame.Active() == second);
        ListView_SetItemState(list, -1, 0, LVIS_SELECTED);
        require(!IsWindowEnabled(GetDlgItem(dialog, IDC_FILE_WINDOWS_ACTIVATE)));
        ListView_SetItemState(list, 1, LVIS_SELECTED, LVIS_SELECTED);
        CaptureQAWindow(dialog, L"issue-131-file-windows");
        PostMessageW(dialog, WM_COMMAND, IDC_FILE_WINDOWS_ACTIVATE, 0);
    });
    require(frame.Active() == first);
    runtimedialogtest::Run(frame, [&] { frame.ShowFileWindows(); }, [&](HWND dialog) {
        const HWND list = GetDlgItem(dialog, IDC_FILE_WINDOWS_LIST);
        ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED);
        first->Send(SCI_ADDTEXT, 1, reinterpret_cast<LPARAM>("!"));
        const auto timer = SetTimer(dialog, 1, 10, [](HWND owner, UINT, UINT_PTR id, DWORD) {
            const auto prompt = GetLastActivePopup(GetParent(owner));
            if (prompt != owner && GetDlgItem(prompt, IDYES)) {
                KillTimer(owner, id); PostMessageW(prompt, WM_COMMAND, IDCANCEL, 0);
            }
        });
        SendMessageW(dialog, WM_COMMAND, IDC_FILE_WINDOWS_CLOSE, 0);
        KillTimer(dialog, timer);
        require(first->Modified() && frame.tabs.GetPageCount() >= 1);
        first->Send(SCI_SETSAVEPOINT);
        ListView_SetItemState(list, -1, LVIS_SELECTED, LVIS_SELECTED);
        SendMessageW(dialog, WM_COMMAND, IDC_FILE_WINDOWS_CLOSE, 0);
        require(frame.tabs.GetPageCount() == 0 && ListView_GetItemCount(list) == 0);
        require(!IsWindowEnabled(GetDlgItem(dialog, IDC_FILE_WINDOWS_SAVE)));
        PostMessageW(dialog, WM_COMMAND, IDOK, 0);
    });
    const auto language = GetThreadUILanguage();
    SetThreadUILanguage(MAKELANGID(LANG_CHINESE, SUBLANG_CHINESE_SIMPLIFIED));
    runtimedialogtest::Run(frame, [&] { frame.ShowFileWindows(); }, [&](HWND dialog) {
        wchar_t text[80]{}; GetWindowTextW(dialog, text, 80);
        require(std::wstring(text) == L"文件窗口 - 总计: 0");
        GetDlgItemTextW(dialog, IDC_FILE_WINDOWS_SAVE, text, 80);
        require(std::wstring(text) == L"保存文件(&S)");
        PostMessageW(dialog, WM_COMMAND, IDOK, 0);
    });
    SetThreadUILanguage(language);
    std::filesystem::remove_all(directory);
}
