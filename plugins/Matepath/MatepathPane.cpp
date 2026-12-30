#include "MenuStrings.h"
#include "../../src/win32/UiText.h"
#include "MatepathPane.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <richedit.h>
#include "Dlapi.h"

namespace
{
std::wstring ControlText(HWND window)
{
    std::wstring text(static_cast<size_t>(GetWindowTextLengthW(window)) + 1, L'\0');
    text.resize(GetWindowTextW(window, text.data(), static_cast<int>(text.size())));
    return text;
}
} // namespace
void MatepathPane::CreatePane(HWND frame, HINSTANCE instance)
{
    owner = frame;
    RECT rect{100, 100, 460, 650};
    Create(frame, rect, UiText(IDS_UI_MATEPATH_FILE_BROWSER), instance);
}
void MatepathPane::DestroyPane()
{
    if (IsWindow())
    {
        DestroyWindow();
    }
}
void MatepathPane::SetSide(DockSide value, bool show)
{
    DockPlacement placement = Placement();
    constexpr PaneSide sides[]{PaneSide::Left, PaneSide::Right, PaneSide::Bottom, PaneSide::Floating};
    placement.side = sides[static_cast<int>(value)];
    if (value == DockSide::Floating)
    {
        RECT rect{};
        ::GetWindowRect(owner, &rect);
        placement.floating = {rect.left + 80, rect.top + 110, rect.left + 480, rect.top + 660};
    }
    else
    {
        placement.width = placement.height = MulDiv(300, GetDpiForWindow(owner), 96);
    }
    placement.visible = show;
    Place(placement);
    side = value;
    visible = show;
    Layout();
}
void MatepathPane::Toggle()
{
    if (visible)
    {
        side = CurrentSide();
        Hide();
    }
    else
    {
        Show();
    }
    visible = !visible;
}
DockSide MatepathPane::CurrentSide() const
{
    switch (Placement().side)
    {
    case PaneSide::Left:
        return DockSide::Left;
    case PaneSide::Right:
        return DockSide::Right;
    case PaneSide::Floating:
        return DockSide::Floating;
    default:
        return DockSide::Bottom;
    }
}
LRESULT MatepathPane::OnCreate(UINT, WPARAM, LPARAM, BOOL& handled)
{
    const auto instance = reinterpret_cast<HINSTANCE>(::GetWindowLongPtrW(m_hWnd, GWLP_HINSTANCE));
    auto create = [&](const wchar_t* type, const wchar_t* text, DWORD style, DWORD ex, int id)
    {
        return CreateWindowExW(ex, type, text, style, 0, 0, 0, 0, m_hWnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
    };
    tooltips = create(TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0);
    auto button = [&](HWND& control, int id, LPCWSTR text)
    {
        // Keep the descriptive caption for accessibility; draw only the icon.
        control = create(WC_BUTTONW, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, id);
        TOOLINFOW info{sizeof(info), TTF_IDISHWND | TTF_SUBCLASS, m_hWnd, reinterpret_cast<UINT_PTR>(control)};
        info.lpszText = const_cast<LPWSTR>(text);
        ::SendMessageW(tooltips, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
    };
    button(back, Back, UiText(IDS_UI_BACK));
    button(forward, Forward, UiText(IDS_UI_FORWARD));
    button(up, Up, UiText(IDS_UI_UP));
    button(reload, Reload, UiText(IDS_UI_REFRESH));
    button(go, Go, UiText(IDS_UI_GO));
    button(apply, Filter, UiText(IDS_UI_FILTER));
    button(browse, Browse, UiText(IDS_UI_SELECT_FOLDER));
    if (!richEditLibrary)
    {
        return -1;
    }
    auto edit = [&](int id)
    {
        HWND field =
            create(MSFTEDIT_CLASS, nullptr, WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, WS_EX_CLIENTEDGE, id);
        ::SendMessageW(field, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        return field;
    };
    address = edit(Address);
    pattern = create(WC_COMBOBOXW, nullptr,
                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWN | CBS_AUTOHSCROLL | WS_VSCROLL, 0, Pattern);
    for (const wchar_t* preset : {L"*.*", L"*.c;*.cc;*.cpp;*.cxx;*.h;*.hh;*.hpp;*.hxx;*.ixx;*.cppm", L"*.java;*.jav",
                                  L"*.cs;*.csx", L"*.py;*.pyw", L"*.js;*.jsx;*.mjs;*.ts;*.tsx", L"*.html;*.htm;*.css",
                                  L"*.json;*.xml;*.yaml;*.yml;*.toml", L"*.txt;*.md;*.rst"})
    {
        ::SendMessageW(pattern, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(preset));
    }
    ::SetWindowTextW(pattern, L"*.*");
    ::SendMessageW(pattern, CB_LIMITTEXT, DL_FILTER_BUFSIZE - 2, 0);
    list = create(WC_LISTVIEWW, nullptr,
                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | LVS_REPORT | LVS_SINGLESEL | LVS_SHAREIMAGELISTS |
                      LVS_NOCOLUMNHEADER,
                  WS_EX_CLIENTEDGE, 200);
    if (!list || !address || !pattern)
    {
        handled = TRUE;
        return -1;
    }
    ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER | LVS_EX_LABELTIP);
    std::wstring columnName = UiText(IDS_UI_NAME);
    LVCOLUMNW column{LVCF_TEXT | LVCF_WIDTH | LVCF_FMT, LVCFMT_LEFT, 280, columnName.data()};
    ListView_InsertColumn(list, 0, &column);
    DirList_Init(list);
    wchar_t path[MAX_PATH]{};
    if (GetModuleFileNameW(nullptr, path, MAX_PATH))
    {
        Navigate(std::filesystem::path(path).parent_path());
    }
    handled = FALSE;
    return 0;
}
LRESULT MatepathPane::OnEraseBackground(UINT, WPARAM dc, LPARAM, BOOL&)
{
    // The docking base suppresses erasure for panes covered by a single child.
    // Our controls leave margins and gaps that need their own background.
    RECT client{};
    GetClientRect(&client);
    FillRect(reinterpret_cast<HDC>(dc), &client, GetSysColorBrush(COLOR_BTNFACE));
    return 1;
}
LRESULT MatepathPane::OnDrawButton(UINT, WPARAM, LPARAM l, BOOL& handled)
{
    const auto* item = reinterpret_cast<DRAWITEMSTRUCT*>(l);
    if (item->CtlType != ODT_BUTTON || ((item->CtlID < Back || item->CtlID > Filter) && item->CtlID != Browse))
    {
        handled = FALSE;
        return 0;
    }
    // Segoe MDL2 Assets: Back, Forward, Up, Refresh, Forward, Filter.
    constexpr wchar_t glyphs[]{0xE72B, 0xE72A, 0xE74A, 0xE72C, 0xE72A, 0xE71C};
    const bool disabled = (item->itemState & ODS_DISABLED) != 0;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    RECT rect = item->rcItem;
    const int saved = SaveDC(item->hDC);
    HTHEME theme = OpenThemeData(item->hwndItem, L"Button");
    if (theme)
    {
        const int state = disabled                           ? PBS_DISABLED
                          : pressed                          ? PBS_PRESSED
                          : (item->itemState & ODS_HOTLIGHT) ? PBS_HOT
                          : (item->itemState & ODS_FOCUS)    ? PBS_DEFAULTED
                                                             : PBS_NORMAL;
        DrawThemeParentBackground(item->hwndItem, item->hDC, &rect);
        DrawThemeBackground(theme, item->hDC, BP_PUSHBUTTON, state, &rect, nullptr);
        CloseThemeData(theme);
    }
    else
    {
        DrawFrameControl(item->hDC, &rect, DFC_BUTTON,
                         DFCS_BUTTONPUSH | (disabled ? DFCS_INACTIVE : 0) | (pressed ? DFCS_PUSHED : 0));
        if (pressed)
        {
            OffsetRect(&rect, 1, 1);
        }
    }
    if (iconFont)
    {
        SelectObject(item->hDC, iconFont.get());
    }
    SetBkMode(item->hDC, TRANSPARENT);
    SetTextColor(item->hDC, GetSysColor(disabled ? COLOR_GRAYTEXT : COLOR_BTNTEXT));
    const wchar_t glyph = item->CtlID == Browse ? 0xE8B7 : glyphs[item->CtlID - Back];
    DrawTextW(item->hDC, &glyph, 1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    if ((item->itemState & (ODS_FOCUS | ODS_NOFOCUSRECT)) == ODS_FOCUS)
    {
        RECT focus = item->rcItem;
        InflateRect(&focus, -3, -3);
        DrawFocusRect(item->hDC, &focus);
    }
    RestoreDC(item->hDC, saved);
    return TRUE;
}
void MatepathPane::Layout()
{
    if (!list)
    {
        return;
    }
    RECT r{};
    GetClientRect(&r);
    const int dpi = GetDpiForWindow(m_hWnd);
    auto px = [dpi](int value)
    {
        return MulDiv(value, dpi, 96);
    };
    if (iconDpi != dpi)
    {
        iconFont.reset(CreateFontW(-px(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                   OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH,
                                   L"Segoe MDL2 Assets"));
        iconDpi = dpi;
        for (HWND control : {back, forward, up, reload, go, apply, browse})
        {
            ::InvalidateRect(control, nullptr, TRUE);
        }
    }
    const int gap = px(4), row = px(25), width = max(0, static_cast<int>(r.right) - gap * 2), button = px(32);
    ::MoveWindow(back, gap, gap, px(32), row, TRUE);
    ::MoveWindow(forward, gap + px(36), gap, px(32), row, TRUE);
    ::MoveWindow(up, gap + px(72), gap, px(32), row, TRUE);
    ::MoveWindow(reload, gap + px(108), gap, button, row, TRUE);
    ::MoveWindow(browse, gap + px(144), gap, button, row, TRUE);
    const int editWidth = max(0, width - button - gap);
    ::MoveWindow(address, gap, row + gap * 2, editWidth, row, TRUE);
    ::MoveWindow(go, gap * 2 + editWidth, row + gap * 2, button, row, TRUE);
    ::MoveWindow(pattern, gap, row * 2 + gap * 3, editWidth, row * 10, TRUE);
    ::SendMessageW(pattern, CB_SETDROPPEDWIDTH, px(420), 0);
    ::MoveWindow(apply, gap * 2 + editWidth, row * 2 + gap * 3, button, row, TRUE);
    const int top = row * 3 + gap * 4;
    ::MoveWindow(list, gap, top, width, max(0, static_cast<int>(r.bottom) - top - gap), TRUE);
    ListView_SetColumnWidth(list, 0, LVSCW_AUTOSIZE_USEHEADER);
}
bool MatepathPane::Navigate(const std::filesystem::path& input, bool remember)
{
    std::error_code ec;
    auto path = input.is_absolute() ? input : directory / input;
    path = std::filesystem::weakly_canonical(path, ec);
    // The upstream Shell API uses MAX_PATH buffers. Reject unsupported paths
    // before calling it, and leave the current list/history intact on failure.
    if (ec || path.native().size() >= MAX_PATH || !std::filesystem::is_directory(path, ec) || ec)
    {
        return false;
    }
    PIDLIST_ABSOLUTE pidl = nullptr;
    IShellFolder* folder = nullptr;
    HRESULT hr = SHParseDisplayName(path.c_str(), nullptr, &pidl, 0, nullptr);
    if (SUCCEEDED(hr))
    {
        hr = SHBindToObject(nullptr, pidl, nullptr, IID_PPV_ARGS(&folder));
    }
    IEnumIDList* items = nullptr;
    if (SUCCEEDED(hr))
    {
        hr = folder->EnumObjects(m_hWnd, SHCONTF_FOLDERS | SHCONTF_NONFOLDERS, &items);
    }
    if (items)
    {
        items->Release();
    }
    if (folder)
    {
        folder->Release();
    }
    CoTaskMemFree(pidl);
    if (FAILED(hr))
    {
        return false;
    }
    if (remember && (history.empty() || path != directory))
    {
        if (!history.empty())
        {
            history.resize(historyIndex + 1);
        }
        history.push_back(path);
        historyIndex = history.size() - 1;
    }
    directory = std::move(path);
    ::SetWindowTextW(address, directory.c_str());
    RefreshItems();
    return true;
}
void MatepathPane::RefreshItems()
{
    if (directory.empty())
    {
        return;
    }
    DirListItem selected{};
    selected.mask = DLI_FILENAME;
    DirList_GetItem(list, -1, &selected);
    DirList_Fill(list, directory.c_str(), DL_FOLDERS | DL_NONFOLDERS | (showHidden ? DL_INCLHIDDEN : 0),
                 fileSpec.c_str(), false, false, sort, reverse);
    DirList_StartIconThread(list); // Host adaptation resolves icons on this STA.
    if (*selected.szFileName)
    {
        DirList_SelectItem(list, nullptr, selected.szFileName);
    }
    ::EnableWindow(back, !history.empty() && historyIndex > 0);
    ::EnableWindow(forward, historyIndex + 1 < history.size());
    ::EnableWindow(up, directory.has_parent_path() && directory != directory.parent_path());
}
void MatepathPane::ActivateSelection()
{
    DirListItem item{};
    item.mask = DLI_ALL;
    if (DirList_GetItem(list, -1, &item) < 0)
    {
        return;
    }
    if (item.ntype == DLE_DIR)
    {
        if (!Navigate(item.szFileName))
        {
            MessageBeep(MB_ICONWARNING);
        }
    }
    else if (item.ntype == DLE_FILE)
    {
        // Synchronous notification: the frame consumes the path before return.
        ::SendMessageW(owner, NPPM_DOOPEN, 0, reinterpret_cast<LPARAM>(item.szFileName));
    }
}
void MatepathPane::Reveal(const std::filesystem::path& path)
{
    if (Navigate(path.parent_path()))
    {
        DirList_SelectItem(list, nullptr, path.c_str());
    }
}
BOOL MatepathPane::PreTranslateMessage(MSG* msg)
{
    if (msg->hwnd != m_hWnd && !IsChild(msg->hwnd))
    {
        return FALSE;
    }
    if (msg->message == WM_KEYDOWN)
    {
        if (msg->wParam == VK_RETURN)
        {
            if (msg->hwnd == address)
            {
                SendMessage(WM_COMMAND, Go);
            }
            else if (msg->hwnd == pattern || ::IsChild(pattern, msg->hwnd))
            {
                if (::SendMessageW(pattern, CB_GETDROPPEDSTATE, 0, 0))
                {
                    return FALSE;
                }
                SendMessage(WM_COMMAND, Filter);
            }
            else if (msg->hwnd == list)
            {
                ActivateSelection();
            }
            else if (const int id = ::GetDlgCtrlID(msg->hwnd); (id >= Back && id <= Filter) || id == Browse)
            {
                ::SendMessageW(msg->hwnd, BM_CLICK, 0, 0);
            }
            else
            {
                return FALSE;
            }
            return TRUE;
        }
        if (msg->wParam == VK_F5)
        {
            RefreshItems();
            return TRUE;
        }
        if (msg->hwnd == list && msg->wParam == VK_BACK)
        {
            SendMessage(WM_COMMAND, Up);
            return TRUE;
        }
    }
    if (msg->message == WM_SYSKEYDOWN && (msg->wParam == VK_LEFT || msg->wParam == VK_RIGHT || msg->wParam == VK_UP))
    {
        SendMessage(WM_COMMAND, msg->wParam == VK_LEFT ? Back : msg->wParam == VK_RIGHT ? Forward : Up);
        return TRUE;
    }
    // The pane's buttons and edits share tab order without claiming frame shortcuts.
    if (msg->message == WM_KEYDOWN && msg->wParam == VK_TAB && GetKeyState(VK_CONTROL) >= 0 &&
        GetKeyState(VK_MENU) >= 0)
    {
        const HWND current = ::IsChild(pattern, msg->hwnd) ? pattern : msg->hwnd;
        if (HWND next = ::GetNextDlgTabItem(m_hWnd, current, GetKeyState(VK_SHIFT) < 0))
        {
            ::SetFocus(next);
        }
        return TRUE;
    }
    return FALSE;
}
LRESULT MatepathPane::OnCommand(WORD code, WORD id, HWND, BOOL&)
{
    switch (id)
    {
    case Pattern:
        if (code == CBN_SELENDOK)
        {
            const auto index = ::SendMessageW(pattern, CB_GETCURSEL, 0, 0);
            if (index != CB_ERR)
            {
                std::wstring preset(static_cast<size_t>(::SendMessageW(pattern, CB_GETLBTEXTLEN, index, 0)) + 1, L'\0');
                ::SendMessageW(pattern, CB_GETLBTEXT, index, reinterpret_cast<LPARAM>(preset.data()));
                ::SetWindowTextW(pattern, preset.c_str());
                SendMessage(WM_COMMAND, Filter);
            }
        }
        break;
    case Back:
    case Forward:
    {
        if (history.empty() || (id == Back ? historyIndex == 0 : historyIndex + 1 >= history.size()))
        {
            break;
        }
        const size_t next = id == Back ? historyIndex - 1 : historyIndex + 1;
        if (Navigate(history[next], false))
        {
            historyIndex = next;
            RefreshItems();
        }
        break;
    }
    case Up:
        if (!Navigate(directory.parent_path()))
        {
            MessageBeep(MB_ICONWARNING);
        }
        break;
    case Reload:
        RefreshItems();
        break;
    case Go:
        if (!Navigate(ControlText(address)))
        {
            MessageBox(UiText(IDS_UI_FOLDER_OPEN_ERROR), L"Matepath", MB_ICONWARNING);
        }
        break;
    case Browse:
    {
        BROWSEINFOW info{};
        info.hwndOwner = m_hWnd;
        info.lpszTitle = UiText(IDS_UI_SELECT_FOLDER);
        info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
        info.lParam = reinterpret_cast<LPARAM>(directory.c_str());
        info.lpfn = [](HWND dialog, UINT message, LPARAM, LPARAM initial) -> int
        {
            if (message == BFFM_INITIALIZED)
            {
                ::SendMessageW(dialog, BFFM_SETSELECTIONW, TRUE, initial);
            }
            return 0;
        };
        if (auto item = SHBrowseForFolderW(&info))
        {
            wchar_t path[MAX_PATH]{};
            const bool valid = SHGetPathFromIDListW(item, path) != FALSE;
            CoTaskMemFree(item);
            if (!valid || !Navigate(path))
            {
                MessageBox(UiText(IDS_UI_FOLDER_OPEN_ERROR), L"Matepath", MB_ICONWARNING);
            }
        }
        break;
    }
    case Filter:
        fileSpec = ControlText(pattern);
        if (fileSpec.empty())
        {
            fileSpec = L"*.*";
        }
        RefreshItems();
        break;
    case Hidden:
        showHidden = !showHidden;
        RefreshItems();
        break;
    case Properties:
        DirList_PropertyDlg(list, -1);
        break;
    case SortName:
    case SortSize:
    case SortType:
    case SortDate:
        sort = id - SortName;
        RefreshItems();
        break;
    case Reverse:
        reverse = !reverse;
        RefreshItems();
        break;
    case Follow:
        SendMessage(WM_MATEPATH_ACTION, 10, 0);
        break;
    }
    return 0;
}
LRESULT MatepathPane::OnNotify(UINT, WPARAM, LPARAM l, BOOL& handled)
{
    auto* notification = reinterpret_cast<NMHDR*>(l);
    if (notification->hwndFrom != list)
    {
        handled = FALSE;
        return 0;
    }
    switch (notification->code)
    {
    case LVN_GETDISPINFOW:
        DirList_GetDispInfo(list, l);
        break;
    case LVN_DELETEITEM:
        DirList_DeleteItem(list, l);
        break;
    case NM_DBLCLK:
        ActivateSelection();
        break;
    case LVN_BEGINDRAG:
    case LVN_BEGINRDRAG:
        DirList_DoDragDrop(list, l);
        RefreshItems();
        break;
    default:
        handled = FALSE;
    }
    return 0;
}
LRESULT MatepathPane::OnContext(UINT, WPARAM source, LPARAM l, BOOL&)
{
    HMENU menu = CreatePopupMenu();
    if (reinterpret_cast<HWND>(source) == list)
    {
        AppendMenuW(menu, MF_STRING, Properties, UiText(IDS_UI_PROPERTIES));
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING, Follow, UiText(IDS_UI_LOCATE_ACTIVE_DOCUMENT));
    AppendMenuW(menu, MF_STRING | (showHidden ? MF_CHECKED : 0), Hidden, UiText(IDS_UI_SHOW_HIDDEN_FILES));
    const wchar_t* names[]{UiText(IDS_UI_SORT_BY_NAME), UiText(IDS_UI_SORT_BY_SIZE), UiText(IDS_UI_SORT_BY_TYPE),
                           UiText(IDS_UI_SORT_BY_MODIFIED_TIME)};
    for (int i = 0; i < 4; ++i)
    {
        AppendMenuW(menu, MF_STRING | (sort == i ? MF_CHECKED : 0), SortName + i, names[i]);
    }
    AppendMenuW(menu, MF_STRING | (reverse ? MF_CHECKED : 0), Reverse, UiText(IDS_UI_REVERSE_SORT));
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 1001, UiText(IDS_UI_DOCK_LEFT));
    AppendMenuW(menu, MF_STRING, 1002, UiText(IDS_UI_DOCK_RIGHT));
    AppendMenuW(menu, MF_STRING, 1003, UiText(IDS_UI_DOCK_BOTTOM));
    AppendMenuW(menu, MF_STRING, 1004, UiText(IDS_UI_FLOAT));
    AppendMenuW(menu, MF_STRING, 1000, UiText(IDS_UI_HIDE));
    POINT p{GET_X_LPARAM(l), GET_Y_LPARAM(l)};
    if (p.x == -1 && p.y == -1)
    {
        p = {10, 10};
        ClientToScreen(&p);
    }
    const int id = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, m_hWnd, nullptr);
    DestroyMenu(menu);
    if (id >= 1000)
    {
        PostMessage(WM_MATEPATH_ACTION, id - 1000, 0);
    }
    else if (id)
    {
        SendMessage(WM_COMMAND, id);
    }
    return 0;
}
LRESULT MatepathPane::OnSize(UINT, WPARAM, LPARAM, BOOL& handled)
{
    Layout();
    handled = FALSE;
    return 0;
}
LRESULT MatepathPane::OnDpi(UINT message, WPARAM, LPARAM l, BOOL& handled)
{
    if (message == WM_DPICHANGED && !IsDocking())
    {
        auto* r = reinterpret_cast<RECT*>(l);
        SetWindowPos(nullptr, r, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    Layout();
    handled = FALSE;
    return 0;
}
LRESULT MatepathPane::OnClose(UINT, WPARAM, LPARAM, BOOL&)
{
    PostMessage(WM_MATEPATH_ACTION, 0, 0);
    return 0;
}
LRESULT MatepathPane::OnDestroy(UINT, WPARAM, LPARAM, BOOL& handled)
{
    if (::IsWindow(tooltips))
    {
        ::DestroyWindow(tooltips);
    }
    if (list)
    {
        ListView_DeleteAllItems(list);
        DirList_Destroy(list);
    }
    handled = FALSE;
    return 0;
}

void MatepathPane::FollowActive()
{
    wchar_t path[32768]{};
    if (::SendMessageW(owner, NPPM_GETFULLCURRENTPATH, _countof(path), reinterpret_cast<LPARAM>(path)) && *path)
    {
        if (!visible)
        {
            Toggle();
        }
        Reveal(path);
    }
}
LRESULT MatepathPane::OnAction(UINT, WPARAM action, LPARAM, BOOL&)
{
    switch (action)
    {
    case 0:
        Toggle();
        break;
    case 1:
        SetSide(DockSide::Left);
        break;
    case 2:
        SetSide(DockSide::Right);
        break;
    case 3:
        SetSide(DockSide::Bottom);
        break;
    case 4:
        SetSide(IsDocking() ? DockSide::Floating : DockSide::Right);
        break;
    case 10:
        FollowActive();
        break;
    }
    return 0;
}
