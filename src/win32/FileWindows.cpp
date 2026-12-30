#include "MainFrame.h"
#include "StyleManager.h"
#include "UiText.h"
#include <algorithm>

namespace
{
struct FileWindowRow
{
    unsigned long long identity;
    std::array<std::wstring, 5> text;
    unsigned long long size = 0, modified = 0;
};
struct FileWindows
{
    MainFrame& frame;
    HWND dialog = nullptr, list = nullptr;
    std::vector<FileWindowRow> rows;
    int column = -1;
    bool descending = false, busy = false;

    int Index(unsigned long long identity) const
    {
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i)
        {
            if (static_cast<EditorDocument*>(frame.tabs.GetPageData(i))->searchIdentity == identity)
            {
                return i;
            }
        }
        return -1;
    }
    std::vector<unsigned long long> Selected() const
    {
        std::vector<unsigned long long> result;
        for (int i = -1; (i = ListView_GetNextItem(list, i, LVNI_SELECTED)) != -1;)
        {
            result.push_back(rows[i].identity);
        }
        return result;
    }
    void Buttons() const
    {
        const auto count = ListView_GetSelectedCount(list);
        EnableWindow(GetDlgItem(dialog, IDC_FILE_WINDOWS_ACTIVATE), count == 1);
        EnableWindow(GetDlgItem(dialog, IDC_FILE_WINDOWS_SAVE), count != 0);
        EnableWindow(GetDlgItem(dialog, IDC_FILE_WINDOWS_CLOSE), count != 0);
        EnableWindow(GetDlgItem(dialog, IDC_FILE_WINDOWS_SORT), rows.size() > 1);
    }
    void Refresh(const std::vector<unsigned long long>& selected)
    {
        rows.clear();
        for (int i = 0; i < frame.tabs.GetPageCount(); ++i)
        {
            auto& d = *static_cast<EditorDocument*>(frame.tabs.GetPageData(i));
            EnsureDocumentStyleConfigured(d);
            FileWindowRow row{d.searchIdentity, {d.Title(), d.path.parent_path().wstring(), d.language}};
            row.size = d.FastView() ? d.fastView->Size() : d.Send(SCI_GETLENGTH);
            row.text[3] = std::to_wstring(row.size);
            WIN32_FILE_ATTRIBUTE_DATA data{};
            if (!d.path.empty() && GetFileAttributesExW(d.path.c_str(), GetFileExInfoStandard, &data))
            {
                row.modified = (static_cast<unsigned long long>(data.ftLastWriteTime.dwHighDateTime) << 32) |
                               data.ftLastWriteTime.dwLowDateTime;
                FILETIME local{};
                SYSTEMTIME time{};
                if (FileTimeToLocalFileTime(&data.ftLastWriteTime, &local) && FileTimeToSystemTime(&local, &time))
                {
                    wchar_t value[64]{};
                    swprintf_s(value, L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay, time.wHour,
                               time.wMinute, time.wSecond);
                    row.text[4] = value;
                }
            }
            rows.push_back(std::move(row));
        }
        if (column >= 0)
        {
            std::stable_sort(rows.begin(), rows.end(),
                             [&](const auto& a, const auto& b)
                             {
                                 int comparison;
                                 if (column == 3 || column == 4)
                                 {
                                     const auto av = column == 3 ? a.size : a.modified,
                                                bv = column == 3 ? b.size : b.modified;
                                     comparison = av < bv ? -1 : av > bv ? 1 : 0;
                                 }
                                 else
                                 {
                                     comparison = CompareStringOrdinal(a.text[column].c_str(), -1,
                                                                       b.text[column].c_str(), -1, TRUE) -
                                                  CSTR_EQUAL;
                                 }
                                 return descending ? comparison > 0 : comparison < 0;
                             });
        }
        SendMessageW(list, WM_SETREDRAW, FALSE, 0);
        ListView_DeleteAllItems(list);
        for (size_t i = 0; i < rows.size(); ++i)
        {
            LVITEMW item{};
            item.mask = LVIF_TEXT;
            item.iItem = static_cast<int>(i);
            item.pszText = rows[i].text[0].data();
            ListView_InsertItem(list, &item);
            for (int c = 1; c < 5; ++c)
            {
                ListView_SetItemText(list, item.iItem, c, rows[i].text[c].data());
            }
            if (std::find(selected.begin(), selected.end(), rows[i].identity) != selected.end())
            {
                ListView_SetItemState(list, item.iItem, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
            }
        }
        SendMessageW(list, WM_SETREDRAW, TRUE, 0);
        InvalidateRect(list, nullptr, TRUE);
        const auto title = std::wstring(UiText(IDS_UI_FILE_WINDOWS_TITLE)) + std::to_wstring(rows.size());
        SetWindowTextW(dialog, title.c_str());
        Buttons();
    }
    void Command(int command)
    {
        // Save and close prompts pump messages; keep this dialog from starting a second operation.
        struct Operation
        {
            FileWindows& state;
            explicit Operation(FileWindows& value) : state(value)
            {
                state.busy = true;
                EnableWindow(state.dialog, FALSE);
            }
            ~Operation()
            {
                state.busy = false;
                if (IsWindow(state.dialog))
                {
                    EnableWindow(state.dialog, TRUE);
                }
            }
        } operation(*this);
        FrameOperation frameOperation(frame.runtime, frame.m_hWnd);
        const auto selected = Selected();
        if (command == IDC_FILE_WINDOWS_SORT)
        {
            // Apply the visible order through the tab strip so MDI/document ownership stays intact.
            for (size_t i = 0; i < rows.size(); ++i)
            {
                const int index = Index(rows[i].identity);
                if (index >= 0)
                {
                    frame.tabStrip.MoveItem(index, static_cast<int>(i));
                }
            }
            frame.Refresh();
        }
        else
        {
            for (const auto identity : selected)
            {
                const int index = Index(identity);
                if (index < 0)
                {
                    continue;
                }
                if (command == IDC_FILE_WINDOWS_ACTIVATE)
                {
                    frame.tabs.SetActivePage(index);
                    frame.Refresh();
                    EndDialog(dialog, IDOK);
                    return;
                }
                auto* d = static_cast<EditorDocument*>(frame.tabs.GetPageData(index));
                if (command == IDC_FILE_WINDOWS_SAVE && !frame.Save(*d))
                {
                    break;
                }
                if (command == IDC_FILE_WINDOWS_CLOSE && !frame.Close(index))
                {
                    break;
                }
            }
        }
        Refresh(selected);
    }
};
INT_PTR CALLBACK Procedure(HWND dialog, UINT message, WPARAM w, LPARAM l)
{
    auto* state = reinterpret_cast<FileWindows*>(GetWindowLongPtrW(dialog, DWLP_USER));
    if (message == WM_INITDIALOG)
    {
        state = reinterpret_cast<FileWindows*>(l);
        state->dialog = dialog;
        SetWindowLongPtrW(dialog, DWLP_USER, l);
    }
    if (!state)
    {
        return FALSE;
    }
    try
    {
        if (message == WM_INITDIALOG)
        {
            state->list = GetDlgItem(dialog, IDC_FILE_WINDOWS_LIST);
            ListView_SetExtendedListViewStyle(state->list,
                                              LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
            const UINT ids[]{IDS_UI_FILE_NAME, IDS_UI_FILE_PATH, IDS_UI_FILE_TYPE, IDS_UI_FILE_SIZE,
                             IDS_UI_FILE_MODIFIED};
            const int widths[]{130, 210, 100, 85, 160};
            for (int i = 0; i < 5; ++i)
            {
                LVCOLUMNW column{};
                column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_FMT;
                column.pszText = const_cast<wchar_t*>(UiText(ids[i]));
                column.cx = MulDiv(widths[i], GetDpiForWindow(dialog), 96);
                column.fmt = i == 3 ? LVCFMT_RIGHT : LVCFMT_LEFT;
                ListView_InsertColumn(state->list, i, &column);
            }
            const UINT buttons[]{IDC_FILE_WINDOWS_ACTIVATE, IDC_FILE_WINDOWS_SAVE, IDC_FILE_WINDOWS_CLOSE,
                                 IDC_FILE_WINDOWS_SORT};
            const UINT labels[]{IDS_UI_ACTIVATE_FILE, IDS_UI_SAVE_FILES, IDS_UI_CLOSE_FILES, IDS_UI_SORT_FILES};
            for (int i = 0; i < 4; ++i)
            {
                SetDlgItemTextW(dialog, buttons[i], UiText(labels[i]));
            }
            SetDlgItemTextW(dialog, IDOK, UiText(IDS_UI_OK));
            auto* active = state->frame.Active();
            state->Refresh(active ? std::vector{active->searchIdentity} : std::vector<unsigned long long>{});
            return TRUE;
        }
        if (state->busy && (message == WM_COMMAND || message == WM_NOTIFY))
        {
            return TRUE;
        }
        if (message == WM_NOTIFY && reinterpret_cast<NMHDR*>(l)->idFrom == IDC_FILE_WINDOWS_LIST)
        {
            const auto code = reinterpret_cast<NMHDR*>(l)->code;
            if (code == LVN_ITEMCHANGED)
            {
                state->Buttons();
            }
            if (code == NM_DBLCLK)
            {
                state->Command(IDC_FILE_WINDOWS_ACTIVATE);
            }
            if (code == LVN_COLUMNCLICK)
            {
                const int column = reinterpret_cast<NMLISTVIEW*>(l)->iSubItem;
                state->descending = column == state->column && !state->descending;
                state->column = column;
                state->Refresh(state->Selected());
            }
            return TRUE;
        }
        if (message == WM_COMMAND)
        {
            const int command = LOWORD(w);
            if (command == IDOK || command == IDCANCEL)
            {
                EndDialog(dialog, command);
            }
            else if (command >= IDC_FILE_WINDOWS_ACTIVATE && command <= IDC_FILE_WINDOWS_SORT)
            {
                state->Command(command);
            }
            return TRUE;
        }
    }
    catch (const std::exception& error)
    {
        state->frame.Error(error);
    }
    return FALSE;
}
} // namespace
void MainFrame::ShowFileWindows()
{
    FileWindows state{*this};
    DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_FILE_WINDOWS), m_hWnd, Procedure,
                    reinterpret_cast<LPARAM>(&state));
}
