#include "../PluginApi.h"
#include "PluginInterface.h"
#include "Blame.h"
#include "Resources.h"
#include "FileIO.h"
#include <commctrl.h>
#include <algorithm>
#include <ctime>
#include <mutex>
#include <optional>
#include <thread>

namespace {
HINSTANCE instance;
NppData host{};
HWND timerWindow, editor, popup, body, authorLabel, dateLabel, copyButton;
HFONT font;
HBRUSH background;
COLORREF back, fore;
bool enabled = true, pending = false, pendingDetails = false, showDetails = false, pinned = false;
std::atomic<unsigned> generation{0};
std::atomic<bool> busy{false};
std::thread worker;
ULONGLONG due = 0, hoverStart = 0;
UINT_PTR bufferId = 0;
std::filesystem::path path;
blame::Data data;
std::map<HWND, int> styles;
std::map<std::string, std::string> messages;
std::string annotation, currentHash, popupHash, failure;
LRESULT annotatedLine = -1;
struct Result { unsigned generation; blame::Data data; std::string hash, message, error; };
std::mutex resultMutex;
std::optional<Result> result;

LRESULT Host(UINT m, WPARAM w = 0, LPARAM l = 0) { return SendMessageW(host._nppHandle, m, w, l); }
LRESULT Sci(UINT m, WPARAM w = 0, LPARAM l = 0) { return editor ? SendMessageW(editor, m, w, l) : 0; }
std::wstring Text(UINT id) { wchar_t text[256]{}; LoadStringW(instance, id, text, _countof(text)); return text; }
int Scale(int value) { return MulDiv(value, editor ? GetDpiForWindow(editor) : 96, 96); }
void Hide() { if (popup) ShowWindow(popup, SW_HIDE); showDetails = pinned = false; hoverStart = 0; }
LRESULT CALLBACK HostProc(HWND window, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (m == WM_ACTIVATEAPP && !w) Hide();
    return DefSubclassProc(window, m, w, l);
}
void Clear() {
    Hide();
    if (IsWindow(editor) && annotatedLine >= 0) Sci(SCI_EOLANNOTATIONSETTEXT, annotatedLine, 0);
    annotatedLine = -1; annotation.clear(); currentHash.clear();
}
std::wstring Age(long long timestamp) {
    auto seconds = std::max(0LL, static_cast<long long>(std::time(nullptr)) - timestamp);
    UINT id = IDS_NOW;
    long long count = 0;
    if (seconds >= 31536000) { id = IDS_YEARS; count = seconds / 31536000; }
    else if (seconds >= 604800) { id = IDS_WEEKS; count = seconds / 604800; }
    else if (seconds >= 86400) { id = IDS_DAYS; count = seconds / 86400; }
    else if (seconds >= 3600) { id = IDS_HOURS; count = seconds / 3600; }
    else if (seconds >= 60) { id = IDS_MINUTES; count = seconds / 60; }
    wchar_t output[256]{};
    swprintf_s(output, Text(id).c_str(), count);
    return output;
}
RECT NoteRect() {
    RECT rect{};
    if (!editor || annotatedLine < 0 || annotation.empty()) return rect;
    const auto end = Sci(SCI_GETLINEENDPOSITION, annotatedLine);
    rect.left = static_cast<LONG>(Sci(SCI_POINTXFROMPOSITION, 0, end) + Sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>(" ")));
    rect.top = static_cast<LONG>(Sci(SCI_POINTYFROMPOSITION, 0, end));
    // Extended annotation fonts are realized at paint time; the mirrored default font is already usable here.
    rect.right = rect.left + static_cast<LONG>(Sci(SCI_TEXTWIDTH, STYLE_DEFAULT, reinterpret_cast<LPARAM>(annotation.c_str())));
    rect.bottom = rect.top + static_cast<LONG>(Sci(SCI_TEXTHEIGHT, annotatedLine));
    MapWindowPoints(editor, nullptr, reinterpret_cast<POINT*>(&rect), 2);
    RECT client{}; GetClientRect(editor, &client);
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
        label = "        " + files::ToUtf8(hash.find_first_not_of('0') == hash.npos ? Text(IDS_UNCOMMITTED) :
            L"git  " + files::FromUtf8(c.author) + L", " + Age(c.time));
    }
    if (line != annotatedLine || label != annotation) {
        Clear(); annotatedLine = line; annotation = std::move(label); currentHash = std::move(hash);
        if (!annotation.empty()) {
            if (!styles.contains(editor)) styles[editor] = static_cast<int>(Sci(SCI_ALLOCATEEXTENDEDSTYLES, 1));
            const int style = styles.at(editor);
            char face[128]{}; Sci(SCI_STYLEGETFONT, STYLE_DEFAULT, reinterpret_cast<LPARAM>(face));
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
    ++generation; pending = enabled && !path.empty() && IsWindow(editor);
    pendingDetails = false; due = GetTickCount64() + 600; data = {}; messages.clear(); failure.clear(); Clear();
}
void Attach() {
    Clear();
    bufferId = Host(NPPM_GETCURRENTBUFFERID);
    editor = reinterpret_cast<HWND>(Host(MPM_GETEDITORWINDOW));
    auto length = std::max<LRESULT>(0, Host(MPM_GETBUFFERFILEPATH, bufferId));
    std::wstring name(length + 1, L'\0');
    if (length) Host(MPM_GETBUFFERFILEPATH, bufferId, reinterpret_cast<LPARAM>(name.data()));
    name.resize(length); path = name;
    Schedule();
}
void CopyHash() {
    if (popupHash.empty() || !OpenClipboard(popup)) return;
    const auto text = files::FromUtf8(popupHash);
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (text.size() + 1) * sizeof(wchar_t));
    if (memory) {
        if (void* bytes = GlobalLock(memory)) {
            memcpy(bytes, text.c_str(), (text.size() + 1) * sizeof(wchar_t)); GlobalUnlock(memory);
            if (!EmptyClipboard() || !SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else GlobalFree(memory);
    }
    CloseClipboard();
}
LRESULT CALLBACK PopupProc(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    if (m == WM_COMMAND && reinterpret_cast<HWND>(l) == copyButton) { CopyHash(); return 0; }
    if (m == WM_CLOSE || (m == WM_KEYDOWN && w == VK_ESCAPE)) { Hide(); return 0; }
    if (m == WM_CTLCOLORSTATIC || m == WM_CTLCOLOREDIT) {
        auto dc = reinterpret_cast<HDC>(w); SetTextColor(dc, fore); SetBkColor(dc, back);
        return reinterpret_cast<LRESULT>(background);
    }
    if (m == WM_ERASEBKGND) { RECT r{}; GetClientRect(window, &r); FillRect(reinterpret_cast<HDC>(w), &r, background); return 1; }
    return DefWindowProcW(window, m, w, l);
}
void Show() {
    if (!showDetails || !messages.contains(currentHash) || !data.commits.contains(currentHash)) return;
    const auto& commit = data.commits.at(currentHash);
    if (!popup) {
        popup = CreateWindowExW(WS_EX_TOOLWINDOW, L"MultiPad4.GitBlame.Popup", L"Git Blame", WS_POPUP | WS_BORDER,
            0, 0, 0, 0, host._nppHandle, nullptr, instance, nullptr);
        authorLabel = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
            0, 0, 0, 0, popup, nullptr, instance, nullptr);
        body = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
            0, 0, 0, 0, popup, nullptr, instance, nullptr);
        dateLabel = CreateWindowW(L"STATIC", L"", WS_CHILD | WS_VISIBLE | SS_LEFTNOWORDWRAP,
            0, 0, 0, 0, popup, nullptr, instance, nullptr);
        copyButton = CreateWindowW(L"BUTTON", Text(IDS_COPY).c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            0, 0, 0, 0, popup, nullptr, instance, nullptr);
    }
    back = static_cast<COLORREF>(Sci(SCI_STYLEGETBACK, STYLE_DEFAULT));
    fore = static_cast<COLORREF>(Sci(SCI_STYLEGETFORE, STYLE_DEFAULT));
    if (background) DeleteObject(background);
    background = CreateSolidBrush(back);
    if (font) DeleteObject(font);
    font = CreateFontW(-Scale(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    for (HWND control : {body, authorLabel, dateLabel, copyButton}) SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(font), TRUE);
    SetWindowTextW(authorLabel, files::FromUtf8(commit.author + "  " + commit.mail).c_str());
    auto message = files::FromUtf8(messages.at(currentHash));
    std::wstring crlf;
    for (wchar_t c : message) { if (c == L'\n') crlf += L'\r'; if (c != L'\r') crlf += c; }
    while (!crlf.empty() && (crlf.back() == L'\r' || crlf.back() == L'\n')) crlf.pop_back();
    SetWindowTextW(body, crlf.c_str());
    std::tm date{}; const std::time_t time = commit.time; localtime_s(&date, &time);
    wchar_t formatted[64]{}; wcsftime(formatted, _countof(formatted), L"%Y-%m-%d", &date);
    SetWindowTextW(dateLabel, (std::wstring(formatted) + L"     " + files::FromUtf8(currentHash.substr(0, 8))).c_str());
    const auto note = NoteRect();
    MONITORINFO monitor{sizeof(monitor)}; GetMonitorInfoW(MonitorFromRect(&note, MONITOR_DEFAULTTONEAREST), &monitor);
    const int width = std::min<int>(Scale(560), monitor.rcWork.right - monitor.rcWork.left);
    HDC dc = GetDC(body);
    auto previousFont = SelectObject(dc, font);
    const auto margins = SendMessageW(body, EM_GETMARGINS, 0, 0);
    RECT measured{0, 0, width - Scale(24) - LOWORD(margins) - HIWORD(margins), 0};
    DrawTextW(dc, crlf.c_str(), static_cast<int>(crlf.size()), &measured,
        DT_CALCRECT | DT_WORDBREAK | DT_EXPANDTABS | DT_NOPREFIX | DT_EDITCONTROL);
    SelectObject(dc, previousFont); ReleaseDC(body, dc);
    const int maxHeight = std::min<int>(Scale(370), monitor.rcWork.bottom - monitor.rcWork.top);
    const int contentHeight = std::max<int>(Scale(24), measured.bottom - measured.top + Scale(8));
    const int height = std::min(maxHeight, contentHeight + Scale(94));
    int x = std::clamp<int>(note.left, monitor.rcWork.left, monitor.rcWork.right - width);
    int y = note.bottom;
    if (y + height > monitor.rcWork.bottom) y = note.top - height - Scale(6);
    y = std::clamp<int>(y, monitor.rcWork.top, monitor.rcWork.bottom - height);
    MoveWindow(authorLabel, Scale(12), Scale(10), width - Scale(24), Scale(26), TRUE);
    MoveWindow(body, Scale(12), Scale(44), width - Scale(24), height - Scale(94), TRUE);
    ShowScrollBar(body, SB_VERT, contentHeight > height - Scale(94));
    MoveWindow(dateLabel, Scale(12), height - Scale(34), width - Scale(135), Scale(24), TRUE);
    MoveWindow(copyButton, width - Scale(112), height - Scale(38), Scale(98), Scale(28), TRUE);
    SetWindowRgn(popup, CreateRoundRectRgn(0, 0, width, height, Scale(12), Scale(12)), FALSE);
    popupHash = currentHash;
    SetWindowPos(popup, HWND_TOP, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(popup, nullptr, TRUE);
}
void Details() {
    pinned = true;
    if (currentHash.empty() || currentHash.find_first_not_of('0') == currentHash.npos) {
        if (!failure.empty()) MessageBoxW(host._nppHandle, files::FromUtf8(failure).c_str(), Text(IDS_UNAVAILABLE).c_str(), MB_OK | MB_ICONINFORMATION);
        return;
    }
    showDetails = true;
    if (messages.contains(currentHash)) Show();
    else { pendingDetails = true; due = 0; }
}
void Launch() {
    if (busy || (!pending && !pendingDetails) || GetTickCount64() < due) return;
    if (worker.joinable()) worker.join();
    const unsigned expected = generation;
    const auto file = path;
    const auto hash = pendingDetails ? currentHash : std::string{};
    const auto encoding = static_cast<files::Encoding>(Host(MPM_GETBUFFERFILEENCODING, bufferId));
    std::string contents;
    if (hash.empty()) {
        const auto length = Sci(SCI_GETLENGTH);
        // shortcut: full snapshots are capped at 16 MiB; use incremental blame for larger documents.
        if (length > 16 * 1024 * 1024) { failure = "Git blame snapshot exceeds 16 MiB"; pending = false; return; }
        contents.resize(length + 1); Sci(SCI_GETTEXT, contents.size(), reinterpret_cast<LPARAM>(contents.data())); contents.resize(length);
    }
    pending = pendingDetails = false; busy = true;
    worker = std::thread([file, hash, contents = std::move(contents), expected, encoding]() mutable {
        Result output{}; output.generation = expected; output.hash = hash;
        try {
            if (hash.empty()) output.data = blame::Load(file, {std::move(contents), encoding}, generation, expected);
            else output.message = blame::Git(file.parent_path(), {L"show", L"-s", L"--no-show-signature", L"--encoding=UTF-8", L"--format=%B", files::FromUtf8(hash), L"--"}, generation, expected);
        } catch (const std::exception& e) { output.error = e.what(); }
        { std::lock_guard lock(resultMutex); result = std::move(output); }
        busy = false;
    });
}
void Tick() {
    std::optional<Result> output;
    { std::lock_guard lock(resultMutex); output.swap(result); }
    if (output && output->generation == generation) {
        failure = output->error;
        if (output->hash.empty()) { data = std::move(output->data); Render(); }
        else if (output->error.empty()) { messages[output->hash] = std::move(output->message); Show(); }
    }
    Launch();
    if (annotation.empty()) { Hide(); return; }
    POINT point{}; GetCursorPos(&point);
    const RECT note = NoteRect(); RECT card{}; if (popup) GetWindowRect(popup, &card);
    if ((GetForegroundWindow() == host._nppHandle || GetForegroundWindow() == popup) && PtInRect(&note, point)) {
        if (!hoverStart) hoverStart = GetTickCount64();
        if (!showDetails && GetTickCount64() - hoverStart >= 450) { Details(); pinned = false; }
    } else if (!(popup && IsWindowVisible(popup) && PtInRect(&card, point))) {
        hoverStart = 0;
        if (!pinned && popup && IsWindowVisible(popup)) Hide();
    }
}
LRESULT CALLBACK TimerProc(HWND window, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_TIMER) { try { Tick(); } catch (const std::exception& e) { failure = e.what(); } return 0; }
    return DefWindowProcW(window, m, w, l);
}
void Toggle();
void Refresh() { Attach(); due = 0; }
FuncItem commands[]{{{}, Toggle, 0, true}, {{}, Details}, {{}, Refresh}};
void Toggle() {
    enabled = !enabled;
    Host(NPPM_SETMENUITEMCHECK, commands[0]._cmdID, enabled);
    if (enabled) { SetTimer(timerWindow, 1, 100, nullptr); Attach(); }
    else { Schedule(); KillTimer(timerWindow, 1); }
}
void Stop() {
    enabled = false; ++generation;
    KillTimer(timerWindow, 1); Clear();
    RemoveWindowSubclass(host._nppHandle, HostProc, reinterpret_cast<UINT_PTR>(instance));
    if (worker.joinable()) worker.join();
    if (popup) DestroyWindow(popup); popup = nullptr;
    if (timerWindow) DestroyWindow(timerWindow); timerWindow = nullptr;
    if (font) DeleteObject(font); font = nullptr;
    if (background) DeleteObject(background); background = nullptr;
    UnregisterClassW(L"MultiPad4.GitBlame.Popup", instance);
    UnregisterClassW(L"MultiPad4.GitBlame.Timer", instance);
}
}
BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) { instance = module; DisableThreadLibraryCalls(module); } return TRUE;
}
extern "C" __declspec(dllexport) BOOL isUnicode() { return TRUE; }
extern "C" __declspec(dllexport) const wchar_t* getName() { return L"GitBlame"; }
extern "C" __declspec(dllexport) FuncItem* getFuncsArray(int* count) {
    for (int i = 0; i < 3; ++i) wcscpy_s(commands[i]._itemName, Text(IDS_TOGGLE + i).c_str());
    *count = 3; return commands;
}
extern "C" __declspec(dllexport) void setInfo(NppData value) {
    host = value;
    SetWindowSubclass(host._nppHandle, HostProc, reinterpret_cast<UINT_PTR>(instance), 0);
    WNDCLASSW cls{}; cls.hInstance = instance; cls.lpfnWndProc = TimerProc; cls.lpszClassName = L"MultiPad4.GitBlame.Timer";
    RegisterClassW(&cls); timerWindow = CreateWindowW(cls.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
    cls.lpfnWndProc = PopupProc; cls.lpszClassName = L"MultiPad4.GitBlame.Popup"; cls.style = CS_DROPSHADOW;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW); RegisterClassW(&cls);
}
extern "C" __declspec(dllexport) LRESULT messageProc(UINT, WPARAM, LPARAM) { return TRUE; }
extern "C" __declspec(dllexport) BOOL multipadCommandEnabled(UINT id) { return id == static_cast<UINT>(commands[0]._cmdID) || (enabled && editor && !path.empty()); }
extern "C" __declspec(dllexport) void multipadCustomizeMenu(HMENU menu) { CheckMenuItem(menu, commands[0]._cmdID, MF_BYCOMMAND | (enabled ? MF_CHECKED : MF_UNCHECKED)); }
extern "C" __declspec(dllexport) BOOL multipadPreTranslateMessage(MSG* m) {
    if (m->message == WM_KEYDOWN && m->wParam == VK_ESCAPE) Hide();
    if (m->hwnd == editor && m->message == WM_LBUTTONDOWN) {
        POINT point{static_cast<short>(LOWORD(m->lParam)), static_cast<short>(HIWORD(m->lParam))};
        ClientToScreen(editor, &point); const RECT note = NoteRect();
        if (PtInRect(&note, point)) { Details(); return TRUE; }
        Hide();
    }
    return FALSE;
}
extern "C" __declspec(dllexport) BOOL multipadHandleEditorNotification(const SCNotification* n) {
    if (!enabled || n->nmhdr.hwndFrom != editor) return FALSE;
    try {
        if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_BEFOREINSERT | SC_MOD_BEFOREDELETE))) Clear();
        else if (n->nmhdr.code == SCN_MODIFIED && (n->modificationType & (SC_MOD_INSERTTEXT | SC_MOD_DELETETEXT))) Schedule();
        else if (n->nmhdr.code == SCN_UPDATEUI) {
            if (popup && IsWindowVisible(popup) && (n->updated & (SC_UPDATE_V_SCROLL | SC_UPDATE_H_SCROLL))) Hide();
            Render();
        }
        else if (n->nmhdr.code == SCN_ZOOM) { annotation.clear(); Render(); }
    } catch (const std::exception& e) { failure = e.what(); }
    return FALSE;
}
extern "C" __declspec(dllexport) void beNotified(SCNotification* n) {
    try {
        switch (n->nmhdr.code) {
        case NPPN_SHUTDOWN: Stop(); break;
        case NPPN_READY: if (enabled) { SetTimer(timerWindow, 1, 100, nullptr); Attach(); } break;
        case NPPN_BUFFERACTIVATED:
        case NPPN_FILEOPENED: if (enabled) Attach(); break;
        case NPPN_FILESAVED: if (enabled && n->nmhdr.idFrom == bufferId) Attach(); break;
        case NPPN_FILEBEFORECLOSE:
            styles.erase(reinterpret_cast<HWND>(Host(MPM_GETBUFFEREDITORWINDOW, n->nmhdr.idFrom)));
            if (n->nmhdr.idFrom == bufferId) { Schedule(); pending = false; editor = nullptr; path.clear(); }
            break;
        }
    } catch (const std::exception& e) { failure = e.what(); }
}
