#include "UiText.h"
// Notepad++ FindReplaceDlg interaction adapted to MDI document contexts.
// Layout provenance and licensing: THIRD_PARTY.md.
#include "SearchDialog.h"
#include "MainFrame.h"
#include "EditSelection.h"
#include <shlobj.h>
#include <shlwapi.h>
#include <chrono>
#include <cstddef>
#include <cstring>
#include "ScintillaBatch.h"
namespace
{
constexpr UINT ContinueOrdinarySearch = WM_APP + 0x210;
constexpr int CollapsedHeight = 153;
std::wstring Field(HWND window, int id)
{
    HWND control = GetDlgItem(window, id);
    int length = GetWindowTextLengthW(control);
    std::wstring value(static_cast<size_t>(length) + 1, L'\0');
    value.resize(GetWindowTextW(control, value.data(), length + 1));
    return value;
}
void Remember(std::vector<std::wstring>& history, const std::wstring& value)
{
    if (value.empty())
    {
        return;
    }
    std::erase(history, value);
    history.insert(history.begin(), value);
    if (history.size() > 32)
    {
        history.resize(32);
    }
}
void Fill(HWND window, int id, const std::vector<std::wstring>& history, const std::wstring& value)
{
    for (const auto& item : history)
    {
        SendDlgItemMessageW(window, id, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
    }
    SetDlgItemTextW(window, id, value.c_str());
}
struct UseSearch
{
    EditorDocument& document;
    SearchState original;
    UseSearch(EditorDocument& d, const SearchState& state) : document(d), original(d.search)
    {
        d.search = state;
    }
    ~UseSearch()
    {
        document.search = std::move(original);
    }
};
void CaptureDocumentSlice(const EditorDocument& document, std::string& buffer, size_t& offset, size_t& length,
                          size_t sliceBytes)
{
    const size_t slice = (std::min)(sliceBytes, length - offset);
    const size_t oldSize = buffer.size();
    buffer.resize(oldSize + slice + 1);
    Sci_TextRangeFull range{{static_cast<Sci_Position>(offset), static_cast<Sci_Position>(offset + slice)},
                            buffer.data() + oldSize};
    const auto copied = static_cast<size_t>(document.Send(SCI_GETTEXTRANGEFULL, 0, reinterpret_cast<LPARAM>(&range)));
    const size_t actual = (std::min)(copied, slice);
    buffer.resize(oldSize + actual);
    offset += actual;
    if (actual == 0 && offset < length)
    {
        length = offset;
    }
}
bool IsProcessStagingFile(const std::filesystem::path& path)
{
    const auto name = path.filename().native();
    const auto pid = std::to_wstring(GetCurrentProcessId());
    auto matches = [&](std::wstring_view prefix, std::wstring_view suffix)
    {
        if (!name.ends_with(suffix))
        {
            return false;
        }
        const auto pos = name.rfind(prefix);
        if (pos == std::wstring::npos || pos == 0)
        {
            return false;
        }
        const auto digits =
            std::wstring_view(name).substr(pos + prefix.size(), name.size() - pos - prefix.size() - suffix.size());
        return !digits.empty() && std::all_of(digits.begin(), digits.end(),
                                              [](wchar_t ch)
                                              {
                                                  return ch >= L'0' && ch <= L'9';
                                              });
    };
    return matches(L".multipad4-" + pid + L"-", L".tmp") || matches(L".multipad4-rollback-" + pid + L"-", L".bak");
}
} // namespace
struct SearchDialog::FileWakeup
{
    std::mutex mutex;
    HWND hwnd = nullptr;
    UINT message = 0;
    unsigned long long generation = 0;
    bool armed = false;
    bool alive = true;
    std::atomic<bool> pending{false};

    void Arm(HWND window, UINT notifyMessage, unsigned long long currentGeneration) noexcept
    {
        std::lock_guard guard(mutex);
        if (!alive)
        {
            return;
        }
        hwnd = window;
        message = notifyMessage;
        generation = currentGeneration;
        armed = true;
        if (hwnd && ::IsWindow(hwnd) && ::PostMessageW(hwnd, message, static_cast<WPARAM>(generation), 0))
        {
            pending.store(true, std::memory_order_seq_cst);
        }
        else
        {
            pending.store(false, std::memory_order_seq_cst);
        }
    }
    void Invalidate() noexcept
    {
        std::lock_guard guard(mutex);
        alive = false;
        armed = false;
        hwnd = nullptr;
        pending.store(false, std::memory_order_seq_cst);
    }
    void ResetCoalescing() noexcept
    {
        std::lock_guard guard(mutex);
        pending.store(false, std::memory_order_seq_cst);
    }
    void Notify() noexcept
    {
        if (pending.load(std::memory_order_seq_cst))
        {
            return;
        }
        std::lock_guard guard(mutex);
        if (!alive || !armed || pending.load(std::memory_order_relaxed))
        {
            return;
        }
        if (hwnd && ::IsWindow(hwnd) && ::PostMessageW(hwnd, message, static_cast<WPARAM>(generation), 0))
        {
            pending.store(true, std::memory_order_seq_cst);
        }
    }
};
SearchDialog::~SearchDialog()
{
    if (fileWakeup)
    {
        fileWakeup->Invalidate();
        fileWakeup.reset();
    }
    if (replaceWalk)
    {
        replaceWalk->cancel.store(true);
        try
        {
            if (replaceWalk->task.Valid())
            {
                replaceWalk->task.Get();
            }
        }
        catch (...)
        {
        }
    }
    for (const auto& task : replaceTasks)
    {
        if (!task)
        {
            continue;
        }
        task->cancel.store(true);
        try
        {
            if (task->task.Valid())
            {
                task->task.Get();
            }
        }
        catch (...)
        {
        }
    }
}
BOOL SearchDialog::PreTranslateMessage(MSG* message)
{
    if (!hwnd || (message->hwnd != hwnd && !IsChild(hwnd, message->hwnd)))
    {
        return FALSE;
    }
    if (accelerators && TranslateAcceleratorW(hwnd, accelerators, message))
    {
        return TRUE;
    }
    return IsDialogMessageW(hwnd, message);
}
void SearchDialog::Open(MainFrame& frame, EditorDocument& target, bool replace)
{
    if (hwnd && document == &target)
    {
        SetPage(replace ? 1 : 0);
        SetDlgItemTextW(hwnd, IDC_FINDTEXT, target.search.findText.c_str());
    }
    else
    {
        Close();
        owner = &frame;
        document = &target;
        replacing = replace;
        page = replace ? 1 : 0;
        accelerators = LoadAcceleratorsW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDR_ACCFINDREPLACE));
        hwnd = CreateDialogParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_SEARCH), frame.m_hWnd, Procedure,
                                  reinterpret_cast<LPARAM>(this));
    }
    if (hwnd)
    {
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        SetFocus(GetDlgItem(hwnd, IDC_FINDTEXT));
    }
}
void SearchDialog::Close()
{
    if (hwnd && IsWindow(hwnd))
    {
        if (ordinaryTask)
        {
            FinishSearch(true);
        }
        if (fileRunning)
        {
            FinishFiles(true);
        }
        if (document && owner &&
            std::any_of(owner->documents.begin(), owner->documents.end(),
                        [&](const auto& d)
                        {
                            return d.get() == document;
                        }))
        {
            ReadFields();
        }
        if (owner)
        {
            owner->settings.WriteString(L"Search", L"TransparentAlways", transparentAlways ? L"1" : L"0");
            owner->settings.WriteString(L"Search", L"Opacity", std::to_wstring(opacity));
        }
        GetWindowRect(hwnd, &savedPosition);
        hasSavedPosition = true;
        DestroyWindow(hwnd);
    }
    hwnd = nullptr;
    document = nullptr;
}
void SearchDialog::SyncDocument()
{
    if (!hwnd || !owner)
    {
        return;
    }
    auto* target = owner->Active();
    if (!target || target == document)
    {
        return;
    }
    // The controls hold the ongoing query; changing tabs must not reload an
    // older query or keep searching the editor from which the dialog opened.
    ReadFields();
    document = target;
    ReadFields();
    document->search.lastMatchStart = document->search.lastMatchEnd = -1;
}
bool SearchDialog::ReadFields()
{
    if (!hwnd || !document)
    {
        return false;
    }
    auto& s = document->search;
    const auto text = Field(hwnd, IDC_FINDTEXT);
    const int flags = (IsDlgButtonChecked(hwnd, IDC_FINDCASE) == BST_CHECKED ? SCFIND_MATCHCASE : 0) |
                      (IsDlgButtonChecked(hwnd, IDC_FINDWORD) == BST_CHECKED ? SCFIND_WHOLEWORD : 0);
    bool regex = IsDlgButtonChecked(hwnd, IDC_SEARCH_REGEX) == BST_CHECKED;
    bool extended = IsDlgButtonChecked(hwnd, IDC_SEARCH_EXTENDED) == BST_CHECKED;
    bool dot = IsDlgButtonChecked(hwnd, IDC_FIND_DOTALL) == BST_CHECKED;
    if (s.findText != text || s.flags != flags || s.regex != regex || s.transformBackslashes != extended ||
        s.dotMatchesNewline != dot)
    {
        s.lastMatchStart = s.lastMatchEnd = -1;
    }
    s.findText = text;
    s.replaceText = Field(hwnd, IDC_REPLACETEXT);
    s.flags = flags;
    s.regex = regex;
    s.wildcard = false;
    s.transformBackslashes = extended;
    s.dotMatchesNewline = dot;
    s.useBoostRegex = regex;
    s.wrap = IsDlgButtonChecked(hwnd, IDC_SEARCH_WRAP) == BST_CHECKED;
    s.closeAfterAction = s.closeAfterFind = s.closeAfterReplace = false;
    s.transparent = IsDlgButtonChecked(hwnd, IDC_SEARCH_TRANSPARENT) == BST_CHECKED;
    s.bookmarkMatches = IsDlgButtonChecked(hwnd, IDC_FINDALLBOOKMARK) == BST_CHECKED;
    Remember(s.findHistory, s.findText);
    Remember(s.replaceHistory, s.replaceText);
    return !s.findText.empty();
}
bool SearchDialog::Chinese() const
{
    return PRIMARYLANGID(GetThreadUILanguage()) == LANG_CHINESE;
}
void SearchDialog::Localize()
{
    if (!Chinese())
    {
        return;
    }
    const std::pair<int, const wchar_t*> labels[] = {
        {IDC_SEARCH_FIND_LABEL, UiText(IDS_UI_FIND_WHAT)},
        {IDC_SEARCH_REPLACE_LABEL, UiText(IDS_UI_REP_LACE_WITH)},
        {IDC_SEARCH_FILTER_LABEL, UiText(IDS_UI_FILE_FILTER_S)},
        {IDC_SEARCH_DIRECTORY_LABEL, UiText(IDS_UI_DIR_ECTORY)},
        {IDC_FINDWORD, UiText(IDS_UI_MATCH_WHOLE_WORD)},
        {IDC_FINDCASE, UiText(IDS_UI_MATCH_CASE)},
        {IDC_SEARCH_RECURSIVE, UiText(IDS_UI_INCLUDE_SUBFOLDE_RS)},
        {IDC_SEARCH_HIDDEN, UiText(IDS_UI_INCLUDE_HIDDEN_FOLDERS)},
        {IDC_SEARCH_BACKWARDS, UiText(IDS_UI_SEARCH_BACKWARDS)},
        {IDC_SEARCH_WRAP, UiText(IDS_UI_WRA_P_AROUND)},
        {IDC_SEARCH_SELECTION, UiText(IDS_UI_IN_SELECT_ION)},
        {IDC_FINDALLBOOKMARK, UiText(IDS_UI_BOOKMARK_MATCHING_LINES)},
        {IDC_SEARCH_PURGE, UiText(IDS_UI_CLEAR_MARKS_BEFORE_EACH_SEARCH)},
        {IDC_SEARCH_MODE_GROUP, UiText(IDS_UI_SEARCH_MODE)},
        {IDC_SEARCH_NORMAL, UiText(IDS_UI_NORMAL)},
        {IDC_SEARCH_EXTENDED, UiText(IDS_UI_E_XTENDED_N_R_T_0_X)},
        {IDC_SEARCH_REGEX, UiText(IDS_UI_RE_GULAR_EXPRESSION)},
        {IDC_FIND_DOTALL, UiText(IDS_UI_MATCHES_NEWLINE)},
        {IDC_SEARCH_TRANSPARENT, UiText(IDS_UI_TRANSPARENC_Y)},
        {IDC_SEARCH_TRANSPARENT_LOST, UiText(IDS_UI_ON_LOSING_FOCUS)},
        {IDC_SEARCH_TRANSPARENT_ALWAYS, UiText(IDS_UI_ALWAYS)},
        {IDOK, UiText(IDS_UI_FIND_NEXT)},
        {IDC_FINDPREV, UiText(IDS_UI_FIND_PREVIOUS)},
        {IDC_SEARCH_COUNT, UiText(IDS_UI_COUNT)},
        {IDC_FINDALL, UiText(IDS_UI_FIND_ALL_IN_CURRENT_DOCUMENT)},
        {IDC_SEARCH_ALL_OPEN, UiText(IDS_UI_FIND_IN_ALL_OPEN_DOCUMENTS)},
        {IDC_REPLACE, UiText(IDS_UI_REPLACE)},
        {IDC_REPLACEALL, UiText(IDS_UI_REPLACE_ALL)},
        {IDC_SEARCH_REPLACE_OPEN, UiText(IDS_UI_REPLACE_IN_ALL_OPEN_DOCUMENTS)},
        {IDC_SEARCH_FILES, UiText(IDS_UI_FIND_ALL)},
        {IDC_SEARCH_REPLACE_FILES, UiText(IDS_UI_REPLACE_IN_FILES)},
        {IDC_SEARCH_MARK, UiText(IDS_UI_MARK_ALL)},
        {IDC_SEARCH_CLEAR_MARK, UiText(IDS_UI_CLEAR_ALL_MARKS)},
        {IDCANCEL, UiText(IDS_UI_CLOSE)}};
    for (const auto& [id, text] : labels)
    {
        SetDlgItemTextW(hwnd, id, text);
    }
}
void SearchDialog::Layout()
{
    if (!layoutWidth)
    {
        return;
    }
    RECT client{};
    GetClientRect(hwnd, &client);
    const int dx = client.right - layoutWidth;
    for (const auto& control : controls)
    {
        RECT r = control.rectangle;
        const int id = GetDlgCtrlID(control.control);
        if (control.right)
        {
            OffsetRect(&r, dx, 0);
        }
        if (control.stretch)
        {
            r.right += dx;
        }
        if (id == IDCANCEL && page == 2)
        {
            RECT units{298, 62, 389, 76};
            MapDialogRect(hwnd, &units);
            r = units;
            OffsetRect(&r, dx, 0);
        }
        if (id == IDC_SEARCH_STATUS && !expanded)
        {
            RECT units{8, 144, 388, 152};
            MapDialogRect(hwnd, &units);
            r = units;
            r.right += dx;
        }
        if (id == IDC_SEARCH_EXPAND && !expanded)
        {
            RECT units{393, 128, 409, 142};
            MapDialogRect(hwnd, &units);
            r = units;
            OffsetRect(&r, dx, 0);
        }
        SetWindowPos(control.control, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
    }
}
void SearchDialog::ResizeHeight()
{
    RECT client{}, rectangle{}, units{0, 0, 0, CollapsedHeight};
    GetClientRect(hwnd, &client);
    GetWindowRect(hwnd, &rectangle);
    MapDialogRect(hwnd, &units);
    const int height = expanded ? layoutHeight : units.bottom;
    SetWindowPos(hwnd, nullptr, 0, 0, rectangle.right - rectangle.left,
                 height + rectangle.bottom - rectangle.top - client.bottom, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
}
void SearchDialog::UpdateTransparency()
{
    const bool enabled = IsDlgButtonChecked(hwnd, IDC_SEARCH_TRANSPARENT) == BST_CHECKED;
    for (int id : {IDC_SEARCH_TRANSPARENT_LOST, IDC_SEARCH_TRANSPARENT_ALWAYS, IDC_SEARCH_OPACITY})
    {
        EnableWindow(GetDlgItem(hwnd, id), enabled);
    }
    LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (enabled)
    {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style | WS_EX_LAYERED);
        SetLayeredWindowAttributes(hwnd, 0, static_cast<BYTE>((active && !transparentAlways) ? 255 : opacity),
                                   LWA_ALPHA);
    }
    else if (style & WS_EX_LAYERED)
    {
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, style & ~WS_EX_LAYERED);
        RedrawWindow(hwnd, nullptr, nullptr, RDW_ERASE | RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
    }
}
void SearchDialog::WatchMappedTask()
{
    pendingIdentity = document->searchIdentity;
    SetTimer(hwnd, 2, 50, nullptr);
}
void SearchDialog::Status(const std::wstring& text)
{
    SetDlgItemTextW(hwnd, IDC_SEARCH_STATUS, text.c_str());
}
void SearchDialog::SetPage(int value)
{
    if (ordinaryTask)
    {
        FinishSearch(true);
    }
    if (fileRunning)
    {
        FinishFiles(true);
    }
    page = value;
    replacing = page == 1;
    TabCtrl_SetCurSel(GetDlgItem(hwnd, IDC_SEARCH_TABS), page);
    const wchar_t* names[] = {L"Find", L"Replace", L"Find in Files", L"Mark"};
    const wchar_t* chineseNames[] = {UiText(IDS_UI_FIND), UiText(IDS_UI_REPLACE), UiText(IDS_UI_FIND_IN_FILES),
                                     UiText(IDS_UI_MARK)};
    SetWindowTextW(hwnd, Chinese() ? chineseNames[page] : names[page]);
    auto show = [&](int id, bool visible)
    {
        ShowWindow(GetDlgItem(hwnd, id), visible ? SW_SHOW : SW_HIDE);
    };
    show(IDC_REPLACETEXT, page == 1 || page == 2);
    show(IDC_SEARCH_REPLACE_LABEL, page == 1 || page == 2);
    show(IDC_SEARCH_SWAP, page == 1 || page == 2);

    for (int id : {IDC_SEARCH_FILTER, IDC_SEARCH_FILTER_LABEL, IDC_SEARCH_DIRECTORY, IDC_SEARCH_DIRECTORY_LABEL,
                   IDC_SEARCH_RECURSIVE, IDC_SEARCH_HIDDEN, IDC_SEARCH_BROWSE, IDC_SEARCH_CURRENT_DIRECTORY,
                   IDC_SEARCH_FILTER_HELP, IDC_SEARCH_FILES, IDC_SEARCH_REPLACE_FILES})
    {
        show(id, page == 2);
    }
    for (int id : {IDOK, IDC_SEARCH_COUNT, IDC_FINDALL, IDC_SEARCH_ALL_OPEN})
    {
        show(id, page == 0);
    }
    show(IDOK, page == 0 || page == 1);
    show(IDC_FINDPREV, page == 0);
    for (int id : {IDC_REPLACE, IDC_REPLACEALL, IDC_SEARCH_REPLACE_OPEN})
    {
        show(id, page == 1);
    }
    for (int id : {IDC_SEARCH_MARK, IDC_SEARCH_CLEAR_MARK, IDC_FINDALLBOOKMARK, IDC_SEARCH_PURGE})
    {
        show(id, page == 3);
    }
    show(IDC_SEARCH_BACKWARDS, page < 2);
    show(IDC_SEARCH_WRAP, page < 2);
    show(IDC_SEARCH_SELECTION, page != 2);
    SendMessageW(hwnd, DM_SETDEFID, page == 2 ? IDC_SEARCH_FILES : page == 3 ? IDC_SEARCH_MARK : IDOK, 0);
    Status(L"");
    for (int id : {IDC_SEARCH_MODE_GROUP, IDC_SEARCH_NORMAL, IDC_SEARCH_EXTENDED, IDC_SEARCH_REGEX, IDC_REGEXPHELP,
                   IDC_FIND_DOTALL, IDC_SEARCH_TRANSPARENT, IDC_SEARCH_TRANSPARENT_GROUP, IDC_SEARCH_TRANSPARENT_LOST,
                   IDC_SEARCH_TRANSPARENT_ALWAYS, IDC_SEARCH_OPACITY})
    {
        show(id, expanded);
    }
    SetDlgItemTextW(hwnd, IDC_SEARCH_EXPAND, expanded ? L"⌃" : L"⌄");
    ResizeHeight();
}
void SearchDialog::Execute(int command)
{
    if (ordinaryTask)
    {
        Status(L"A search is running. Close to cancel.");
        return;
    }
    if (fileRunning)
    {
        if (command == IDC_SEARCH_FILES || command == IDC_SEARCH_REPLACE_FILES)
        {
            FinishFiles(true);
        }
        else
        {
            Status(L"A file search is running. Close to cancel.");
            return;
        }
    }
    // Resolve synchronously too: WM_MDIACTIVATE notifications are posted and
    // may still be queued when a button or accelerator invokes this command.
    SyncDocument();
    if (!document)
    {
        return;
    }
    if (command == IDC_SEARCH_CLEAR_MARK)
    {
        if (document->FastView())
        {
            document->fastView->StopWork();
            document->fastView->SetMarks(document->fastView->Model().Capture(), std::vector<large::SearchHit>{}, false);
        }
        document->Send(SCI_SETINDICATORCURRENT, 12);
        document->Send(SCI_INDICATORCLEARRANGE, 0, document->Send(SCI_GETLENGTH));
        if (IsDlgButtonChecked(hwnd, IDC_FINDALLBOOKMARK) == BST_CHECKED)
        {
            document->Send(SCI_MARKERDELETEALL, 0);
        }
        Status(L"Marks cleared.");
        return;
    }
    if (!ReadFields())
    {
        Status(L"Enter text to find.");
        return;
    }
    auto& target = *document;
    bool selection = IsDlgButtonChecked(hwnd, IDC_SEARCH_SELECTION) == BST_CHECKED;
    if (selection && RejectRectangularEdit(target.hwnd))
    {
        return;
    }
    if (command == IDC_SEARCH_FILES || command == IDC_SEARCH_REPLACE_FILES)
    {
        StartFiles(command == IDC_SEARCH_REPLACE_FILES);
        return;
    }
    if (target.FastView() && (command == IDC_SEARCH_COUNT || command == IDC_FINDALL || command == IDC_SEARCH_MARK))
    {
        auto* view = target.fastView.get();
        auto* targetDocument = &target;
        auto* frame = owner;
        const auto identity = target.searchIdentity;
        const auto dialog = hwnd;
        const bool mark = command == IDC_SEARCH_MARK;
        const bool purge = IsDlgButtonChecked(hwnd, IDC_SEARCH_PURGE) == BST_CHECKED;
        const bool bookmarks = target.search.bookmarkMatches;
        if (command == IDC_FINDALL)
        {
            owner->searchResults.Begin(target.search.findText);
        }
        const auto resultGeneration = frame->searchResults.generation;
        view->StartEnumerate(target.MappedSearchOptions(), selection,
                             [view, targetDocument, frame, identity, dialog, command, mark, purge, bookmarks,
                              resultGeneration](const auto& snapshot, const auto& hits)
                             {
                                 if (!std::any_of(frame->documents.begin(), frame->documents.end(),
                                                  [&](const auto& d)
                                                  {
                                                      return d.get() == targetDocument && d->searchIdentity == identity;
                                                  }))
                                 {
                                     return;
                                 }
                                 if (mark)
                                 {
                                     view->SetMarks(snapshot, hits, bookmarks, purge);
                                 }
                                 if (command == IDC_FINDALL && frame->searchResults.generation == resultGeneration)
                                 {
                                     frame->searchResults.AddMapped(*targetDocument, snapshot, hits);
                                     frame->searchResults.Finish(hits->Count(), hits->Count() ? 1 : 0);
                                 }
                                 if (frame->searchDialog.hwnd == dialog &&
                                     frame->searchDialog.document == targetDocument && IsWindow(dialog))
                                 {
                                     SetDlgItemTextW(dialog, IDC_SEARCH_STATUS,
                                                     (std::to_wstring(hits->Count()) + L" matches.").c_str());
                                 }
                                 frame->Refresh();
                             },
                             command != IDC_SEARCH_COUNT, command == IDC_FINDALL);
        WatchMappedTask();
        Status(L"Searching… Press Esc in the document to cancel.");
        return;
    }
    if (target.FastView() && command == IDC_REPLACEALL)
    {
        target.fastView->StartReplaceEvery(
            target.MappedSearchOptions(), target.SearchReplacement(),
            (target.search.regex || target.search.wildcard) && target.search.replaceText != L"^c", selection);
        WatchMappedTask();
        Status(L"Replacing… Press Esc in the document to cancel.");
        return;
    }
    if (command == IDC_SEARCH_COUNT || command == IDC_FINDALL || command == IDC_SEARCH_ALL_OPEN ||
        command == IDC_SEARCH_MARK)
    {
        StartSearch(command, selection);
        return;
    }
    if (command == IDC_REPLACEALL || command == IDC_SEARCH_REPLACE_OPEN)
    {
        if (command == IDC_SEARCH_REPLACE_OPEN &&
            MessageBoxW(hwnd, L"Replace all matches in all opened documents? Each document can be undone separately.",
                        L"Replace", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
        {
            return;
        }
        size_t count = 0;
        if (command == IDC_SEARCH_REPLACE_OPEN)
        {
            // Validate all patterns before modifying any document.
            for (const auto& d : owner->documents)
            {
                UseSearch state(*d, target.search);
                d->ValidateSearch(true);
            }
            for (const auto& d : owner->documents)
            {
                UseSearch state(*d, target.search);
                count += d->ReplaceAll();
            }
        }
        else
        {
            count = target.ReplaceAll(selection);
        }
        Status(std::to_wstring(count) + L" occurrences replaced.");
        owner->Refresh();
        return;
    }
    bool backwards =
        command == IDC_FINDPREV || (command == IDOK && IsDlgButtonChecked(hwnd, IDC_SEARCH_BACKWARDS) == BST_CHECKED);
    bool replaced = command == IDC_REPLACE && target.ReplaceOne();
    bool found = false;
    if (target.FastView() && selection)
    {
        target.fastView->StartSearch(target.MappedSearchOptions(), backwards, target.search.wrap, true);
        found = true;
    }
    else
    {
        found = target.FindNext(backwards);
    }
    if (target.FastView() && found)
    {
        WatchMappedTask();
    }
    Status(target.FastView() && found ? L"Searching… Press Esc in the document to cancel."
           : found                    ? (replaced ? L"Replaced. Next match found." : L"Match found.")
                                      : L"No further match found.");
    owner->Refresh();
}
void SearchDialog::StartSearch(int command, bool selection)
{
    ordinaryTask = std::make_unique<SearchTask>();
    auto& task = *ordinaryTask;
    task.token = ++nextSearchToken;
    task.command = command;
    task.state = document->search;
    task.selection = selection;
    task.purge = IsDlgButtonChecked(hwnd, IDC_SEARCH_PURGE) == BST_CHECKED;
    if (command == IDC_SEARCH_ALL_OPEN)
    {
        for (int i = 0; i < owner->tabs.GetPageCount(); ++i)
        {
            task.documents.push_back(static_cast<EditorDocument*>(owner->tabs.GetPageData(i))->searchIdentity);
        }
    }
    else
    {
        task.documents.push_back(document->searchIdentity);
    }
    if (command == IDC_FINDALL || command == IDC_SEARCH_ALL_OPEN)
    {
        owner->searchResults.Begin(task.state.findText);
    }
    task.generation = owner->searchResults.generation;
    Status(L"Searching… Close to cancel.");
    SetTimer(hwnd, 3, 20, nullptr);
    ContinueSearch();
}
void SearchDialog::ContinueSearch()
{
    SearchStep();
    if (ordinaryTask && !ordinaryTask->mapped)
    {
        PostMessageW(hwnd, ContinueOrdinarySearch, ordinaryTask->token, 0);
    }
}
void SearchDialog::FinishSearch(bool interrupted, bool publish)
{
    if (!ordinaryTask)
    {
        return;
    }
    auto task = std::move(ordinaryTask);
    KillTimer(hwnd, 3);
    if (task->mapped)
    {
        auto found = owner->tabs.documentsById.find(task->identity);
        if (found != owner->tabs.documentsById.end() && found->second->FastView())
        {
            found->second->fastView->StopWork();
        }
    }
    if (publish && (task->command == IDC_FINDALL || task->command == IDC_SEARCH_ALL_OPEN) &&
        task->generation == owner->searchResults.generation)
    {
        owner->searchResults.Finish(task->count, task->files);
    }
    if (publish)
    {
        Status((interrupted ? L"Interrupted. " : L"Completed. ") + std::to_wstring(task->count) + L" matches in " +
               std::to_wstring(task->files) + L" documents.");
    }
}
void SearchDialog::SearchStep()
{
    if (!ordinaryTask)
    {
        return;
    }
    auto& task = *ordinaryTask;
    const bool finder = task.command == IDC_FINDALL || task.command == IDC_SEARCH_ALL_OPEN;
    if (finder && task.generation != owner->searchResults.generation)
    {
        FinishSearch(true);
        return;
    }
    if (task.mapped && task.mappedDone)
    {
        task.mapped = false;
        ++task.next;
    }
    if (task.next >= task.documents.size())
    {
        FinishSearch(false);
        return;
    }
    const auto identity = task.documents[task.next];
    auto found = owner->tabs.documentsById.find(identity);
    if (found == owner->tabs.documentsById.end())
    {
        FinishSearch(true);
        return;
    }
    auto& target = *found->second;
    if (task.identity != identity)
    {
        task.identity = identity;
        task.revision = target.style.revision;
        UseSearch state(target, task.state);
        if (target.FastView())
        {
            task.mapped = true;
            task.mappedDone = false;
            target.fastView->StartEnumerate(
                target.MappedSearchOptions(), task.selection && task.command != IDC_SEARCH_ALL_OPEN,
                [this, identity](const auto& snapshot, const auto& hits)
                {
                    if (!ordinaryTask || ordinaryTask->identity != identity)
                    {
                        return;
                    }
                    auto& current = *ordinaryTask;
                    auto found = owner->tabs.documentsById.find(identity);
                    if (found == owner->tabs.documentsById.end())
                    {
                        return;
                    }
                    if ((current.command == IDC_FINDALL || current.command == IDC_SEARCH_ALL_OPEN) &&
                        current.generation != owner->searchResults.generation)
                    {
                        return;
                    }
                    if (current.command == IDC_SEARCH_MARK)
                    {
                        found->second->fastView->SetMarks(snapshot, hits, current.state.bookmarkMatches, current.purge);
                    }
                    else if (current.command != IDC_SEARCH_COUNT && hits->Count())
                    {
                        owner->searchResults.AddMapped(*found->second, snapshot, hits);
                    }
                    current.count += hits->Count();
                    if (hits->Count())
                    {
                        ++current.files;
                    }
                    current.mappedDone = true;
                },
                task.command != IDC_SEARCH_COUNT, finder);
            return;
        }
        task.cursor = target.BeginMatches(task.selection && task.command != IDC_SEARCH_ALL_OPEN);
        task.result = std::make_shared<OrdinarySearchResult>();
        task.result->hits = std::make_shared<large::HitArchive>(task.command != IDC_SEARCH_COUNT);
    }
    if (task.mapped)
    {
        if (!target.FastView() || (!target.fastView->Busy() && !task.mappedDone))
        {
            FinishSearch(true);
            return;
        }
        return;
    }
    if (target.FastView() || target.style.revision != task.revision)
    {
        FinishSearch(true);
        return;
    }
    auto& result = *task.result;
    const bool done = target.MatchStep(
        task.cursor,
        [&](LRESULT start, LRESULT end)
        {
            if (task.command == IDC_SEARCH_COUNT)
            {
                result.hits->AddCount(1);
                return;
            }
            const auto line = finder || task.state.bookmarkMatches ? target.Send(SCI_LINEFROMPOSITION, start) : 0;
            const auto lineStart = finder ? target.Send(SCI_POSITIONFROMLINE, line) : 0;
            result.hits->Append({static_cast<large::Position>(start),
                                 static_cast<large::Position>(end),
                                 {},
                                 static_cast<large::Position>(line),
                                 static_cast<large::Position>(lineStart)});
            if (finder)
            {
                const auto limit = (std::max)(end, target.Send(SCI_GETLINEENDPOSITION, line));
                if (result.lines.empty() || result.lines.back().number != line)
                {
                    result.lines.push_back(
                        {line, lineStart,
                         std::make_shared<const std::string>(target.Range(lineStart, limit - lineStart))});
                }
                else if (static_cast<size_t>(limit - lineStart) > result.lines.back().text->size())
                {
                    result.lines.back().text =
                        std::make_shared<const std::string>(target.Range(lineStart, limit - lineStart));
                }
            }
        });
    if (!done)
    {
        return;
    }
    if (task.command == IDC_SEARCH_MARK)
    {
        struct Span
        {
            LRESULT start, end;
        };
        std::vector<Span> spans;
        spans.reserve(result.hits->Count());
        std::vector<LRESULT> bookmarks;
        for (size_t offset = 0; offset < result.hits->Count(); offset += 512)
        {
            for (const auto& hit : result.hits->Page(offset, 512))
            {
                spans.push_back({static_cast<LRESULT>(hit.start), static_cast<LRESULT>(hit.end)});
                if (task.state.bookmarkMatches &&
                    (bookmarks.empty() || bookmarks.back() != static_cast<LRESULT>(hit.line)))
                {
                    bookmarks.push_back(static_cast<LRESULT>(hit.line));
                }
            }
        }
        {
            struct Batch
            {
                EditorDocument& document;
                Batch(EditorDocument& value) : document(value)
                {
                    document.Send(BeginIndicatorBatch);
                }
                ~Batch()
                {
                    document.Send(EndIndicatorBatch);
                }
            } batch(target);
            target.Send(SCI_SETINDICATORCURRENT, 12);
            target.Send(SCI_INDICSETSTYLE, 12, INDIC_ROUNDBOX);
            target.Send(SCI_INDICSETFORE, 12, RGB(235, 160, 0));
            if (task.purge)
            {
                target.Send(SCI_INDICATORCLEARRANGE, 0, target.Send(SCI_GETLENGTH));
            }
            for (const auto& span : spans)
            {
                target.Send(SCI_INDICATORFILLRANGE, span.start, span.end - span.start);
            }
        }
        if (task.purge && task.state.bookmarkMatches)
        {
            target.Send(SCI_MARKERDELETEALL, 0);
        }
        for (const auto line : bookmarks)
        {
            target.Send(SCI_MARKERADD, line, 0);
        }
    }
    else if (finder && result.hits->Count())
    {
        owner->searchResults.AddOrdinary(target, task.result);
    }
    task.count += result.hits->Count();
    if (result.hits->Count())
    {
        ++task.files;
    }
    task.result.reset();
    ++task.next;
    if (task.next == task.documents.size())
    {
        FinishSearch(false);
    }
}
void SearchDialog::StartFiles(bool replace)
{
    ServiceReplacement();
    if (replaceWalk || !replaceTasks.empty())
    {
        Status(L"The previous replacement is stopping. Please retry shortly.");
        return;
    }
    auto path = std::filesystem::path(Field(hwnd, IDC_SEARCH_DIRECTORY));
    std::error_code error;
    if (!std::filesystem::is_directory(path, error))
    {
        Status(L"Select an existing directory.");
        return;
    }
    if (replace && MessageBoxW(hwnd,
                               L"Replace matching text in files on disk using the replacement shown here? This cannot "
                               L"be undone. Open files are changed only in their editor buffers.",
                               L"Replace in Files", MB_OKCANCEL | MB_ICONWARNING) != IDOK)
    {
        return;
    }
    if (replace)
    {
        replacePattern = document->SearchReplacePattern();
        // Validate the query and replacement in UTF-8 before checking each candidate's encoding.
        if (document->FastView())
        {
            large::Search validate({}, files::Encoding::Utf8, document->MappedSearchOptions());
            validate.Native(replacePattern.replacement);
        }
        else
        {
            document->ValidateSearch();
        }
    }
    // Read-only queries are compiled against an empty snapshot by FileSearch.
    fileSearch = document->search;
    replaceFiles = replace;
    fileFilter = Field(hwnd, IDC_SEARCH_FILTER);
    if (fileFilter.empty())
    {
        fileFilter = L"*.*";
    }
    recursive = IsDlgButtonChecked(hwnd, IDC_SEARCH_RECURSIVE) == BST_CHECKED;
    hidden = IsDlgButtonChecked(hwnd, IDC_SEARCH_HIDDEN) == BST_CHECKED;
    fileHits = foundFiles = fileErrors = 0;
    files::DirectorySearchOptions options{std::filesystem::absolute(path), fileFilter, recursive, hidden};
    if (replace)
    {
        replaceWalker = std::make_shared<files::SearchWalker>(options);
        replacePendingPaths.clear();
        replaceBlockedAliases.clear();
        replaceWalkDone = false;
        replaceRetirementNeedsFinish = false;
        auto wakeup = std::make_shared<FileWakeup>();
        fileWakeup = std::move(wakeup);
        fileRunning = true;
        fileYielding = false;
        owner->searchResults.Begin(fileSearch.findText);
        fileGeneration = owner->searchResults.generation;
        SetDlgItemTextW(hwnd, IDCANCEL, Chinese() ? UiText(IDS_UI_STOP_CLOSE) : L"Stop / Close");
        fileWakeup->Arm(hwnd, FileSearchNotifyMessage, fileGeneration);
        UpdateFilePollTimer();
        Status(L"Searching files...");
    }
    else
    {
        std::vector<std::filesystem::path> openPaths;
        for (const auto& d : owner->documents)
        {
            if (!d->path.empty())
            {
                openPaths.push_back(d->path);
            }
        }
        auto wakeup = std::make_shared<FileWakeup>();
        fileTask = std::make_unique<files::FileSearch>(options, document->MappedSearchOptions(), std::move(openPaths),
                                                       [wakeup]
                                                       {
                                                           wakeup->Notify();
                                                       });
        fileWakeup = std::move(wakeup);
        fileRunning = true;
        owner->searchResults.Begin(fileSearch.findText);
        fileGeneration = owner->searchResults.generation;
        SetDlgItemTextW(hwnd, IDCANCEL, Chinese() ? UiText(IDS_UI_STOP_CLOSE) : L"Stop / Close");
        fileWakeup->Arm(hwnd, FileSearchNotifyMessage, fileGeneration);
        UpdateFilePollTimer();
        Status(L"Searching files...");
    }
}
void SearchDialog::UpdateFilePollTimer()
{
    if (!hwnd || !IsWindow(hwnd))
    {
        return;
    }
    if (fileRunning && replaceFiles)
    {
        const bool hasOpenCopyWork = std::any_of(replaceTasks.begin(), replaceTasks.end(),
                                                 [](const auto& task)
                                                 {
                                                     return task && !task->task.Valid() && task->input &&
                                                            !task->result.hits.archive && task->offset < task->length;
                                                 });
        const bool needsFallbackTimer = fileYielding || hasOpenCopyWork;
        if (needsFallbackTimer)
        {
            SetTimer(hwnd, FilePollTimer, fileYielding ? USER_TIMER_MINIMUM : 20, nullptr);
        }
        else
        {
            KillTimer(hwnd, FilePollTimer);
        }
        return;
    }
    if (fileRunning && !replaceFiles)
    {
        const bool needsFallbackTimer =
            fileYielding || (fileTask && !fileTask->WorkerPermit()) ||
            (openSearch &&
             (openSearch->mapped || (!openSearch->search.Valid() && openSearch->offset >= openSearch->length)));
        if (needsFallbackTimer)
        {
            SetTimer(hwnd, FilePollTimer, fileYielding ? USER_TIMER_MINIMUM : 20, nullptr);
        }
        else
        {
            KillTimer(hwnd, FilePollTimer);
        }
    }
}
void SearchDialog::FinishFiles(bool cancelled, bool publish)
{
    if (hwnd && IsWindow(hwnd))
    {
        KillTimer(hwnd, FilePollTimer);
    }
    if (fileWakeup)
    {
        fileWakeup->Invalidate();
        fileWakeup.reset();
    }
    fileRunning = false;
    fileYielding = false;
    if (openSearch)
    {
        if (openSearch->mapped && owner)
        {
            auto found = owner->tabs.documentsById.find(openSearch->identity);
            if (found != owner->tabs.documentsById.end() && found->second->FastView())
            {
                found->second->fastView->StopWork();
            }
        }
        openSearch->search.Reset();
        openSearch.reset();
    }
    if (fileTask)
    {
        fileTask->Stop();
        fileErrors += fileTask->Errors();
        fileTask.reset();
    }
    if (replaceWalk)
    {
        replaceWalk->cancel.store(true);
    }
    for (const auto& task : replaceTasks)
    {
        if (task)
        {
            task->cancel.store(true);
        }
    }
    replaceWalker.reset();
    replacePendingPaths.clear();
    replaceBlockedAliases.clear();
    replaceWalkDone = false;
    const bool pendingReplacement = replaceWalk != nullptr || !replaceTasks.empty();
    replaceRetirementNeedsFinish = replaceFiles && pendingReplacement;
    if ((pendingReplacement || !deferredOpens.empty()) && owner && owner->IsWindow())
    {
        SetTimer(owner->m_hWnd, 0x282, 10, nullptr);
    }
    if (!publish || !owner)
    {
        return;
    }
    if ((!replaceFiles || !pendingReplacement) && owner->searchResults.generation == fileGeneration)
    {
        owner->searchResults.Finish(fileHits, foundFiles);
    }
    Status((cancelled ? L"Stopped. " : L"Completed. ") + std::to_wstring(fileHits) + L" matches; " +
           std::to_wstring(fileErrors) + L" files/folders skipped due to errors.");
    SetDlgItemTextW(hwnd, IDCANCEL, Chinese() ? UiText(IDS_UI_CLOSE) : L"Close");
    owner->Refresh();
}
EditorDocument* SearchDialog::FindOpenFile(const std::filesystem::path& path, bool live)
{
    std::vector<OpenFileState> state;
    bool invalid = live;
    for (const auto& d : owner->documents)
    {
        if (!d->path.empty())
        {
            const auto& runtime = d->runtime;
            state.push_back({d->searchIdentity,
                             (static_cast<unsigned long long>(runtime.observedWriteTime.dwHighDateTime) << 32) |
                                 runtime.observedWriteTime.dwLowDateTime,
                             runtime.observedSize, d->path});
            invalid |= runtime.externalChangePending || runtime.externalCheckPending;
        }
    }
    if (invalid || !openFileIndex || state != indexedOpenFiles)
    {
        indexedOpenFiles = std::move(state);
        std::vector<std::filesystem::path> paths;
        paths.reserve(indexedOpenFiles.size());
        for (const auto& file : indexedOpenFiles)
        {
            paths.push_back(file.path);
        }
        openFileIndex = std::make_unique<files::OpenFileIndex>(std::move(paths));
    }
    // Exact path equality also handles atomic path replacement before watch delivery.
    for (const auto& file : indexedOpenFiles)
    {
        if (CompareStringOrdinal(file.path.c_str(), -1, path.c_str(), -1, TRUE) == CSTR_EQUAL)
        {
            std::error_code error;
            auto found = owner->tabs.documentsById.find(file.identity);
            if (found != owner->tabs.documentsById.end() &&
                std::filesystem::equivalent(found->second->path, path, error))
            {
                return found->second;
            }
        }
    }
    if (auto index = openFileIndex->Find(path))
    {
        auto found = owner->tabs.documentsById.find(indexedOpenFiles[*index].identity);
        std::error_code error;
        if (found != owner->tabs.documentsById.end() && std::filesystem::equivalent(found->second->path, path, error))
        {
            return found->second;
        }
        if (!live)
        {
            openFileIndex.reset();
            return FindOpenFile(path, true);
        }
    }
    return nullptr;
}
void SearchDialog::FileStep()
{
    if (!fileRunning)
    {
        return;
    }
    if (owner->searchResults.generation != fileGeneration)
    {
        FinishFiles(true);
        return;
    }
    if (replaceFiles)
    {
        ReplaceFileStep();
        return;
    }
    fileYielding = false;
    if (fileWakeup)
    {
        fileWakeup->ResetCoalescing();
    }

    constexpr auto StepBudget = std::chrono::milliseconds(4);
    constexpr size_t SnapshotSliceBytes = 512 * 1024;
    const auto deadline = std::chrono::steady_clock::now() + StepBudget;
    bool madeProgress = false;
    auto budgetExceeded = [&]
    {
        return madeProgress &&
               (std::chrono::steady_clock::now() >= deadline || HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)) != 0);
    };

    {
        SearchResultsPane::Batch resultBatch(owner->searchResults);
        while (fileRunning && !budgetExceeded())
        {
            if (owner->searchResults.generation != fileGeneration)
            {
                FinishFiles(true);
                return;
            }
            if (openSearch)
            {
                auto task = openSearch;
                auto found = owner->tabs.documentsById.find(task->identity);
                if (found == owner->tabs.documentsById.end() || found->second->style.revision != task->revision)
                {
                    if (task->mapped && found != owner->tabs.documentsById.end() && found->second->FastView())
                    {
                        found->second->fastView->StopWork();
                    }
                    task->search.Reset();
                    openSearch.reset();
                    ++fileErrors;
                    madeProgress = true;
                    continue;
                }
                auto& target = *found->second;
                if (task->mapped)
                {
                    if (target.FastView() && target.fastView->WorkVersion() != task->viewVersion)
                    {
                        ++fileErrors;
                        openSearch.reset();
                        madeProgress = true;
                        continue;
                    }
                    if (!target.FastView() || !target.fastView->Busy())
                    {
                        ++fileErrors;
                        openSearch.reset();
                        madeProgress = true;
                        continue;
                    }
                    break;
                }
                if (!task->search.Valid())
                {
                    if (task->offset < task->length)
                    {
                        CaptureDocumentSlice(target, *task->text, task->offset, task->length, SnapshotSliceBytes);
#ifdef MULTIPAD4_TESTING
                        if (afterOpenSearchSlice && task->offset < task->length)
                        {
                            afterOpenSearchSlice();
                        }
#endif
                        madeProgress = true;
                        continue;
                    }
                    auto permit = fileTask->WorkerPermit();
                    if (!permit || !permit->HasCapacity())
                    {
                        break;
                    }
                    auto snapshot = large::Document::FromUtf8(task->text)->Capture();
                    UseSearch state(target, fileSearch);
                    auto options = target.MappedSearchOptions();
#ifdef MULTIPAD4_TESTING
                    if (beforeOpenSearchLaunch)
                    {
                        beforeOpenSearchLaunch();
                    }
#endif
                    auto wakeup = fileWakeup;
                    task->search = work::SearchTask<files::FileSearchResult>(std::move(permit),
                                                                             [snapshot, options](const auto& stop)
                                                                             {
                                                                                 return files::SearchSnapshot(
                                                                                     snapshot, options, stop);
                                                                             },
                                                                             {},
                                                                             [wakeup]
                                                                             {
                                                                                 if (wakeup)
                                                                                 {
                                                                                     wakeup->Notify();
                                                                                 }
                                                                             });
                    if (!task->search.Valid())
                    {
                        break;
                    }
                    madeProgress = true;
                    break;
                }
                if (!task->search.Ready())
                {
                    break;
                }
                try
                {
                    auto result = task->search.Get();
                    result.path = task->path;
                    if (result.archive->Count())
                    {
                        fileHits += result.archive->Count();
                        ++foundFiles;
                        owner->searchResults.AddFile(std::move(result), task->identity, task->revision);
                    }
                }
                catch (const std::exception&)
                {
                    ++fileErrors;
                }
                openSearch.reset();
                madeProgress = true;
                continue;
            }

            files::FileSearchResult result;
            if (!fileTask->Poll(result))
            {
                break;
            }
            madeProgress = true;
            EditorDocument* open = FindOpenFile(result.path);
            // A fresh worker can recognize an alias created after the cached open-file identity changed.
            if (!open && result.openDocument)
            {
                open = FindOpenFile(result.path, true);
            }
            if (open)
            {
                UseSearch state(*open, fileSearch);
                if (open->FastView())
                {
                    // The view owns cancellation and validates its snapshot before publishing.
                    auto identity = open->searchIdentity;
                    auto generation = fileGeneration;
                    auto wakeup = fileWakeup;
                    openSearch = std::make_shared<OpenSearch>();
                    openSearch->identity = identity;
                    openSearch->revision = open->style.revision;
                    openSearch->mapped = true;
                    open->fastView->StartEnumerate(
                        open->MappedSearchOptions(), false,
                        [this, identity, generation, wakeup](const auto& snapshot, const auto& hits)
                        {
                            if (!fileRunning || generation != owner->searchResults.generation || !openSearch ||
                                openSearch->identity != identity)
                            {
                                return;
                            }
                            auto found = owner->tabs.documentsById.find(identity);
                            if (found != owner->tabs.documentsById.end() && hits->Count())
                            {
                                owner->searchResults.AddMapped(*found->second, snapshot, hits);
                                fileHits += hits->Count();
                                ++foundFiles;
                            }
                            openSearch.reset();
                            if (wakeup)
                            {
                                wakeup->Notify();
                            }
                        },
                        true, true, fileTask->WorkerPermit());
                    openSearch->viewVersion = open->fastView->WorkVersion();
                }
                else
                {
                    openSearch = std::make_shared<OpenSearch>();
                    openSearch->identity = open->searchIdentity;
                    openSearch->revision = open->style.revision;
                    openSearch->path = open->path;
                    openSearch->length = static_cast<size_t>(open->Send(SCI_GETLENGTH));
                    openSearch->text->reserve(openSearch->length + 1);
                }
            }
            else if (!result.openDocument && result.archive)
            {
                fileHits += result.archive->Count();
                ++foundFiles;
                owner->searchResults.AddFile(std::move(result));
            }
        }
    }

    if (!fileRunning)
    {
        return;
    }
    if (!openSearch && fileTask->Done())
    {
        FinishFiles(false);
        return;
    }
    const bool hasMoreReadyWork =
        (openSearch && !openSearch->mapped && !openSearch->search.Valid() &&
         (openSearch->offset < openSearch->length ||
          (fileTask && fileTask->WorkerPermit() && fileTask->WorkerPermit()->HasCapacity()))) ||
        (!openSearch && fileTask->HasQueuedResults());
    if (hasMoreReadyWork)
    {
        if (HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)))
        {
            fileYielding = true;
        }
        else if (fileWakeup)
        {
            fileWakeup->Notify();
        }
    }
    UpdateFilePollTimer();
}
bool SearchDialog::CommittingReplacement() const
{
    return std::any_of(replaceTasks.begin(), replaceTasks.end(),
                       [](const auto& task)
                       {
                           return task && task->stage == ReplaceWork::Stage::Commit && task->task.Valid();
                       });
}
bool SearchDialog::DeferOpen(const std::filesystem::path& path, std::optional<files::Encoding> encoding,
                             const std::wstring& recentEntry)
{
    if (!CommittingReplacement())
    {
        return false;
    }
    deferredOpens.push_back({path, encoding, recentEntry});
    return true;
}
void SearchDialog::ServiceReplacement()
{
    if (fileRunning && replaceFiles)
    {
        return;
    }
    if (replaceWalk && (!replaceWalk->task.Valid() || replaceWalk->task.Ready()))
    {
        auto walk = replaceWalk;
        try
        {
            if (walk->task.Valid())
            {
                walk->task.Get();
            }
        }
        catch (...)
        {
            if (!walk->cancel.load())
            {
                ++fileErrors;
            }
        }
        fileErrors += std::exchange(walk->errors, 0);
        replaceWalk.reset();
    }
    for (size_t index = 0; index < replaceTasks.size();)
    {
        auto task = replaceTasks[index];
        if (task && task->task.Valid() && !task->task.Ready())
        {
            ++index;
            continue;
        }
        if (task)
        {
            try
            {
                if (task->task.Valid())
                {
                    task->task.Get();
                }
            }
            catch (...)
            {
                if (!task->cancel.load() || task->committed)
                {
                    ++fileErrors;
                }
            }
            fileErrors += std::exchange(task->errors, 0);
            if (task->committed)
            {
                fileHits += task->result.hits.archive->Count();
                ++foundFiles;
                if (owner->searchResults.generation == fileGeneration)
                {
                    owner->searchResults.AddFile(std::move(task->result.hits));
                }
            }
        }
        replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
    }
    if (!CommittingReplacement())
    {
        auto pending = std::move(deferredOpens);
        deferredOpens.clear();
        for (const auto& request : pending)
        {
            owner->Open(request.path, request.encoding, request.recentEntry);
        }
    }
    if (!replaceWalk && replaceTasks.empty() && replaceRetirementNeedsFinish)
    {
        replaceRetirementNeedsFinish = false;
        if (owner->searchResults.generation == fileGeneration)
        {
            owner->searchResults.Finish(fileHits, foundFiles);
        }
        if (hwnd && IsWindow(hwnd) && page == 2 && owner->searchResults.generation == fileGeneration)
        {
            Status(L"Stopped. " + std::to_wstring(fileHits) + L" matches; " + std::to_wstring(fileErrors) +
                   L" files/folders skipped due to errors.");
        }
    }
    if (!replaceWalk && replaceTasks.empty() && deferredOpens.empty() && owner && owner->IsWindow())
    {
        KillTimer(owner->m_hWnd, 0x282);
    }
}
void SearchDialog::ReplaceFileStep()
{
    fileYielding = false;
    if (fileWakeup)
    {
        fileWakeup->ResetCoalescing();
    }

    constexpr auto StepBudget = std::chrono::milliseconds(6);
    constexpr size_t SnapshotSliceBytes = 512 * 1024;
    constexpr size_t MaxWalkBatch = 16;
    constexpr size_t MaxInFlightBytes = 32 * 1024 * 1024;
    const size_t maxTasks = (std::min)(size_t(8), static_cast<size_t>(work::Concurrency()));
    const auto deadline = std::chrono::steady_clock::now() + StepBudget;
    bool madeProgress = false;
    bool updatedStatus = false;
    auto budgetExceeded = [&]
    {
        return madeProgress &&
               (std::chrono::steady_clock::now() >= deadline || HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)) != 0);
    };

    auto inFlightBytes = [&]
    {
        size_t total = 0;
        for (const auto& task : replaceTasks)
        {
            if (task)
            {
                total += task->estimatedBytes;
            }
        }
        return total;
    };
    auto hasActiveIdentity = [&](unsigned long long openIdentity, const std::optional<files::FileIdentity>& physicalId)
    {
        for (const auto& task : replaceTasks)
        {
            if (!task)
            {
                continue;
            }
            if (openIdentity && task->identity == openIdentity)
            {
                return true;
            }
            if (physicalId && task->physicalId && *task->physicalId == *physicalId)
            {
                return true;
            }
        }
        return false;
    };
    auto hasOtherCommitPhysicalId = [&](const ReplaceWork* self, const std::optional<files::FileIdentity>& physicalId)
    {
        if (!physicalId)
        {
            return false;
        }
        for (const auto& task : replaceTasks)
        {
            if (!task || task.get() == self)
            {
                continue;
            }
            if (task->stage == ReplaceWork::Stage::Commit && task->physicalId && *task->physicalId == *physicalId)
            {
                return true;
            }
        }
        return false;
    };
    auto candidateMemoryBytes = [&](const ReplaceCandidate& candidate, const EditorDocument* open)
    {
        return open ? static_cast<size_t>(open->Send(SCI_GETLENGTH))
                    : static_cast<size_t>(
                          (std::min)(candidate.fileSize, static_cast<unsigned long long>(MaxInFlightBytes)));
    };
    auto canAdmitCandidate = [&](const ReplaceCandidate& candidate, const EditorDocument* open)
    {
        return replaceTasks.empty() || (replaceTasks.size() < maxTasks &&
                                        inFlightBytes() + candidateMemoryBytes(candidate, open) <= MaxInFlightBytes);
    };
    auto requeueAliases = [&]
    {
        while (!replaceBlockedAliases.empty())
        {
            replacePendingPaths.push_front(std::move(replaceBlockedAliases.back()));
            replaceBlockedAliases.pop_back();
        }
    };
    auto recordSkipped = [&](const std::filesystem::path& path, const std::exception& error)
    {
        ++fileErrors;
        if (owner->searchResults.generation == fileGeneration)
        {
            owner->searchResults.Skipped(path, error.what());
        }
    };
    auto submitPrepare = [&](const std::shared_ptr<ReplaceWork>& task)
    {
#ifdef MULTIPAD4_TESTING
        if (beforeReplacePrepare)
        {
            beforeReplacePrepare(task->path);
        }
#endif
        const auto pattern = replacePattern;
        const bool needPhysicalId = !task->physicalId;
        task->resolvedPhysicalId.reset();
        auto wakeup = fileWakeup;
        task->stage = ReplaceWork::Stage::Prepare;
        task->task = work::Submit(
            [task = task.get(), pattern, needPhysicalId]
            {
                files::Text input;
                if (task->input)
                {
                    input.utf8 = std::move(*task->input);
                }
                else
                {
                    task->version = files::ReplacementVersion(task->path);
                    if (needPhysicalId)
                    {
                        if (auto identity = files::QueryIdentity(task->path))
                        {
                            task->resolvedPhysicalId = identity;
                        }
                        else
                        {
                            task->resolvedPhysicalId = files::FileIdentity{
                                task->version.volume, task->version.indexHigh, task->version.indexLow};
                        }
                    }
                    input = files::ReadReplacement(task->path, task->cancel);
                    if (input.utf8.find('\0') != std::string::npos)
                    {
                        task->result.hits.archive = std::make_shared<large::HitArchive>();
                        return;
                    } // Closed binary files are excluded; open buffers support NUL.
                    if (files::ReplacementVersion(task->path) != task->version)
                    {
                        throw std::runtime_error("Replacement conflict; file changed.");
                    }
                }
                task->result = files::ReplaceContents(std::move(input), pattern, task->cancel);
                task->result.hits.path = task->path;
                task->result.hits.originalSize = task->version.size;
                task->result.hits.originalWriteTime = task->version.write;
                if (!task->result.hits.archive)
                {
                    task->result.hits.archive = std::make_shared<large::HitArchive>();
                }
            },
            work::Queue::Background,
            [wakeup]
            {
                if (wakeup)
                {
                    wakeup->Notify();
                }
            });
    };

    bool finishedAll = false;
    bool generationChanged = false;
    std::vector<DeferredOpen> opensToReplay;
    {
        SearchResultsPane::Batch resultBatch(owner->searchResults);
        while (fileRunning && !budgetExceeded())
        {
            if (owner->searchResults.generation != fileGeneration)
            {
                generationChanged = true;
                break;
            }
            bool iterationProgress = false;

            // Drain completed directory walk batch.
            if (replaceWalk && (!replaceWalk->task.Valid() || replaceWalk->task.Ready()))
            {
                auto walk = replaceWalk;
                try
                {
                    if (walk->task.Valid())
                    {
                        walk->task.Get();
                    }
                }
                catch (...)
                {
                    ++fileErrors;
                }
                fileErrors += std::exchange(walk->errors, 0);
                replaceWalkDone |= walk->eof;
                for (auto& candidate : walk->paths)
                {
                    replacePendingPaths.push_back(std::move(candidate));
                }
                replaceWalk.reset();
                madeProgress = iterationProgress = true;
            }

            // Advance ready or UI-sliced in-flight replacement tasks.
            for (size_t index = 0; index < replaceTasks.size() && !budgetExceeded();)
            {
                auto task = replaceTasks[index];
                if (!task)
                {
                    replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
                    continue;
                }
                if (task->task.Valid() && !task->task.Ready())
                {
                    ++index;
                    continue;
                }
                bool erased = false;
                try
                {
                    if (task->task.Valid())
                    {
                        task->task.Get();
                        madeProgress = iterationProgress = true;
                    }
                    if (!task->physicalId && task->resolvedPhysicalId)
                    {
                        task->physicalId = std::exchange(task->resolvedPhysicalId, std::nullopt);
                    }
                    fileErrors += std::exchange(task->errors, 0);
                    if (task->stage == ReplaceWork::Stage::Commit)
                    {
                        if (task->committed)
                        {
                            fileHits += task->result.hits.archive->Count();
                            ++foundFiles;
                            owner->searchResults.AddFile(std::move(task->result.hits));
                        }
                        replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
                        erased = true;
                        requeueAliases();
                        madeProgress = iterationProgress = true;
                        if (!CommittingReplacement() && !deferredOpens.empty())
                        {
                            opensToReplay = std::move(deferredOpens);
                            deferredOpens.clear();
                            break;
                        }
                        continue;
                    }
                    if (task->input && !task->result.hits.archive)
                    {
                        auto found = owner->tabs.documentsById.find(task->identity);
                        if (found == owner->tabs.documentsById.end() || found->second->style.revision != task->revision)
                        {
                            throw std::runtime_error("Replacement conflict; buffer changed.");
                        }
                        while (task->offset < task->length && !budgetExceeded())
                        {
                            CaptureDocumentSlice(*found->second, *task->input, task->offset, task->length,
                                                 SnapshotSliceBytes);
                            madeProgress = iterationProgress = true;
                        }
                        if (task->offset < task->length)
                        {
                            ++index;
                            continue;
                        }
                    }
                    if (!task->result.hits.archive)
                    {
                        submitPrepare(task);
                        madeProgress = iterationProgress = true;
                        ++index;
                        continue;
                    }
                    if (!task->result.replacements)
                    {
                        replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
                        erased = true;
                        requeueAliases();
                        madeProgress = iterationProgress = true;
                        continue;
                    }
                    if (task->identity)
                    {
                        auto found = owner->tabs.documentsById.find(task->identity);
                        if (found == owner->tabs.documentsById.end() ||
                            found->second->style.revision != task->revision || found->second->FastView())
                        {
                            throw std::runtime_error("Replacement conflict; buffer changed.");
                        }
                        auto& target = *found->second;
                        if (target.Send(SCI_GETREADONLY))
                        {
                            throw std::runtime_error("Replacement buffer is read-only.");
                        }
                        // Validate every spooled instruction before touching the owner-thread document.
                        const auto& prepared = task->result;
                        auto length = static_cast<large::Position>(target.Send(SCI_GETLENGTH));
                        size_t first = 0;
                        while (first < prepared.edits->Count())
                        {
                            const auto edits = prepared.edits->Page(first, 4096);
                            for (const auto& edit : edits)
                            {
                                if (edit.sourceEnd < edit.sourceStart || edit.resultEnd < edit.resultStart ||
                                    edit.resultEnd > prepared.text.utf8.size() || edit.resultStart > length ||
                                    edit.sourceEnd - edit.sourceStart > length - edit.resultStart)
                                {
                                    throw std::runtime_error("Invalid prepared replacement; buffer retained.");
                                }
                                length =
                                    length - (edit.sourceEnd - edit.sourceStart) + (edit.resultEnd - edit.resultStart);
                            }
                            first += edits.size();
                        }
                        if (length != prepared.text.utf8.size())
                        {
                            throw std::runtime_error("Incomplete prepared replacement; buffer retained.");
                        }
                        bool changed = false;
                        auto appliedLength = static_cast<large::Position>(target.Send(SCI_GETLENGTH));
                        target.Send(SCI_BEGINUNDOACTION);
                        try
                        {
                            for (first = 0; first < prepared.edits->Count();)
                            {
                                const auto edits = prepared.edits->Page(first, 4096);
                                for (const auto& edit : edits)
                                {
                                    const auto oldLength = edit.sourceEnd - edit.sourceStart,
                                               size = edit.resultEnd - edit.resultStart;
                                    target.Send(SCI_SETTARGETRANGE, edit.resultStart, edit.resultStart + oldLength);
                                    const auto inserted = target.Send(
                                        SCI_REPLACETARGET, size,
                                        reinterpret_cast<LPARAM>(prepared.text.utf8.data() + edit.resultStart));
                                    const auto expectedLength = appliedLength - oldLength + size;
                                    const auto actualLength = static_cast<large::Position>(target.Send(SCI_GETLENGTH));
                                    changed |= actualLength != appliedLength || (oldLength && inserted);
                                    if (inserted != static_cast<LRESULT>(size) || actualLength != expectedLength)
                                    {
                                        throw std::runtime_error("Cannot apply complete replacement.");
                                    }
                                    appliedLength = actualLength;
                                }
                                first += edits.size();
                            }
                        }
                        catch (...)
                        {
                            target.Send(SCI_ENDUNDOACTION);
                            if (changed)
                            {
                                target.Send(SCI_UNDO);
                            }
                            throw;
                        }
                        target.Send(SCI_ENDUNDOACTION);
                        fileHits += task->result.hits.archive->Count();
                        ++foundFiles;
                        owner->searchResults.AddFile(std::move(task->result.hits), task->identity,
                                                     target.style.revision);
                        replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
                        erased = true;
                        requeueAliases();
                        owner->Refresh();
                        madeProgress = iterationProgress = true;
                        continue;
                    }
                    if (hasOtherCommitPhysicalId(task.get(), task->physicalId))
                    {
                        ++index;
                        continue;
                    }
                    EditorDocument* open = nullptr;
                    for (const auto& d : owner->documents)
                    {
                        std::error_code error;
                        if (!d->path.empty() && std::filesystem::equivalent(d->path, task->path, error))
                        {
                            open = d.get();
                            break;
                        }
                    }
                    if (open)
                    {
                        throw std::runtime_error("Replacement conflict; file became open.");
                    }
                    // New opens are queued from this owner-thread check until all commits complete.
                    task->estimatedBytes = task->result.text.utf8.size() + task->result.hits.originalSize;
                    task->stage = ReplaceWork::Stage::Commit;
                    auto wakeup = fileWakeup;
#ifdef MULTIPAD4_TESTING
                    auto commitHook = onReplaceCommitLaunch;
#endif
                    task->task = work::Submit(
                        [task = task.get()
#ifdef MULTIPAD4_TESTING
                             ,
                         commitHook = std::move(commitHook)
#endif
                    ]
                        {
#ifdef MULTIPAD4_TESTING
                            if (commitHook)
                            {
                                commitHook(task->path);
                            }
#endif
                            files::CommitReplacement(task->path, task->result.text, task->version, task->cancel,
                                                     [task]
                                                     {
                                                         task->committed = true;
                                                         const auto version = files::ReplacementVersion(task->path);
                                                         task->result.hits.originalSize = version.size;
                                                         task->result.hits.originalWriteTime = version.write;
                                                     });
                        },
                        work::Queue::Background,
                        [wakeup]
                        {
                            if (wakeup)
                            {
                                wakeup->Notify();
                            }
                        });
                    madeProgress = iterationProgress = true;
                    ++index;
                }
                catch (const std::exception& error)
                {
                    if (task->committed)
                    {
                        fileHits += task->result.hits.archive->Count();
                        ++foundFiles;
                        if (owner->searchResults.generation == fileGeneration)
                        {
                            owner->searchResults.AddFile(std::move(task->result.hits));
                        }
                    }
                    recordSkipped(task->path, error);
                    if (!erased)
                    {
                        replaceTasks.erase(replaceTasks.begin() + static_cast<std::ptrdiff_t>(index));
                    }
                    requeueAliases();
                    madeProgress = iterationProgress = true;
                    if (!CommittingReplacement() && !deferredOpens.empty())
                    {
                        opensToReplay = std::move(deferredOpens);
                        deferredOpens.clear();
                        break;
                    }
                }
            }
            if (!opensToReplay.empty())
            {
                break;
            }

            // Keep directory walk ahead of worker slots.
            if (!replaceWalk && !replaceWalkDone &&
                replacePendingPaths.size() + replaceBlockedAliases.size() < maxTasks * 2)
            {
                replaceWalk = std::make_shared<ReplaceWalk>();
                auto walk = replaceWalk;
                auto walker = replaceWalker;
                auto wakeup = fileWakeup;
                walk->task = work::Submit(
                    [walk = walk.get(), walker, MaxWalkBatch]
                    {
                        while (walk->paths.size() < MaxWalkBatch && !walk->cancel.load(std::memory_order_relaxed))
                        {
                            auto next = walker->Next(walk->cancel, walk->errors);
                            if (!next)
                            {
                                walk->eof = true;
                                break;
                            }
                            if (IsProcessStagingFile(*next))
                            {
                                continue;
                            }
                            ReplaceCandidate candidate;
                            candidate.path = std::move(*next);
                            HANDLE handle = CreateFileW(candidate.path.c_str(), FILE_READ_ATTRIBUTES,
                                                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                                        OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                            if (handle != INVALID_HANDLE_VALUE)
                            {
                                FILE_ID_INFO id{};
                                if (GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)))
                                {
                                    files::FileIdentity value;
                                    value.volume = id.VolumeSerialNumber;
                                    std::memcpy(&value.low, id.FileId.Identifier, 8);
                                    std::memcpy(&value.high, id.FileId.Identifier + 8, 8);
                                    candidate.physicalId = value;
                                }
                                else
                                {
                                    BY_HANDLE_FILE_INFORMATION info{};
                                    if (GetFileInformationByHandle(handle, &info))
                                    {
                                        candidate.physicalId = files::FileIdentity{
                                            info.dwVolumeSerialNumber, info.nFileIndexHigh, info.nFileIndexLow};
                                    }
                                }
                                LARGE_INTEGER size{};
                                if (GetFileSizeEx(handle, &size) && size.QuadPart >= 0)
                                {
                                    candidate.fileSize = static_cast<unsigned long long>(size.QuadPart);
                                }
                                CloseHandle(handle);
                            }
                            walk->paths.push_back(std::move(candidate));
                        }
                    },
                    work::Queue::Background,
                    [wakeup]
                    {
                        if (wakeup)
                        {
                            wakeup->Notify();
                        }
                    });
                madeProgress = iterationProgress = true;
            }

            // Admit new tasks from pending paths within task-count and byte-budget bounds.
            while (!replacePendingPaths.empty() && !budgetExceeded())
            {
                auto& front = replacePendingPaths.front();
                EditorDocument* open = FindOpenFile(front.path);
                const unsigned long long openIdentity = open ? open->searchIdentity : 0;
                if (hasActiveIdentity(openIdentity, front.physicalId))
                {
                    replaceBlockedAliases.push_back(std::move(front));
                    replacePendingPaths.pop_front();
                    iterationProgress = true;
                    continue;
                }
                if (open && open->FastView())
                {
                    if (!updatedStatus)
                    {
                        Status(L"Replacing: " + front.path.wstring());
                        updatedStatus = true;
                    }
                    // Mapped documents retain their owner-thread matcher and native encoding semantics.
                    try
                    {
                        UseSearch state(*open, fileSearch);
                        auto matches = open->CollectMatches();
                        if (!matches.empty())
                        {
                            if (open->fastView->ReadOnly())
                            {
                                throw std::runtime_error("Replacement buffer is read-only.");
                            }
                            fileHits += open->ReplaceAll();
                            ++foundFiles;
                            owner->searchResults.Add(*open, matches);
                        }
                    }
                    catch (const std::exception& error)
                    {
                        recordSkipped(front.path, error);
                    }
                    replacePendingPaths.pop_front();
                    madeProgress = iterationProgress = true;
                    continue;
                }
                const size_t candidateBytes = candidateMemoryBytes(front, open);
                if (!canAdmitCandidate(front, open))
                {
                    break;
                }

                auto candidate = std::move(front);
                replacePendingPaths.pop_front();
                if (!updatedStatus)
                {
                    Status(L"Replacing: " + candidate.path.wstring());
                    updatedStatus = true;
                }
                auto task = std::make_shared<ReplaceWork>();
                task->path = std::move(candidate.path);
                task->physicalId = candidate.physicalId;
                task->estimatedBytes = candidateBytes;
                if (open)
                {
                    task->identity = open->searchIdentity;
                    task->revision = open->style.revision;
                    task->length = static_cast<size_t>(open->Send(SCI_GETLENGTH));
                    task->input = std::make_shared<std::string>();
                    task->input->reserve(task->length + 1);
                }
                replaceTasks.push_back(task);
                madeProgress = iterationProgress = true;
                try
                {
                    if (open)
                    {
                        while (task->offset < task->length && !budgetExceeded())
                        {
                            CaptureDocumentSlice(*open, *task->input, task->offset, task->length, SnapshotSliceBytes);
                        }
                    }
                    if (!open || task->offset >= task->length)
                    {
                        submitPrepare(task);
                    }
                }
                catch (const std::exception& error)
                {
                    recordSkipped(task->path, error);
                    replaceTasks.pop_back();
                    requeueAliases();
                }
            }

            if (!replaceWalk && replaceWalkDone && replacePendingPaths.empty() && replaceBlockedAliases.empty() &&
                replaceTasks.empty())
            {
                finishedAll = true;
                break;
            }
            if (!iterationProgress)
            {
                break;
            }
        }
    }

    for (const auto& request : opensToReplay)
    {
        owner->Open(request.path, request.encoding, request.recentEntry);
    }
    if (!fileRunning)
    {
        return;
    }
    if (generationChanged || owner->searchResults.generation != fileGeneration)
    {
        FinishFiles(true);
        return;
    }
    if (finishedAll)
    {
        FinishFiles(false);
        return;
    }
    const bool hasOpenCopyWork = std::any_of(replaceTasks.begin(), replaceTasks.end(),
                                             [](const auto& task)
                                             {
                                                 return task && !task->task.Valid() && task->input &&
                                                        !task->result.hits.archive && task->offset < task->length;
                                             });
    const bool hasReadyWork =
        (replaceWalk && (!replaceWalk->task.Valid() || replaceWalk->task.Ready())) ||
        std::any_of(replaceTasks.begin(), replaceTasks.end(),
                    [&](const auto& task)
                    {
                        if (!task)
                        {
                            return false;
                        }
                        if (task->task.Valid())
                        {
                            return task->task.Ready();
                        }
                        if (task->input && !task->result.hits.archive && task->offset < task->length)
                        {
                            return true;
                        }
                        if (task->result.hits.archive && task->result.replacements && !task->identity &&
                            hasOtherCommitPhysicalId(task.get(), task->physicalId))
                        {
                            return false;
                        }
                        return true;
                    });
    bool canAdmitPending = false;
    if (!replacePendingPaths.empty())
    {
        if (replaceTasks.empty())
        {
            canAdmitPending = true;
        }
        else if (replaceTasks.size() < maxTasks)
        {
            const auto& front = replacePendingPaths.front();
            EditorDocument* open = FindOpenFile(front.path);
            if (!hasActiveIdentity(open ? open->searchIdentity : 0, front.physicalId))
            {
                canAdmitPending = canAdmitCandidate(front, open);
            }
        }
    }
    const bool canAdmitWork = (!replaceWalk && !replaceWalkDone &&
                               replacePendingPaths.size() + replaceBlockedAliases.size() < maxTasks * 2) ||
                              canAdmitPending;
    const bool hasMoreReadyWork = hasOpenCopyWork || hasReadyWork || canAdmitWork || !opensToReplay.empty();
    if (hasMoreReadyWork)
    {
        if (HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)))
        {
            fileYielding = true;
        }
        else if (fileWakeup)
        {
            fileWakeup->Notify();
        }
    }
    UpdateFilePollTimer();
}
INT_PTR CALLBACK SearchDialog::Procedure(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto* dialog = reinterpret_cast<SearchDialog*>(GetWindowLongPtrW(window, DWLP_USER));
    try
    {
        if (message == WM_INITDIALOG)
        {
            dialog = reinterpret_cast<SearchDialog*>(l);
            dialog->hwnd = window;
            SetWindowLongPtrW(window, DWLP_USER, l);
            const wchar_t* names[] = {L"Find", L"Replace", L"Find in Files", L"Mark"};
            const wchar_t* chineseNames[] = {UiText(IDS_UI_FIND), UiText(IDS_UI_REPLACE), UiText(IDS_UI_FIND_IN_FILES),
                                             UiText(IDS_UI_MARK)};
            for (int index = 0; index < 4; ++index)
            {
                const auto* name = dialog->Chinese() ? chineseNames[index] : names[index];
                TCITEMW item{};
                item.mask = TCIF_TEXT;
                item.pszText = const_cast<wchar_t*>(name);
                TabCtrl_InsertItem(GetDlgItem(window, IDC_SEARCH_TABS),
                                   TabCtrl_GetItemCount(GetDlgItem(window, IDC_SEARCH_TABS)), &item);
            }
            const auto& s = dialog->document->search;
            Fill(window, IDC_FINDTEXT, s.findHistory, s.findText);
            Fill(window, IDC_REPLACETEXT, s.replaceHistory, s.replaceText);
            auto check = [&](int id, bool value)
            {
                CheckDlgButton(window, id, value ? BST_CHECKED : BST_UNCHECKED);
            };
            check(IDC_FINDCASE, s.flags & SCFIND_MATCHCASE);
            check(IDC_FINDWORD, s.flags & SCFIND_WHOLEWORD);
            check(IDC_SEARCH_WRAP, s.wrap);
            check(IDC_FIND_DOTALL, s.dotMatchesNewline);
            CheckRadioButton(window, IDC_SEARCH_NORMAL, IDC_SEARCH_REGEX,
                             s.regex                  ? IDC_SEARCH_REGEX
                             : s.transformBackslashes ? IDC_SEARCH_EXTENDED
                                                      : IDC_SEARCH_NORMAL);
            check(IDC_SEARCH_TRANSPARENT, s.transparent);
            dialog->transparentAlways = dialog->owner->settings.ReadString(L"Search", L"TransparentAlways") == L"1";
            const auto alpha = dialog->owner->settings.ReadString(L"Search", L"Opacity", L"180");
            dialog->opacity = std::clamp(_wtoi(alpha.c_str()), 50, 255);
            CheckRadioButton(window, IDC_SEARCH_TRANSPARENT_LOST, IDC_SEARCH_TRANSPARENT_ALWAYS,
                             dialog->transparentAlways ? IDC_SEARCH_TRANSPARENT_ALWAYS : IDC_SEARCH_TRANSPARENT_LOST);
            SendDlgItemMessageW(window, IDC_SEARCH_OPACITY, TBM_SETRANGE, TRUE, MAKELPARAM(50, 255));
            SendDlgItemMessageW(window, IDC_SEARCH_OPACITY, TBM_SETPOS, TRUE, dialog->opacity);
            dialog->Localize();
            dialog->UpdateTransparency();
            check(IDC_FINDALLBOOKMARK, s.bookmarkMatches);
            check(IDC_SEARCH_PURGE, true);
            check(IDC_SEARCH_RECURSIVE, true);
            for (const auto* mask : {L"*.*", L"*.txt", L"*.cpp;*.h", L"*.csv"})
            {
                SendDlgItemMessageW(window, IDC_SEARCH_FILTER, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(mask));
            }
            SetDlgItemTextW(window, IDC_SEARCH_FILTER, L"*.*");
            auto directory =
                dialog->document->path.empty() ? std::filesystem::current_path() : dialog->document->path.parent_path();
            SendDlgItemMessageW(window, IDC_SEARCH_DIRECTORY, CB_ADDSTRING, 0,
                                reinterpret_cast<LPARAM>(directory.c_str()));
            SetDlgItemTextW(window, IDC_SEARCH_DIRECTORY, directory.c_str());
            if (dialog->hasSavedPosition)
            {
                SetWindowPos(window, nullptr, dialog->savedPosition.left, dialog->savedPosition.top, 0, 0,
                             SWP_NOSIZE | SWP_NOZORDER);
            }
            else
            {
                CenterWindow(window, dialog->owner->m_hWnd);
            }
            RECT client{};
            GetClientRect(window, &client);
            dialog->layoutWidth = client.right;
            dialog->layoutHeight = client.bottom;
            dialog->controls.clear();
            for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            {
                RECT r{};
                GetWindowRect(child, &r);
                MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&r), 2);
                int id = GetDlgCtrlID(child);
                bool stretch = id == IDC_FINDTEXT || id == IDC_REPLACETEXT || id == IDC_SEARCH_DIRECTORY ||
                               id == IDC_SEARCH_FILTER || id == IDC_SEARCH_TABS || id == IDC_SEARCH_STATUS;
                bool right = id == IDC_SEARCH_SWAP || id == IDC_SEARCH_FILTER_HELP || id == IDC_SEARCH_BROWSE ||
                             id == IDC_SEARCH_CURRENT_DIRECTORY || (!stretch && r.left > client.right * 2 / 3);
                dialog->controls.push_back({child, r, right, stretch});
            }
            dialog->SetPage(dialog->page);
            return TRUE;
        }
        if (!dialog)
        {
            return FALSE;
        }
        if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(w) == IDCANCEL))
        {
            dialog->Close();
            return TRUE;
        }
        if (message == WM_NCDESTROY)
        {
            if (dialog->ordinaryTask)
            {
                dialog->FinishSearch(true, false);
            }
            if (dialog->fileRunning)
            {
                dialog->FinishFiles(true, false);
            }
            dialog->hwnd = nullptr;
            dialog->document = nullptr;
            return FALSE;
        }
        if (message == ContinueOrdinarySearch)
        {
            if (dialog->ordinaryTask && dialog->ordinaryTask->token == w)
            {
                // Posted work must let queued input and paint run before continuing.
                if (HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)))
                {
                    dialog->ordinaryTask->yielding = true;
                }
                else
                {
                    dialog->ContinueSearch();
                }
            }
            return TRUE;
        }
        if (message == FileSearchNotifyMessage)
        {
            if (dialog->fileRunning && w == static_cast<WPARAM>(dialog->fileGeneration))
            {
                // Defer posted wakeup through a timer when input or paint is pending so Win32 drains them first.
                if (HIWORD(GetQueueStatus(QS_INPUT | QS_PAINT)))
                {
                    dialog->fileYielding = true;
                    dialog->UpdateFilePollTimer();
                }
                else
                {
                    dialog->FileStep();
                }
            }
            return TRUE;
        }
        if (message == WM_TIMER && w == 3)
        {
            if (dialog->ordinaryTask && (dialog->ordinaryTask->mapped || dialog->ordinaryTask->yielding))
            {
                dialog->ordinaryTask->yielding = false;
                dialog->ContinueSearch();
            }
            return TRUE;
        }
        if (message == WM_TIMER && w == 2)
        {
            auto found = std::find_if(dialog->owner->documents.begin(), dialog->owner->documents.end(),
                                      [&](const auto& d)
                                      {
                                          return d->searchIdentity == dialog->pendingIdentity;
                                      });
            if (found == dialog->owner->documents.end() || !(*found)->FastView())
            {
                KillTimer(window, 2);
                return TRUE;
            }
            if (!(*found)->fastView->Busy())
            {
                KillTimer(window, 2);
                if (dialog->document == found->get())
                {
                    dialog->Status(files::FromUtf8((*found)->fastView->Status()));
                }
            }
            return TRUE;
        }
        if (message == WM_TIMER && w == FilePollTimer)
        {
            dialog->FileStep();
            return TRUE;
        }
        if (message == WM_ACTIVATE)
        {
            dialog->active = LOWORD(w) != WA_INACTIVE;
            dialog->UpdateTransparency();
        }
        if (message == WM_HSCROLL && reinterpret_cast<HWND>(l) == GetDlgItem(window, IDC_SEARCH_OPACITY))
        {
            dialog->opacity = static_cast<int>(SendDlgItemMessageW(window, IDC_SEARCH_OPACITY, TBM_GETPOS, 0, 0));
            dialog->UpdateTransparency();
            return TRUE;
        }
        if (message == WM_GETMINMAXINFO && dialog->layoutWidth)
        {
            RECT r{}, c{}, units{0, 0, 0, CollapsedHeight};
            GetWindowRect(window, &r);
            GetClientRect(window, &c);
            MapDialogRect(window, &units);
            auto* bounds = reinterpret_cast<MINMAXINFO*>(l);
            bounds->ptMinTrackSize = {dialog->layoutWidth + r.right - r.left - c.right,
                                      (dialog->expanded ? dialog->layoutHeight : units.bottom) + r.bottom - r.top -
                                          c.bottom};
            bounds->ptMaxTrackSize.y = bounds->ptMinTrackSize.y;
            return TRUE;
        }
        if (message == WM_SIZE && dialog->layoutWidth)
        {
            dialog->Layout();
            return TRUE;
        }
        if (message == WM_NOTIFY)
        {
            const auto* n = reinterpret_cast<NMHDR*>(l);
            if (n->idFrom == IDC_REGEXPHELP && (n->code == NM_CLICK || n->code == NM_RETURN))
            {
                MessageBoxW(window, UiText(IDS_REGEXPHELP), UiText(IDS_APPTITLE), MB_OK | MB_ICONINFORMATION);
                return TRUE;
            }
            if (n->idFrom == IDC_SEARCH_SWAP && n->code == BCN_DROPDOWN)
            {
                HMENU menu = CreatePopupMenu();
                AppendMenuW(menu, MF_STRING, IDC_SEARCH_SWAP,
                            dialog->Chinese() ? UiText(IDS_UI_SWAP_FIND_AND_REPLACE) : L"Swap Find and Replace");
                AppendMenuW(menu, MF_STRING, IDC_SEARCH_COPY_FIND,
                            dialog->Chinese() ? UiText(IDS_UI_COPY_FIND_TO_REPLACE) : L"Copy Find to Replace");
                AppendMenuW(menu, MF_STRING, IDC_SEARCH_COPY_REPLACE,
                            dialog->Chinese() ? UiText(IDS_UI_COPY_REPLACE_TO_FIND) : L"Copy Replace to Find");
                RECT r{};
                GetWindowRect(n->hwndFrom, &r);
                int selected =
                    TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, r.left, r.bottom, 0, window, nullptr);
                DestroyMenu(menu);
                if (selected)
                {
                    SendMessageW(window, WM_COMMAND, selected, 0);
                }
                return TRUE;
            }
            if (n->idFrom == IDC_SEARCH_TABS && n->code == TCN_SELCHANGE)
            {
                dialog->ReadFields();
                dialog->SetPage(TabCtrl_GetCurSel(n->hwndFrom));
                return TRUE;
            }
        }
        if (message != WM_COMMAND)
        {
            return FALSE;
        }
        int id = LOWORD(w);
        if (id == IDC_SEARCH_TRANSPARENT || id == IDC_SEARCH_TRANSPARENT_LOST || id == IDC_SEARCH_TRANSPARENT_ALWAYS)
        {
            dialog->transparentAlways = IsDlgButtonChecked(window, IDC_SEARCH_TRANSPARENT_ALWAYS) == BST_CHECKED;
            dialog->UpdateTransparency();
            return TRUE;
        }
        if (id == IDC_SEARCH_EXPAND)
        {
            dialog->ReadFields();
            dialog->expanded = !dialog->expanded;
            dialog->SetPage(dialog->page);
            return TRUE;
        }
        if (id == IDC_SEARCH_SWAP || id == IDC_SEARCH_COPY_FIND || id == IDC_SEARCH_COPY_REPLACE)
        {
            const auto find = Field(window, IDC_FINDTEXT), replacement = Field(window, IDC_REPLACETEXT);
            if (id != IDC_SEARCH_COPY_FIND)
            {
                SetDlgItemTextW(window, IDC_FINDTEXT, replacement.c_str());
            }
            if (id != IDC_SEARCH_COPY_REPLACE)
            {
                SetDlgItemTextW(window, IDC_REPLACETEXT, find.c_str());
            }
            return TRUE;
        }
        if (id == IDC_SEARCH_CURRENT_DIRECTORY)
        {
            auto* target = dialog->owner->Active();
            const auto path =
                target && !target->path.empty() ? target->path.parent_path() : std::filesystem::current_path();
            SetDlgItemTextW(window, IDC_SEARCH_DIRECTORY, path.c_str());
            return TRUE;
        }
        if (id == IDC_SEARCH_FILTER_HELP)
        {
            MessageBoxW(window,
                        dialog->Chinese()
                            ? UiText(IDS_UI_USE_AND_TO_MATCH_FILE_NAMES_SEPARATE_MULTIPLE_FILTERS_WITH_SEMICO)
                            : L"Use * and ? to match file names. Separate multiple patterns with semicolons or spaces, "
                              L"for example *.cpp;*.h.",
                        dialog->Chinese() ? UiText(IDS_UI_FILE_FILTERS) : L"File filters", MB_OK | MB_ICONINFORMATION);
            return TRUE;
        }
        if (id == IDC_SEARCH_BROWSE)
        {
            IFileDialog* picker = nullptr;
            if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker))))
            {
                picker->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
                if (SUCCEEDED(picker->Show(window)))
                {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(picker->GetResult(&item)))
                    {
                        PWSTR path = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)))
                        {
                            SetDlgItemTextW(window, IDC_SEARCH_DIRECTORY, path);
                            CoTaskMemFree(path);
                        }
                        item->Release();
                    }
                }
                picker->Release();
            }
            return TRUE;
        }
        if (id == IDACC_FIND || id == IDACC_REPLACE)
        {
            dialog->ReadFields();
            dialog->SetPage(id == IDACC_REPLACE ? 1 : 0);
            SetFocus(GetDlgItem(window, IDC_FINDTEXT));
            return TRUE;
        }
        if (id == IDACC_FINDNEXT)
        {
            id = IDOK;
        }
        if (id == IDACC_FINDPREV)
        {
            id = IDC_FINDPREV;
        }
        if (id == IDACC_REPLACENEXT)
        {
            id = IDC_REPLACE;
        }
        switch (id)
        {
        case IDOK:
        case IDC_FINDPREV:
        case IDC_REPLACE:
        case IDC_REPLACEALL:
        case IDC_FINDALL:
        case IDC_SEARCH_COUNT:
        case IDC_SEARCH_ALL_OPEN:
        case IDC_SEARCH_REPLACE_OPEN:
        case IDC_SEARCH_MARK:
        case IDC_SEARCH_CLEAR_MARK:
        case IDC_SEARCH_FILES:
        case IDC_SEARCH_REPLACE_FILES:
            dialog->Execute(id);
            return TRUE;
        }
    }
    catch (const std::exception& error)
    {
        if (dialog)
        {
            if (dialog->ordinaryTask)
            {
                dialog->FinishSearch(true);
            }
            if (dialog->fileRunning)
            {
                dialog->FinishFiles(true);
            }
            dialog->Status(files::FromUtf8(error.what()));
        }
        return TRUE;
    }
    return FALSE;
}
