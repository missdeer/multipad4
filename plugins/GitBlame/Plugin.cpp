#include "../PluginApi.h"
#include "PluginInterface.h"
#include "Blame.h"
#include "Resources.h"
#include "FileIO.h"
#include "SciLexer.h"
#include <commctrl.h>
#include <algorithm>
#include <ctime>
#include <mutex>
#include <optional>
#include <thread>

namespace {
HINSTANCE instance;
NppData host{};
HWND timerWindow, editor, popup, body;
HBRUSH background;
COLORREF back, fore;
bool enabled = true, pending = false, pendingDetails = false, pendingOpen = false, showDetails = false, pinned = false;
std::atomic<unsigned> generation{0};
std::atomic<bool> busy{false};
std::thread worker;
ULONGLONG due = 0, hoverStart = 0;
UINT_PTR bufferId = 0;
std::filesystem::path path;
blame::Data data;
std::map<HWND, int> styles;
std::map<std::string, blame::Details> messages;
std::string annotation, currentHash, popupHash, failure;
LRESULT annotatedLine = -1;
struct Result {
    unsigned generation;
    blame::Data data;
    blame::Details details;
    std::string hash, patch, error;
    bool open = false;
};
std::mutex resultMutex;
std::optional<Result> result;

LRESULT Host(UINT m, WPARAM w = 0, LPARAM l = 0) {
    return SendMessageW(host._nppHandle, m, w, l);
}
LRESULT Sci(UINT m, WPARAM w = 0, LPARAM l = 0) {
    return editor ? SendMessageW(editor, m, w, l) : 0;
}
std::wstring Text(UINT id) {
    wchar_t text[256]{};
    LoadStringW(instance, id, text, _countof(text));
    return text;
}
int Scale(int value) {
    return MulDiv(value, editor ? GetDpiForWindow(editor) : 96, 96);
}
void Hide() {
    if (popup) ShowWindow(popup, SW_HIDE);
    showDetails = pinned = false;
    hoverStart = 0;
}
LRESULT CALLBACK HostProc(HWND window, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_ACTIVATEAPP && !w) Hide();
    return DefSubclassProc(window, m, w, l);
}
void Clear() {
    Hide();
    if (IsWindow(editor) && annotatedLine >= 0) Sci(SCI_EOLANNOTATIONSETTEXT, annotatedLine, 0);
    annotatedLine = -1;
    annotation.clear();
    currentHash.clear();
}
std::wstring Date(long long timestamp) {
    std::tm date{};
    const std::time_t time = timestamp;
    if (localtime_s(&date, &time)) return {};
    SYSTEMTIME value{};
    value.wYear = static_cast<WORD>(date.tm_year + 1900);
    value.wMonth = static_cast<WORD>(date.tm_mon + 1);
    value.wDay = static_cast<WORD>(date.tm_mday);
    wchar_t formatted[128]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &value, nullptr, formatted, _countof(formatted), nullptr);
    return formatted;
}
LRESULT Card(UINT m, WPARAM w = 0, LPARAM l = 0) {
    return SendMessageW(body, m, w, l);
}
RECT NoteRect() {
    RECT rect{};
    if (!editor || annotatedLine < 0 || annotation.empty()) return rect;
    const auto end = Sci(SCI_GETLINEENDPOSITION, annotatedLine);
    rect.left = static_cast<LONG>(Sci(SCI_POINTXFROMPOSITION, 0, end) +
                                  Sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>(" ")));
    rect.top = static_cast<LONG>(Sci(SCI_POINTYFROMPOSITION, 0, end));
    // Extended annotation fonts are realized at paint time; the mirrored default font is already usable here.
    rect.right =
        rect.left + static_cast<LONG>(Sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>(annotation.c_str())));
    rect.bottom = rect.top + static_cast<LONG>(Sci(SCI_TEXTHEIGHT, annotatedLine));
    MapWindowPoints(editor, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    RECT client{};
    GetClientRect(editor, &client);
    MapWindowPoints(editor, nullptr, reinterpret_cast<POINT*>(&client), 2);
    IntersectRect(&rect, &rect, &client);
    return rect;
}
void Render() {
    if (!enabled || !IsWindow(editor)) return;
    const auto line = Sci(SCI_LINEFROMPOSITION, Sci(SCI_GETCURRENTPOS));
    std::string hash;
    if (line >= 0 && static_cast<size_t>(line) < data.lines.size()) hash = data.lines[line];
    std::string label;
    if (!hash.empty()) {
        const auto& c = data.commits.at(hash);
        label = "        " + files::ToUtf8(hash.find_first_not_of('0') == hash.npos
                                               ? Text(IDS_UNCOMMITTED)
                                               : files::FromUtf8(c.author) + L": " + Date(c.time) + L": " +
                                                     files::FromUtf8(c.summary));
    }
    if (line != annotatedLine || label != annotation) {
        Clear();
        annotatedLine = line;
        annotation = std::move(label);
        currentHash = std::move(hash);
        if (!annotation.empty()) {
            if (!styles.contains(editor)) styles[editor] = static_cast<int>(Sci(SCI_ALLOCATEEXTENDEDSTYLES, 1));
            const int style = styles.at(editor);
            char face[128]{};
            Sci(SCI_STYLEGETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(face));
            Sci(SCI_STYLESETFONT, style, reinterpret_cast<LPARAM>(face));
            Sci(SCI_STYLESETSIZEFRACTIONAL, style, Sci(SCI_STYLEGETSIZEFRACTIONAL, STYLE_DEFAULT));
            Sci(SCI_STYLESETFORE, style, RGB(120, 125, 180));
            Sci(SCI_STYLESETBACK, style, Sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
            Sci(SCI_EOLANNOTATIONSETSTYLEOFFSET, style);
            Sci(SCI_EOLANNOTATIONSETSTYLE, line, 0);
            Sci(SCI_EOLANNOTATIONSETVISIBLE, EOLANNOTATION_STANDARD);
            Sci(SCI_EOLANNOTATIONSETTEXT, line, reinterpret_cast<LPARAM>(annotation.c_str()));
        }
    }
}
void Schedule() {
    ++generation;
    pending = enabled && !path.empty() && IsWindow(editor);
    pendingDetails = pendingOpen = false;
    due = GetTickCount64() + 600;
    data = {};
    messages.clear();
    failure.clear();
    Clear();
}
void Attach() {
    Clear();
    bufferId = Host(NPPM_GETCURRENTBUFFERID);
    editor = reinterpret_cast<HWND>(Host(MPM_GETEDITORWINDOW));
    auto length = std::max<LRESULT>(0, Host(MPM_GETBUFFERFILEPATH, bufferId));
    std::wstring name(length + 1, L'\0');
    if (length) Host(MPM_GETBUFFERFILEPATH, bufferId, reinterpret_cast<LPARAM>(name.data()));
    name.resize(length);
    path = name;
    Schedule();
}
void CopyHash() {
    if (popupHash.empty() || !OpenClipboard(popup)) return;
    const auto text = files::FromUtf8(popupHash);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (memory) {
        if (void* bytes = GlobalLock(memory)) {
            memcpy(bytes, text.c_str(), (text.size() + 1) * sizeof(wchar_t));
            GlobalUnlock(memory);
            if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else
            GlobalFree(memory);
    }
    CloseClipboard();
}
void OpenCommit() {
    if (popupHash.empty()) return;
    pendingOpen = true;
    due = 0;
    pinned = true;
}
LRESULT CALLBACK PopupProc(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_NOTIFY) {
        const auto* n = reinterpret_cast<const SCNotification*>(l);
        if (n->nmhdr.hwndFrom == body && n->nmhdr.code == SCN_HOTSPOTCLICK) OpenCommit();
    }
    if (m == WM_CONTEXTMENU) {
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, Text(IDS_COPY).c_str());
        POINT point{};
        GetCursorPos(&point);
        if (TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, point.x, point.y, 0, window, nullptr) == 1)
            CopyHash();
        DestroyMenu(menu);
        return 0;
    }
    if (m == WM_CLOSE || (m == WM_KEYDOWN && w == VK_ESCAPE)) {
        Hide();
        return 0;
    }
    if (m == WM_ERASEBKGND) {
        RECT r{};
        GetClientRect(window, &r);
        FillRect(reinterpret_cast<HDC>(w), &r, background);
        return 1;
    }
    return DefWindowProcW(window, m, w, l);
}
void Show() {
    if (!showDetails || !messages.contains(currentHash) || !data.commits.contains(currentHash)) return;
    const auto& commit = data.commits.at(currentHash);
    const auto& details = messages.at(currentHash);
    if (!popup) {
        popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"MultiPad4.GitBlame.Popup", L"Git Blame", WS_POPUP | WS_BORDER, 0, 0,
                                0, 0, host._nppHandle, nullptr, instance, nullptr);
        body = CreateWindowExW(0, L"Scintilla", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 0, 0, 0, 0, popup, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
        Card(SCI_SETLEXER, SCLEX_CONTAINER);
        Card(SCI_SETCODEPAGE, SC_CP_UTF8);
        for (int i = 0; i < 5; ++i)
            Card(SCI_SETMARGINWIDTHN, i, 0);
        Card(SCI_SETMARGINLEFT, 0, Scale(8));
        Card(SCI_SETMARGINRIGHT, 0, Scale(8));
        Card(SCI_SETWRAPMODE, SC_WRAP_WORD);
        Card(SCI_SETHSCROLLBAR, FALSE);
        Card(SCI_SETSCROLLWIDTH, 1);
        Card(SCI_SETSCROLLWIDTHTRACKING, FALSE);
        Card(SCI_SETUNDOCOLLECTION, FALSE);
        Card(SCI_SETCARETWIDTH, 0);
        Card(SCI_USEPOPUP, SC_POPUP_NEVER);
        Card(SCI_MARKERDEFINE, 0, SC_MARK_UNDERLINE);
        Card(SCI_SETTABWIDTH, 10);
    }
    back = static_cast<COLORREF>(Sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
    fore = static_cast<COLORREF>(Sci(SCI_STYLEGETFORE, STYLE_DEFAULT));
    if (background) DeleteObject(background);
    background = CreateSolidBrush(back);
    char face[128]{};
    Sci(SCI_STYLEGETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(face));
    Card(SCI_STYLESETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(face));
    Card(SCI_STYLESETSIZEFRACTIONAL, STYLE_DEFAULT, 900);
    Card(SCI_STYLESETFORE, STYLE_DEFAULT, fore);
    Card(SCI_STYLESETBACK, STYLE_DEFAULT, back);
    Card(SCI_STYLECLEARALL);
    const COLORREF link =
        GetRValue(back) + GetGValue(back) + GetBValue(back) < 384 ? RGB(110, 185, 255) : RGB(0, 102, 204);
    Card(SCI_STYLESETFORE, 1, link);
    Card(SCI_STYLESETUNDERLINE, 1, TRUE);
    Card(SCI_STYLESETHOTSPOT, 1, TRUE);
    Card(SCI_STYLESETFORE, 2, link);
    Card(SCI_MARKERSETBACKTRANSLUCENT, 0, fore | 0xff000000);
    const std::string header = "commit " + currentHash.substr(0, 7) + " (";
    const std::string open = files::ToUtf8(Text(IDS_OPEN));
    std::string content =
        header + open + ")\nAuthor: " + commit.author + " " + commit.mail + "\nDate:   " + details.date + "\n\n";
    const auto firstRule = std::count(content.begin(), content.end(), '\n') - 1;
    content += details.message + "\n\n";
    const auto secondRule = std::count(content.begin(), content.end(), '\n') - 1;
    const auto statsStart = content.size();
    content += details.stats;
    Card(SCI_SETREADONLY, FALSE);
    Card(SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(content.c_str()));
    Card(SCI_STARTSTYLING, header.size());
    Card(SCI_SETSTYLING, open.size(), 1);
    Card(SCI_STARTSTYLING, statsStart);
    Card(SCI_SETSTYLING, details.stats.size(), 2);
    Card(SCI_MARKERDELETEALL, 0);
    Card(SCI_MARKERADD, firstRule, 0);
    Card(SCI_MARKERADD, secondRule, 0);
    Card(SCI_SETREADONLY, TRUE);
    Card(SCI_SETSAVEPOINT);
    Card(SCI_GOTOPOS, 0);
    const auto note = NoteRect();
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromRect(&note, MONITOR_DEFAULTTONEAREST), &monitor);
    const int width = std::min<int>(Scale(586), monitor.rcWork.right - monitor.rcWork.left);
    const int maxHeight = std::min<int>(Scale(504), monitor.rcWork.bottom - monitor.rcWork.top);
    // Lay out at the final width before measuring wrapped display lines.
    MoveWindow(body, 0, Scale(6), width - 2, maxHeight - Scale(12), TRUE);
    Card(SCI_SETVSCROLLBAR, TRUE);
    // EnsureVisible completes pending wrapping even while the popup is hidden.
    Card(SCI_ENSUREVISIBLE, Card(SCI_GETLINECOUNT) - 1);
    int rows = 0;
    const int lineHeight = static_cast<int>(Card(SCI_TEXTHEIGHT, 0));
    const auto lineCount = Card(SCI_GETLINECOUNT);
    for (LRESULT line = 0; line < lineCount && rows * lineHeight <= maxHeight; ++line)
        rows += static_cast<int>(Card(SCI_WRAPCOUNT, line));
    const int height = std::min(maxHeight, rows * lineHeight + Scale(14));
    Card(SCI_SETVSCROLLBAR, rows * lineHeight > height - Scale(14));
    int x = std::clamp<int>(note.left, monitor.rcWork.left, monitor.rcWork.right - width);
    int y = note.bottom;
    if (y + height > monitor.rcWork.bottom) y = note.top - height - Scale(6);
    y = std::clamp<int>(y, monitor.rcWork.top, monitor.rcWork.bottom - height);
    MoveWindow(body, 0, Scale(6), width - 2, height - Scale(12), TRUE);
    SetWindowRgn(popup, CreateRoundRectRgn(0, 0, width, height, Scale(8), Scale(8)), FALSE);
    popupHash = currentHash;
    SetWindowPos(popup, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(popup, nullptr, TRUE);
}
void Details() {
    pinned = true;
    if (currentHash.empty() || currentHash.find_first_not_of('0') == currentHash.npos) {
        if (!failure.empty())
            MessageBoxW(host._nppHandle, files::FromUtf8(failure).c_str(), Text(IDS_UNAVAILABLE).c_str(),
                        MB_OK | MB_ICONINFORMATION);
        return;
    }
    showDetails = true;
    if (messages.contains(currentHash))
        Show();
    else {
        pendingDetails = true;
        due = 0;
    }
}
void Launch() {
    if (busy || (!pending && !pendingDetails && !pendingOpen) || GetTickCount64() < due) return;
    if (worker.joinable()) worker.join();
    const unsigned expected = generation;
    const auto file = path;
    const bool open = pendingOpen;
    const auto hash = open ? popupHash : pendingDetails ? currentHash : std::string{};
    const auto encoding = static_cast<files::Encoding>(Host(MPM_GETBUFFERFILEENCODING, bufferId));
    std::string contents;
    if (hash.empty()) {
        const auto length = Sci(SCI_GETLENGTH);
        // shortcut: full snapshots are capped at 16 MiB; use incremental blame for larger documents.
        if (length > 16 * 1024 * 1024) {
            failure = "Git blame snapshot exceeds 16 MiB";
            pending = false;
            return;
        }
        contents.resize(length + 1);
        Sci(SCI_GETTEXT, contents.size(), reinterpret_cast<LPARAM>(contents.data()));
        contents.resize(length);
    }
    pending = pendingDetails = pendingOpen = false;
    busy = true;
    worker = std::thread([file, hash, contents = std::move(contents), expected, encoding, open]() mutable {
        Result output{};
        output.generation = expected;
        output.hash = hash;
        output.open = open;
        try {
            if (hash.empty())
                output.data = blame::Load(file, {std::move(contents), encoding}, generation, expected);
            else if (open)
                output.patch = blame::Git(file.parent_path(),
                                          {L"show", L"--no-ext-diff", L"--no-textconv", L"--no-color",
                                           L"--no-show-signature", L"--encoding=UTF-8", files::FromUtf8(hash), L"--"},
                                          generation, expected);
            else
                output.details = blame::LoadDetails(file.parent_path(), hash, generation, expected);
        } catch (const std::exception& e) {
            output.error = e.what();
        }
        {
            std::lock_guard lock(resultMutex);
            result = std::move(output);
        }
        busy = false;
    });
}
void Tick() {
    std::optional<Result> output;
    {
        std::lock_guard lock(resultMutex);
        output.swap(result);
    }
    if (output && output->generation == generation) {
        failure = output->error;
        if (output->hash.empty()) {
            data = std::move(output->data);
            Render();
        } else if (output->error.empty() && output->open) {
            const auto previous = Host(NPPM_GETCURRENTBUFFERID);
            Hide();
            if (Host(NPPM_MENUCOMMAND, 0, 41001) && Host(NPPM_GETCURRENTBUFFERID) != previous) {
                const auto target = reinterpret_cast<HWND>(Host(MPM_GETEDITORWINDOW));
                if (!target || SendMessageW(target, SCI_GETLENGTH, 0, 0)) return;
                const auto title = L"commit " + files::FromUtf8(output->hash.substr(0, 7));
                Host(NPPM_SETUNTITLEDNAME, Host(NPPM_GETCURRENTBUFFERID), reinterpret_cast<LPARAM>(title.c_str()));
                SendMessageW(target, SCI_SETTEXT, 0, reinterpret_cast<LPARAM>(output->patch.c_str()));
                SendMessageW(target, SCI_EMPTYUNDOBUFFER, 0, 0);
                SendMessageW(target, SCI_SETSAVEPOINT, 0, 0);
                SendMessageW(target, SCI_SETREADONLY, TRUE, 0);
            }
        } else if (output->error.empty()) {
            messages[output->hash] = std::move(output->details);
            Show();
        } else if (showDetails)
            MessageBoxW(host._nppHandle, files::FromUtf8(failure).c_str(), Text(IDS_UNAVAILABLE).c_str(),
                        MB_OK | MB_ICONINFORMATION);
    }
    Launch();
    if (annotation.empty()) {
        Hide();
        return;
    }
    POINT point{};
    GetCursorPos(&point);
    const RECT note = NoteRect();
    RECT card{};
    if (popup) GetWindowRect(popup, &card);
    if ((GetForegroundWindow() == host._nppHandle || GetForegroundWindow() == popup) && PtInRect(&note, point)) {
        if (!hoverStart) hoverStart = GetTickCount64();
        if (!showDetails && GetTickCount64() - hoverStart >= 450) {
            Details();
            pinned = false;
        }
    } else if (!(popup && IsWindowVisible(popup) && PtInRect(&card, point))) {
        hoverStart = 0;
        if (!pinned && popup && IsWindowVisible(popup)) Hide();
    }
}
LRESULT CALLBACK TimerProc(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) {
        try {
            Tick();
        } catch (const std::exception& e) {
            failure = e.what();
        }
        return 0;
    }
    return DefWindowProcW(window, m, w, l);
}
void Toggle();
void Refresh() {
    Attach();
    due = 0;
}
FuncItem commands[]{{{}, Toggle, 0, true}, {{}, Details}, {{}, Refresh}};
void Toggle() {
    enabled = !enabled;
    Host(NPPM_SETMENUITEMCHECK, commands[0]._cmdID, enabled);
    if (enabled) {
        SetTimer(timerWindow, 1, 100, nullptr);
        Attach();
    } else {
        Schedule();
        KillTimer(timerWindow, 1);
    }
}
void Stop() {
    enabled = false;
    ++generation;
    KillTimer(timerWindow, 1);
    Clear();
    RemoveWindowSubclass(host._nppHandle, HostProc, reinterpret_cast<UINT_PTR>(instance));
    if (worker.joinable()) worker.join();
    if (popup) DestroyWindow(popup);
    popup = nullptr;
    if (timerWindow) DestroyWindow(timerWindow);
    timerWindow = nullptr;
    if (background) DeleteObject(background);
    background = nullptr;
    UnregisterClassW(L"MultiPad4.GitBlame.Popup", instance);
    UnregisterClassW(L"MultiPad4.GitBlame.Timer", instance);
}
} // namespace
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        instance = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL isUnicode() {
    return TRUE;
}
extern "C" __declspec(dllexport) const wchar_t* getName() {
    return L"GitBlame";
}
extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* count) {
    for (int i = 0; i < 3; ++i)
        wcscpy_s(commands[i]._itemName, Text(IDS_TOGGLE + i).c_str());
    *count = 3;
    return commands;
}
extern "C" __declspec(dllexport) void setInfo(NppData value) {
    host = value;
    SetWindowSubclass(host._nppHandle, HostProc, reinterpret_cast<UINT_PTR>(instance), 0);
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = TimerProc;
    cls.lpszClassName = L"MultiPad4.GitBlame.Timer";
    RegisterClassW(&cls);
    timerWindow = CreateWindowW(cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    cls.lpfnWndProc = PopupProc;
    cls.lpszClassName = L"MultiPad4.GitBlame.Popup";
    cls.style = CS_DROPSHADOW;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&cls);
}
extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) {
    return TRUE;
}
extern "C" __declspec(dllexport) BOOL multipadCommandEnabled(UINT id) {
    return id == static_cast<UINT>(commands[0]._cmdID) || (enabled && editor && !path.empty());
}
extern "C" __declspec(dllexport) void multipadCustomizeMenu(HMENU menu) {
    CheckMenuItem(menu, commands[0]._cmdID, MF_BYCOMMAND | (enabled ? MF_CHECKED : MF_UNCHECKED));
}
extern "C" __declspec(dllexport) BOOL multipadPreTranslateMessage(MSG* m) {
    if (m->message == WM_KEYDOWN && m->wParam == VK_ESCAPE) Hide();
    if (m->hwnd == body && m->message == WM_KEYDOWN && m->wParam == VK_RETURN) {
        OpenCommit();
        return TRUE;
    }
    if (m->hwnd == editor && m->message == WM_LBUTTONDOWN) {
        POINT point{static_cast<short>(LOWORD(m->lParam)), static_cast<short>(HIWORD(m->lParam))};
        ClientToScreen(editor, &point);
        const RECT note = NoteRect();
        if (PtInRect(&note, point)) {
            Details();
            return TRUE;
        }
        Hide();
    }
    return FALSE;
}
extern "C" __declspec(dllexport) BOOL multipadHandleEditorNotification(const SCNotification* n) {
    if (!enabled || n->nmhdr.hwndFrom != editor) return FALSE;
    try {
        if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE)))
            Clear();
        else if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT)))
            Schedule();
        else if (n->nmhdr.code == SCN_UPDATEUI) {
            if (popup && IsWindowVisible(popup) && (n->updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_H_SCROLL))) Hide();
            Render();
        } else if (n->nmhdr.code == SCN_ZOOM) {
            annotation.clear();
            Render();
        }
    } catch (const std::exception& e) {
        failure = e.what();
    }
    return FALSE;
}
extern "C" __declspec(dllexport) void beNotified(SCNotification* n) {
    try {
        switch (n->nmhdr.code) {
        case NPPN_SHUTDOWN:
            Stop();
            break;
        case NPPN_READY:
            if (enabled) {
                SetTimer(timerWindow, 1, 100, nullptr);
                Attach();
            }
            break;
        case NPPN_BUFFERACTIVATED:
        case NPPN_FILEOPENED:
            if (enabled) Attach();
            break;
        case NPPN_FILESAVED:
            if (enabled && n->nmhdr.idFrom == bufferId) Attach();
            break;
        case NPPN_FILEBEFORECLOSE:
            styles.erase(reinterpret_cast<HWND>(Host(MPM_GETBUFFEREDITORWINDOW, n->nmhdr.idFrom)));
            if (n->nmhdr.idFrom == bufferId) {
                Schedule();
                pending = false;
                editor = nullptr;
                path.clear();
            }
            break;
        }
    } catch (const std::exception& e) {
        failure = e.what();
    }
}
