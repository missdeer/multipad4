#include "SimdGraphics.h"
// Document-scoped adaptations of operations dispatched by notepad4 Edit.cpp.
// See THIRD_PARTY.md for the pinned upstream authors and license.
#include "EditAdvanced.h"
#include "AppSettings.h"
#include "DialogResizeGrip.h"
#include "../../3rdparty/notepad4/src/EditLexer.h"
#include "EditCaseMapping.h"
#include "EditClipboard.h"
#include "EditComments.h"
#include "EditEncodingName.h"
#include "EditNumbers.h"
#include "EditRichText.h"
#include "EditSelection.h"
#include "EditWhitespace.h"
#include "SimdText.h"
#include "StyleManager.h"
#include "resource.h"
#include <cctype>
#include <charconv>
#include <chrono>
#include <climits>
#include <ctime>
#include <cwctype>
#include <random>
#include <set>
#include <stdexcept>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#ifdef MULTIPAD4_TRANSFORM_TEST
#include "../../tests/hooks/EditAdvanced.cpp.01.inc"
#else
#define TRANSFORM_WIDE(value) files::FromUtf8(value)
#endif
namespace
{
struct Range
{
    LRESULT start, end;
};
Range Selection(EditorDocument& d, bool lines = false)
{
    Range r{d.Send(SCI_GETSELECTIONSTART), d.Send(SCI_GETSELECTIONEND)};
    if (lines)
    {
        if (r.start == r.end)
        {
            return {0, d.Send(SCI_GETLENGTH)};
        }
        auto first = d.Send(SCI_LINEFROMPOSITION, r.start), last = d.Send(SCI_LINEFROMPOSITION, r.end);
        if (last > first && r.end == d.Send(SCI_POSITIONFROMLINE, last))
        {
            --last;
        }
        r.start = d.Send(SCI_POSITIONFROMLINE, first);
        r.end = last + 1 < d.Send(SCI_GETLINECOUNT) ? d.Send(SCI_POSITIONFROMLINE, last + 1) : d.Send(SCI_GETLENGTH);
    }
    return r;
}
std::string Text(EditorDocument& d, Range r)
{
#ifdef MULTIPAD4_TRANSFORM_TEST
#include "../../tests/hooks/EditAdvanced.cpp.02.inc"
#endif
    return d.Range(r.start, r.end - r.start);
}
void Replace(EditorDocument& d, Range r, const std::string& text)
{
    d.Send(SCI_BEGINUNDOACTION);
    d.Send(SCI_SETTARGETRANGE, r.start, r.end);
    d.Send(SCI_REPLACETARGET, text.size(), reinterpret_cast<LPARAM>(text.data()));
    d.Send(SCI_SETSEL, r.start, r.start + text.size());
    d.Send(SCI_ENDUNDOACTION);
}
void Enclose(EditorDocument& document, Range range, const std::string& prefix, const std::string& suffix)
{
    if (prefix.empty() && suffix.empty())
    {
        return;
    }
    const auto oldCaret = document.Send(SCI_GETCURRENTPOS), oldAnchor = document.Send(SCI_GETANCHOR);
    Replace(document, range, prefix + Text(document, range) + suffix);
    const auto start = range.start + static_cast<LRESULT>(prefix.size()),
               end = range.end + static_cast<LRESULT>(prefix.size());
    document.Send(SCI_SETSEL, oldCaret < oldAnchor ? end : start, oldCaret < oldAnchor ? start : end);
}
void PadDocumentLines(EditorDocument& document)
{
    const auto start = document.Send(SCI_GETSELECTIONSTART), end = document.Send(SCI_GETSELECTIONEND);
    const auto caret = document.Send(SCI_GETCURRENTPOS), anchor = document.Send(SCI_GETANCHOR);
    const bool rectangular = document.Send(SCI_SELECTIONISRECTANGLE) != 0;
    const auto caretLine = document.Send(SCI_LINEFROMPOSITION, caret),
               anchorLine = document.Send(SCI_LINEFROMPOSITION, anchor);
    const auto caretColumn = document.Send(SCI_GETCOLUMN, caret), anchorColumn = document.Send(SCI_GETCOLUMN, anchor);
    auto first = document.Send(SCI_LINEFROMPOSITION, start), last = document.Send(SCI_LINEFROMPOSITION, end);
    const bool multipleLines = first != last;
    bool reduced = false;
    if (rectangular || first == last)
    {
        first = 0;
        last = document.Send(SCI_GETLINECOUNT) - 1;
    }
    else if (end <= document.Send(SCI_POSITIONFROMLINE, last))
    {
        --last;
        reduced = true;
    }
    const auto nextMarked = document.Send(SCI_MARKERNEXT, (std::max)(LRESULT(0), first - 1), -1);
    const bool hasMarkers = nextMarked >= 0 && nextMarked <= last + 1;
    if (!hasMarkers && !rectangular && last > first && document.Send(SCI_GETSELECTIONS) <= 1)
    {
        const auto rStart = document.Send(SCI_POSITIONFROMLINE, first);
        const auto rEnd = document.Send(SCI_GETLINEENDPOSITION, last);
        const auto source = document.Range(static_cast<size_t>(rStart), static_cast<size_t>(rEnd - rStart));
        if (simd::IsValidUtf8(source))
        {
            const auto tabWidth = static_cast<size_t>(max<LRESULT>(1, document.Send(SCI_GETTABWIDTH)));
            struct PadLine
            {
                std::string_view text, eol;
                size_t column;
            };
            std::vector<PadLine> padLines;
            padLines.reserve(static_cast<size_t>(last - first + 1));
            size_t width = 0;
            size_t pos = 0;
            while (pos < source.size())
            {
                const auto eolPos = source.find_first_of("\r\n", pos);
                if (eolPos == std::string::npos)
                {
                    const std::string_view lineText(source.data() + pos, source.size() - pos);
                    const size_t col = simd::MeasureUtf8(lineText, 0, tabWidth).column;
                    width = (std::max)(width, col);
                    padLines.push_back({lineText, {}, col});
                    break;
                }
                size_t next = eolPos + 1;
                if (source[eolPos] == '\r' && next < source.size() && source[next] == '\n')
                {
                    ++next;
                }
                const std::string_view lineText(source.data() + pos, eolPos - pos);
                const std::string_view lineEol(source.data() + eolPos, next - eolPos);
                const size_t col = simd::MeasureUtf8(lineText, 0, tabWidth).column;
                width = (std::max)(width, col);
                padLines.push_back({lineText, lineEol, col});
                pos = next;
            }
            if (source.empty() || source.back() == '\r' || source.back() == '\n')
            {
                padLines.push_back({{}, {}, 0});
            }
            size_t extraSpaces = 0;
            for (const auto& item : padLines)
            {
                extraSpaces += width - item.column;
            }
            if (extraSpaces > 0)
            {
                LRESULT caretDelta = 0, anchorDelta = 0;
                std::string out;
                out.reserve(source.size() + extraSpaces);
                size_t localOffset = 0;
                for (const auto& item : padLines)
                {
                    out.append(item.text);
                    const size_t pad = width - item.column;
                    if (pad > 0)
                    {
                        out.append(pad, ' ');
                        if (!multipleLines)
                        {
                            const LRESULT insPos = rStart + static_cast<LRESULT>(localOffset + item.text.size());
                            if (insPos < caret)
                            {
                                caretDelta += static_cast<LRESULT>(pad);
                            }
                            if (insPos < anchor)
                            {
                                anchorDelta += static_cast<LRESULT>(pad);
                            }
                        }
                    }
                    out.append(item.eol);
                    localOffset += item.text.size() + item.eol.size();
                }
                document.Send(SCI_BEGINUNDOACTION);
                document.Send(SCI_SETTARGETRANGE, rStart, rEnd);
                document.Send(SCI_REPLACETARGET, out.size(), reinterpret_cast<LPARAM>(out.data()));
                if (!multipleLines)
                {
                    document.Send(SCI_SETSEL, anchor + anchorDelta, caret + caretDelta);
                }
                document.Send(SCI_ENDUNDOACTION);
            }
            if (multipleLines)
            {
                auto low = document.Send(SCI_POSITIONFROMLINE, first),
                     high = document.Send(reduced ? SCI_POSITIONFROMLINE : SCI_GETLINEENDPOSITION,
                                          reduced ? last + 1 : last);
                document.Send(SCI_SETSEL, caret < anchor ? high : low, caret < anchor ? low : high);
            }
            return;
        }
    }
    LRESULT width = 0;
    for (auto line = first; line <= last; ++line)
    {
        auto position = document.Send(rectangular ? SCI_GETLINESELENDPOSITION : SCI_GETLINEENDPOSITION, line);
        if (position >= 0)
        {
            width = max(width, document.Send(SCI_GETCOLUMN, position, line));
        }
    }
    std::string padding(static_cast<size_t>(width), ' ');
    document.Send(SCI_BEGINUNDOACTION);
    for (auto line = last; line >= first; --line)
    {
        auto position = document.Send(SCI_GETLINEENDPOSITION, line);
        if (rectangular)
        {
            auto selectedEnd = document.Send(SCI_GETLINESELENDPOSITION, line);
            if (selectedEnd < 0 || position > selectedEnd)
            {
                if (line == 0)
                {
                    break;
                }
                continue;
            }
        }
        auto count = width - document.Send(SCI_GETCOLUMN, position, line);
        if (count > 0)
        {
            document.Send(SCI_SETTARGETRANGE, position, position);
            document.Send(SCI_REPLACETARGET, count, reinterpret_cast<LPARAM>(padding.data()));
        }
        if (line == 0)
        {
            break;
        }
    }
    document.Send(SCI_ENDUNDOACTION);
    if (rectangular)
    {
        document.Send(SCI_SETRECTANGULARSELECTIONCARET, document.Send(SCI_FINDCOLUMN, caretLine, caretColumn));
        document.Send(SCI_SETRECTANGULARSELECTIONANCHOR, document.Send(SCI_FINDCOLUMN, anchorLine, anchorColumn));
    }
    else if (multipleLines)
    {
        auto low = document.Send(SCI_POSITIONFROMLINE, first),
             high = document.Send(reduced ? SCI_POSITIONFROMLINE : SCI_GETLINEENDPOSITION, reduced ? last + 1 : last);
        document.Send(SCI_SETSEL, caret < anchor ? high : low, caret < anchor ? low : high);
    }
}
std::string Eol(EditorDocument& d)
{
    auto e = d.Send(SCI_GETEOLMODE);
    return e == SC_EOL_CRLF ? "\r\n" : e == SC_EOL_LF ? "\n" : "\r";
}
struct LineView
{
    std::string_view text, eol;
};
std::vector<LineView> Lines(std::string_view text)
{
#ifdef MULTIPAD4_TRANSFORM_TEST
#include "../../tests/hooks/EditAdvanced.cpp.03.inc"
#endif
    std::vector<LineView> lines;
    size_t pos = 0;
    while (pos < text.size())
    {
        auto end = text.find_first_of("\r\n", pos);
        if (end == std::string_view::npos)
        {
            lines.push_back({text.substr(pos), {}});
            break;
        }
        size_t next = end + 1;
        if (text[end] == '\r' && next < text.size() && text[next] == '\n')
        {
            ++next;
        }
        lines.push_back({text.substr(pos, end - pos), text.substr(end, next - end)});
        pos = next;
    }
    return lines;
}
struct Utf8Profile
{
    bool validUtf8 = false;
    bool ascii = false;
    bool hasHighBmp = false;
    bool hasSupplementary = false;
};
Utf8Profile InspectUtf8(std::string_view text, bool checkOrderConflict) noexcept
{
    Utf8Profile profile;
    if (simd::IsAscii(text))
    {
        profile.validUtf8 = true;
        profile.ascii = true;
        return profile;
    }
    if (!simd::IsValidUtf8(text))
    {
        return profile;
    }
    profile.validUtf8 = true;
    if (checkOrderConflict)
    {
        for (unsigned char b : text)
        {
            if (b >= 0xEE)
            {
                if (b <= 0xEF)
                {
                    profile.hasHighBmp = true;
                }
                else
                {
                    profile.hasSupplementary = true;
                }
                if (profile.hasHighBmp && profile.hasSupplementary)
                {
                    break;
                }
            }
        }
    }
    return profile;
}
size_t Utf16LengthFromValidUtf8(std::string_view text) noexcept
{
    size_t units = 0;
    for (unsigned char b : text)
    {
        units += ((b & 0xC0) != 0x80) + (b >= 0xF0);
    }
    return units;
}
std::string_view SliceFromColumnUtf8(std::string_view text, LRESULT target, int tab) noexcept
{
    size_t pos = 0;
    LRESULT column = 0;
    while (pos < text.size() && column < target)
    {
        const auto b = static_cast<unsigned char>(text[pos]);
        if (b == '\t')
        {
            const auto next = column + tab - column % tab;
            if (next > target)
            {
                break;
            }
            column = next;
            ++pos;
        }
        else
        {
            ++column;
            const size_t step = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
            pos = (std::min)(pos + step, text.size());
        }
    }
    return text.substr(pos);
}
bool Blank(std::string_view text) noexcept
{
    return text.find_first_not_of(" \t") == std::string_view::npos;
}
std::string_view TrimLeftView(std::string_view text) noexcept
{
    const auto p = text.find_first_not_of(" \t");
    return p == std::string_view::npos ? std::string_view{} : text.substr(p);
}
std::string_view TrimRightView(std::string_view text) noexcept
{
    const auto p = text.find_last_not_of(" \t");
    return p == std::string_view::npos ? std::string_view{} : text.substr(0, p + 1);
}
std::string Clipboard(HWND owner)
{
    std::wstring text;
    if (!OpenEditClipboard(owner))
    {
        throw std::runtime_error("Cannot read clipboard text; document retained.");
    }
    auto memory = GetClipboardData(CF_UNICODETEXT);
    if (memory)
    {
        auto* data = static_cast<const wchar_t*>(GlobalLock(memory));
        if (data)
        {
            text = data;
            GlobalUnlock(memory);
        }
    }
    CloseClipboard();
    return files::ToUtf8(text);
}
void Copy(EditorDocument& d, const std::string& text)
{
    d.Send(SCI_COPYTEXT, text.size(), reinterpret_cast<LPARAM>(text.data()));
}
constexpr UINT cases[] = {IDM_EDIT_CHAR2HEX,   IDM_EDIT_HEX2CHAR,     IDM_EDIT_ESCAPECCHARS, IDM_EDIT_UNESCAPECCHARS,
                          IDM_EDIT_INVERTCASE, IDM_EDIT_SENTENCECASE, IDM_EDIT_TITLECASE};
constexpr UINT transformations[] = {IDM_EDIT_TRIMLINES,
                                    IDM_EDIT_TRIMLEAD,
                                    IDM_EDIT_STRIP1STCHAR,
                                    IDM_EDIT_STRIPLASTCHAR,
                                    IDM_EDIT_COMPRESSWS,
                                    IDM_EDIT_MERGEBLANKLINES,
                                    IDM_EDIT_REMOVEBLANKLINES,
                                    IDM_EDIT_MERGEDUPLICATELINE,
                                    IDM_EDIT_REMOVEDUPLICATELINE,
                                    IDM_EDIT_PADWITHSPACES,
                                    IDM_EDIT_CONVERTTABS,
                                    IDM_EDIT_CONVERTTABS2,
                                    IDM_EDIT_CONVERTSPACES,
                                    IDM_EDIT_CONVERTSPACES2,
                                    IDM_EDIT_JOINLINES,
                                    IDM_EDIT_JOINLINESEX,
                                    IDM_EDIT_SPLITLINES,
                                    IDM_EDIT_SORTLINES,
                                    IDM_EDIT_MODIFYLINES,
                                    IDM_EDIT_ENCLOSESELECTION,
                                    IDM_EDIT_INSERT_XMLTAG,
                                    IDM_EDIT_ALIGN,
                                    IDM_EDIT_COLUMNWRAP,
                                    IDM_EDIT_SWAP,
                                    IDM_EDIT_LINECOMMENT,
                                    IDM_EDIT_STREAMCOMMENT,
                                    IDM_EDIT_NUM2BIN,
                                    IDM_EDIT_NUM2OCT,
                                    IDM_EDIT_NUM2DEC,
                                    IDM_EDIT_NUM2HEX,
                                    CMD_ENCLOSE_TRIPLE_SQ,
                                    CMD_ENCLOSE_TRIPLE_DQ,
                                    CMD_ENCLOSE_TRIPLE_BT,
                                    CMD_INCREASENUM,
                                    CMD_DECREASENUM};
constexpr UINT insertions[] = {IDM_EDIT_INSERT_GUID,         IDM_EDIT_INSERT_ENCODING,     IDM_EDIT_INSERT_SHORTDATE,
                               IDM_EDIT_INSERT_LONGDATE,     IDM_EDIT_INSERT_LOC_DATE,     IDM_EDIT_INSERT_LOC_DATETIME,
                               IDM_EDIT_INSERT_UTC_DATETIME, IDM_EDIT_INSERT_TIMESTAMP,    IDM_EDIT_INSERT_TIMESTAMP_MS,
                               IDM_EDIT_INSERT_TIMESTAMP_US, IDM_EDIT_INSERT_TIMESTAMP_NS, IDM_EDIT_INSERT_FILENAME,
                               IDM_EDIT_INSERT_PATHNAME,     CMD_INSERTFILENAME_NOEXT};
std::wstring Field(HWND window, int id)
{
    int length = GetWindowTextLengthW(GetDlgItem(window, id));
    std::wstring value(length + 1, L'\0');
    GetDlgItemTextW(window, id, value.data(), length + 1);
    value.resize(length);
    return value;
}
struct Options
{
    UINT resource = 0;
    std::string prefix, suffix;
    bool skip = false;
    int order = IDC_SORT_ASC, align = IDC_ALIGN_LEFT, column = 80;
    bool merge = false, remove = false, unique = false, ignoreCase = false, logical = false, group = false;
    bool columnSort = false, xml = false;
    int layoutWidth = 0, layoutHeight = 0;
    struct Control
    {
        HWND window;
        RECT rectangle;
        bool right, stretch, lower, editor;
    };
    std::vector<Control> controls;
};
std::map<UINT, Options> savedOptions;
std::set<UINT> dirtyEditResources;
INT_PTR CALLBACK OptionsProc(HWND window, UINT message, WPARAM w, LPARAM l)
{
    auto* o = reinterpret_cast<Options*>(GetWindowLongPtrW(window, DWLP_USER));
    if (message == WM_INITDIALOG)
    {
        o = reinterpret_cast<Options*>(l);
        SetWindowLongPtrW(window, DWLP_USER, l);
        if (o->resource == IDD_SORT)
        {
            CheckRadioButton(window, IDC_SORT_NONE, IDC_SORT_SHUFFLE, o->order);
            CheckDlgButton(window, IDC_SORT_COLUMN, o->columnSort ? BST_CHECKED : BST_UNCHECKED);
            for (const auto& setting : {std::pair{IDC_SORT_MERGE_DUP, o->merge},
                                        {IDC_SORT_REMOVE_DUP, o->remove},
                                        {IDC_SORT_REMOVE_UNIQUE, o->unique},
                                        {IDC_SORT_IGNORE_CASE, o->ignoreCase},
                                        {IDC_SORT_LOGICAL_NUMBER, o->logical},
                                        {IDC_SORT_GROUPBY_FILE_TYPE, o->group}})
            {
                CheckDlgButton(window, setting.first, setting.second ? BST_CHECKED : BST_UNCHECKED);
            }
        }
        else if (o->resource == IDD_ALIGN)
        {
            CheckRadioButton(window, IDC_ALIGN_LEFT, IDC_ALIGN_JUSTIFY_PAR, o->align);
        }
        else if (o->resource == IDD_COLUMNWRAP)
        {
            SetDlgItemInt(window, IDC_COLUMNWRAP, o->column, FALSE);
        }
        else
        {
            SetDlgItemTextW(window, IDC_MODIFY_LINE_PREFIX, TRANSFORM_WIDE(o->prefix).c_str());
            SetDlgItemTextW(window, IDC_MODIFY_LINE_APPEND, TRANSFORM_WIDE(o->suffix).c_str());
            CheckDlgButton(window, IDC_MODIFY_LINE_SKIP_EMPTY, o->skip ? BST_CHECKED : BST_UNCHECKED);
        }
        CenterWindow(window, GetParent(window));
        if (o->resource == IDD_MODIFYLINES || o->resource == IDD_ENCLOSESELECTION || o->resource == IDD_INSERTTAG)
        {
            PositionDialogResizeGrip(window, IDC_RESIZEGRIP2);
            RECT client{};
            GetClientRect(window, &client);
            o->layoutWidth = client.right;
            o->layoutHeight = client.bottom;
            for (HWND child = GetWindow(window, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT))
            {
                RECT rectangle{};
                GetWindowRect(child, &rectangle);
                MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&rectangle), 2);
                int id = GetDlgCtrlID(child);
                bool editor = id == IDC_MODIFY_LINE_PREFIX || id == IDC_MODIFY_LINE_APPEND;
                bool lower = rectangle.top > client.bottom / 2;
                o->controls.push_back({child, rectangle, id == IDOK || id == IDCANCEL, editor, lower, editor});
            }
        }
        return TRUE;
    }
    if (o && message == WM_GETMINMAXINFO && o->layoutWidth)
    {
        auto* bounds = reinterpret_cast<MINMAXINFO*>(l);
        RECT frame{}, client{};
        GetWindowRect(window, &frame);
        GetClientRect(window, &client);
        bounds->ptMinTrackSize = {o->layoutWidth + frame.right - frame.left - client.right,
                                  o->layoutHeight + frame.bottom - frame.top - client.bottom};
        return TRUE;
    }
    if (o && message == WM_SIZE && o->layoutWidth)
    {
        int dx = LOWORD(l) - o->layoutWidth, dy = HIWORD(l) - o->layoutHeight;
        for (const auto& control : o->controls)
        {
            auto rectangle = control.rectangle;
            if (control.right)
            {
                OffsetRect(&rectangle, dx, 0);
            }
            if (control.stretch)
            {
                rectangle.right += dx;
            }
            if (control.editor)
            {
                if (GetDlgCtrlID(control.window) == IDC_MODIFY_LINE_APPEND)
                {
                    OffsetRect(&rectangle, 0, dy / 2);
                }
                rectangle.bottom += dy / 2;
            }
            else if (GetDlgCtrlID(control.window) == IDC_MODIFY_LINE_TIP2)
            {
                OffsetRect(&rectangle, 0, dy / 2);
            }
            else if (control.lower)
            {
                OffsetRect(&rectangle, 0, dy);
            }
            SetWindowPos(control.window, nullptr, rectangle.left, rectangle.top, rectangle.right - rectangle.left,
                         rectangle.bottom - rectangle.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        PositionDialogResizeGrip(window, IDC_RESIZEGRIP2);
        return TRUE;
    }
    if (message == WM_CLOSE || (message == WM_COMMAND && LOWORD(w) == IDCANCEL))
    {
        EndDialog(window, IDCANCEL);
        return TRUE;
    }
    if (message == WM_NOTIFY && o)
    {
        auto* notification = reinterpret_cast<NMHDR*>(l);
        if (notification->code == NM_CLICK || notification->code == NM_RETURN)
        {
            const wchar_t* token = nullptr;
            switch (notification->idFrom)
            {
            case IDC_MODIFY_LINE_DLN_NP:
                token = L"$(L)";
                break;
            case IDC_MODIFY_LINE_DLN_ZP:
                token = L"$(0L)";
                break;
            case IDC_MODIFY_LINE_CN_NP:
                token = L"$(N)";
                break;
            case IDC_MODIFY_LINE_CN_ZP:
                token = L"$(0N)";
                break;
            case IDC_MODIFY_LINE_ZCN_NP:
                token = L"$(I)";
                break;
            case IDC_MODIFY_LINE_ZCN_ZP:
                token = L"$(0I)";
                break;
            }
            if (token)
            {
                auto target = GetDlgItem(window, IDC_MODIFY_LINE_PREFIX);
                SendMessageW(target, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(token));
                SetFocus(target);
                return TRUE;
            }
        }
    }
    if (message != WM_COMMAND || !o)
    {
        return FALSE;
    }
    if (o->resource == IDD_INSERTTAG && LOWORD(w) == IDC_MODIFY_LINE_PREFIX && HIWORD(w) == EN_CHANGE)
    {
        auto tag = Field(window, IDC_MODIFY_LINE_PREFIX);
        std::wstring closing;
        auto start = tag.find(L'<');
        if (start != std::wstring::npos)
        {
            ++start;
            auto end = start;
            auto tagCharacter = [](wchar_t c)
            {
                return (c >= L'A' && c <= L'Z') || (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L':' ||
                       c == L'_' || c == L'-' || c == L'.';
            };
            while (end < tag.size() && tagCharacter(tag[end]))
            {
                ++end;
            }
            auto bracket = tag.find(L'>', end);
            if (end > start && bracket != std::wstring::npos && bracket > 0 && tag[bracket - 1] != L'/')
            {
                auto name = tag.substr(start, end - start), lower = name;
                for (auto& character : lower)
                {
                    if (character >= L'A' && character <= L'Z')
                    {
                        character += L'a' - L'A';
                    }
                }
                const std::string voidTags = " area base basefont br col command embed frame hr img input isindex "
                                             "keygen link meta param source track wbr ";
                if (o->xml || voidTags.find(" " + simd::NarrowAsciiTag(lower) + " ") == std::string::npos)
                {
                    closing = L"</" + name + L">";
                }
            }
        }
        SetDlgItemTextW(window, IDC_MODIFY_LINE_APPEND, closing.c_str());
        return TRUE;
    }
    if (LOWORD(w) != IDOK)
    {
        return FALSE;
    }
    try
    {
        o->prefix = files::ToUtf8(Field(window, IDC_MODIFY_LINE_PREFIX));
        o->suffix = files::ToUtf8(Field(window, IDC_MODIFY_LINE_APPEND));
        o->skip = IsDlgButtonChecked(window, IDC_MODIFY_LINE_SKIP_EMPTY) == BST_CHECKED;
        for (int id : {IDC_SORT_NONE, IDC_SORT_ASC, IDC_SORT_DESC, IDC_SORT_SHUFFLE})
        {
            if (IsDlgButtonChecked(window, id))
            {
                o->order = id;
            }
        }
        for (int id : {IDC_ALIGN_LEFT, IDC_ALIGN_RIGHT, IDC_ALIGN_CENTER, IDC_ALIGN_JUSTIFY, IDC_ALIGN_JUSTIFY_PAR})
        {
            if (IsDlgButtonChecked(window, id))
            {
                o->align = id;
            }
        }
        o->merge = IsDlgButtonChecked(window, IDC_SORT_MERGE_DUP) == BST_CHECKED;
        o->remove = IsDlgButtonChecked(window, IDC_SORT_REMOVE_DUP) == BST_CHECKED;
        o->unique = IsDlgButtonChecked(window, IDC_SORT_REMOVE_UNIQUE) == BST_CHECKED;
        o->ignoreCase = IsDlgButtonChecked(window, IDC_SORT_IGNORE_CASE) == BST_CHECKED;
        o->logical = IsDlgButtonChecked(window, IDC_SORT_LOGICAL_NUMBER) == BST_CHECKED;
        o->group = IsDlgButtonChecked(window, IDC_SORT_GROUPBY_FILE_TYPE) == BST_CHECKED;
        o->columnSort = IsDlgButtonChecked(window, IDC_SORT_COLUMN) == BST_CHECKED;
        if (o->resource == IDD_COLUMNWRAP)
        {
            BOOL valid = FALSE;
            o->column = GetDlgItemInt(window, IDC_COLUMNWRAP, &valid, FALSE);
            if (!valid || o->column < 1 || o->column > 1000000)
            {
                MessageBeep(MB_ICONWARNING);
                return TRUE;
            }
        }
        EndDialog(window, IDOK);
    }
    catch (const std::exception& error)
    {
        auto text = TRANSFORM_WIDE(error.what());
        MessageBoxW(window, text.c_str(), L"Invalid dialog input", MB_OK | MB_ICONERROR);
    }
    return TRUE;
}
bool Dialog(EditorDocument& d, Options& options)
{
    const auto resource = options.resource;
    const bool columnSort = options.columnSort;
    if (auto saved = savedOptions.find(resource); saved != savedOptions.end())
    {
        options = saved->second;
    }
    options.resource = resource;
    options.columnSort = columnSort;
    options.xml = GetDocumentLexer(d)->rid == NP2LEX_XML;
    options.controls.clear();
    options.layoutWidth = options.layoutHeight = 0;
    if (DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(options.resource), GetAncestor(d.hwnd, GA_ROOT),
                        OptionsProc, reinterpret_cast<LPARAM>(&options)) != IDOK)
    {
        return false;
    }
    auto normalize = [&](std::string& text)
    {
        std::string output;
        const auto eol = Eol(d);
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\r' || text[i] == '\n')
            {
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                {
                    ++i;
                }
                output += eol;
            }
            else
            {
                output += text[i];
            }
        }
        text = std::move(output);
    };
    normalize(options.prefix);
    normalize(options.suffix);
    auto saved = options;
    saved.controls.clear();
    saved.layoutWidth = saved.layoutHeight = 0;
    savedOptions[resource] = std::move(saved);
    dirtyEditResources.insert(resource);
    return true;
}

std::string SelectionBytes(const EditorDocument& document, const std::string& text)
{
    return files::CodePage(document.encoding) == CP_UTF8 ? text : files::Encode({text, document.encoding});
}
std::string Hex(const std::string& text)
{
    std::string out;
    if (!text.empty())
    {
        out.reserve(text.size() * 3 - 1);
    }
    for (unsigned char c : text)
    {
        if (!out.empty())
        {
            out += ' ';
        }
        out += "0123456789ABCDEF"[c >> 4];
        out += "0123456789ABCDEF"[c & 15];
    }
    return out;
}
struct LineTemplate
{
    struct Part
    {
        std::string_view literal;
        enum Kind : uint8_t
        {
            Literal,
            Line,
            LinePad,
            Num,
            NumPad,
            Index,
            IndexPad
        } kind = Literal;
    };
    std::vector<Part> parts;
    size_t widthL = 0, widthN = 0, widthI = 0;

    static size_t Digits(size_t value) noexcept
    {
        size_t digits = 1;
        while (value >= 10)
        {
            value /= 10;
            ++digits;
        }
        return digits;
    }

    static LineTemplate Compile(std::string_view text, size_t count, size_t lastDocumentLine)
    {
        LineTemplate tpl;
        tpl.widthL = Digits(lastDocumentLine);
        tpl.widthN = Digits(count);
        tpl.widthI = Digits(count > 0 ? count - 1 : 0);
        if (text.find("$(") == std::string_view::npos)
        {
            if (!text.empty())
            {
                tpl.parts.push_back({text, Part::Literal});
            }
            return tpl;
        }
        size_t pos = 0;
        while (pos < text.size())
        {
            const auto next = text.find("$(", pos);
            if (next == std::string_view::npos)
            {
                tpl.parts.push_back({text.substr(pos), Part::Literal});
                break;
            }
            if (next > pos)
            {
                tpl.parts.push_back({text.substr(pos, next - pos), Part::Literal});
            }
            const auto tail = text.substr(next);
            Part::Kind kind = Part::Literal;
            size_t tokLen = 0;
            if (tail.starts_with("$(0L)"))
            {
                kind = Part::LinePad;
                tokLen = 5;
            }
            else if (tail.starts_with("$(L)"))
            {
                kind = Part::Line;
                tokLen = 4;
            }
            else if (tail.starts_with("$(0N)"))
            {
                kind = Part::NumPad;
                tokLen = 5;
            }
            else if (tail.starts_with("$(N)"))
            {
                kind = Part::Num;
                tokLen = 4;
            }
            else if (tail.starts_with("$(0I)"))
            {
                kind = Part::IndexPad;
                tokLen = 5;
            }
            else if (tail.starts_with("$(I)"))
            {
                kind = Part::Index;
                tokLen = 4;
            }
            if (tokLen)
            {
                tpl.parts.push_back({{}, kind});
                pos = next + tokLen;
            }
            else
            {
                tpl.parts.push_back({text.substr(next, 2), Part::Literal});
                pos = next + 2;
            }
        }
        return tpl;
    }

    void AppendTo(std::string& out, size_t line, size_t index) const
    {
        char buf[32];
        for (const auto& part : parts)
        {
            if (part.kind == Part::Literal)
            {
                out.append(part.literal);
                continue;
            }
            size_t value = 0, pad = 0;
            switch (part.kind)
            {
            case Part::Line:
                value = line;
                break;
            case Part::LinePad:
                value = line;
                pad = widthL;
                break;
            case Part::Num:
                value = index + 1;
                break;
            case Part::NumPad:
                value = index + 1;
                pad = widthN;
                break;
            case Part::Index:
                value = index;
                break;
            case Part::IndexPad:
                value = index;
                pad = widthI;
                break;
            default:
                break;
            }
            auto [ptr, ec] = std::to_chars(buf, buf + sizeof(buf), value);
            (void)ec;
            const size_t len = static_cast<size_t>(ptr - buf);
            if (pad > len)
            {
                out.append(pad - len, '0');
            }
            out.append(buf, len);
        }
    }
};

} // namespace
void LoadEditPreferences(const AppSettings& settings)
{
    auto decode = [](const std::wstring& input)
    {
        std::wstring output;
        if (input.size() % 4)
        {
            return std::string{};
        }
        for (size_t i = 0; i < input.size(); i += 4)
        {
            unsigned value = 0;
            for (size_t j = 0; j < 4; ++j)
            {
                wchar_t c = input[i + j];
                unsigned digit = c >= L'0' && c <= L'9' ? c - L'0' : c >= L'A' && c <= L'F' ? c - L'A' + 10 : 99;
                if (digit > 15)
                {
                    return std::string{};
                }
                value = value * 16 + digit;
            }
            output += static_cast<wchar_t>(value);
        }
        try
        {
            return files::ToUtf8(output);
        }
        catch (...)
        {
            return std::string{};
        }
    };
    for (UINT resource : {IDD_SORT, IDD_ALIGN, IDD_COLUMNWRAP, IDD_MODIFYLINES, IDD_ENCLOSESELECTION, IDD_INSERTTAG})
    {
        auto section = L"EditDialog" + std::to_wstring(resource);
        Options options;
        options.resource = resource;
        options.order = settings.ReadInt(section.c_str(), L"Order", IDC_SORT_ASC);
        options.align = settings.ReadInt(section.c_str(), L"Align", IDC_ALIGN_LEFT);
        options.column = std::clamp(settings.ReadInt(section.c_str(), L"Column", 80), 1, 1000000);
        int flags = settings.ReadInt(section.c_str(), L"Flags", 0);
        options.skip = flags & 1;
        options.merge = flags & 2;
        options.remove = flags & 4;
        options.unique = flags & 8;
        options.ignoreCase = flags & 16;
        options.logical = flags & 32;
        options.group = flags & 64;
        options.prefix = decode(settings.ReadRawString(section.c_str(), L"PrefixHex", L""));
        options.suffix = decode(settings.ReadRawString(section.c_str(), L"SuffixHex", L""));
        savedOptions[resource] = std::move(options);
    }
    dirtyEditResources.clear();
}
void LoadEditPreferences(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return;
    }
    AppSettings settings;
    settings.Initialize(true);
    settings.path = path;
    settings.persistent = true;
    LoadEditPreferences(settings);
}
void SaveEditPreferences(AppSettings& settings, bool onlyIfDirty)
{
    auto encode = [](const std::string& input)
    {
        std::wstring out;
        wchar_t hex[5];
        for (wchar_t c : TRANSFORM_WIDE(input))
        {
            swprintf_s(hex, L"%04X", static_cast<unsigned>(c));
            out += hex;
        }
        return out;
    };
    for (const auto& [resource, options] : savedOptions)
    {
        if (onlyIfDirty && !dirtyEditResources.contains(resource))
        {
            continue;
        }
        auto section = L"EditDialog" + std::to_wstring(resource);
        settings.WriteRawString(section.c_str(), L"Order", std::to_wstring(options.order));
        settings.WriteRawString(section.c_str(), L"Align", std::to_wstring(options.align));
        settings.WriteRawString(section.c_str(), L"Column", std::to_wstring(options.column));
        settings.WriteRawString(section.c_str(), L"Flags",
                                std::to_wstring(static_cast<int>(options.skip) | (options.merge << 1) |
                                                (options.remove << 2) | (options.unique << 3) |
                                                (options.ignoreCase << 4) | (options.logical << 5) |
                                                (options.group << 6)));
        settings.WriteRawString(section.c_str(), L"PrefixHex", encode(options.prefix));
        settings.WriteRawString(section.c_str(), L"SuffixHex", encode(options.suffix));
    }
    dirtyEditResources.clear();
}
void SaveEditPreferences(const std::filesystem::path& path)
{
    if (path.empty())
    {
        return;
    }
    AppSettings settings;
    settings.Initialize(true);
    settings.path = path;
    settings.persistent = true;
    SaveEditPreferences(settings, false);
    settings.Save();
}
CommandState AdvancedEditState(const EditorDocument* d, UINT id)
{
    bool supported = false, modifies = true;
    for (auto item : cases)
    {
        supported |= item == id;
    }
    for (auto item : transformations)
    {
        supported |= item == id;
    }
    for (auto item : insertions)
    {
        supported |= item == id;
    }
    switch (id)
    {
    case IDM_EDIT_COPYADD:
    case IDM_EDIT_CLEARCLIPBOARD:
    case CMD_COPYFILENAME:
    case CMD_COPYFILENAME_NOEXT:
    case CMD_COPYPATHNAME:
    case CMD_COPYWINPOS:
    case IDM_EDIT_SHOW_CHAR_INFO:
    case IDM_EDIT_COPYRTF:
        supported = true;
        modifies = false;
        break;
    }
    if (id == IDM_EDIT_SHOW_HEX)
    {
        supported = true;
    }
    if (id == IDM_EDIT_LINECOMMENT || id == IDM_EDIT_STREAMCOMMENT)
    {
        const auto* lexer = d ? GetDocumentLexer(*d) : nullptr;
        const auto mask = id == IDM_EDIT_LINECOMMENT ? LexerAttr_NoLineComment : LexerAttr_NoBlockComment;
        return {true, d && !d->Send(SCI_GETREADONLY) && lexer && !(lexer->lexerAttr & mask), false};
    }
    if (!supported)
    {
        return {};
    }
    return {true, d && (!modifies || !d->Send(SCI_GETREADONLY)), false};
}
bool ExecuteAdvancedEdit(EditorDocument& d, UINT id)
{
#ifdef MULTIPAD4_TRANSFORM_TEST
#include "../../tests/hooks/EditAdvanced.cpp.04.inc"
#endif
    auto state = AdvancedEditState(&d, id);
    if (!state.supported)
    {
        return false;
    }
    if (!state.enabled)
    {
        return true;
    }
    if (ExecuteWhitespaceEdit(d, id))
    {
        return true;
    }
    switch (id)
    {
    case IDM_EDIT_STRIP1STCHAR:
    case IDM_EDIT_STRIPLASTCHAR:
    case IDM_EDIT_COPYADD:
    case IDM_EDIT_ENCLOSESELECTION:
    case IDM_EDIT_INSERT_XMLTAG:
    case CMD_ENCLOSE_TRIPLE_SQ:
    case CMD_ENCLOSE_TRIPLE_DQ:
    case CMD_ENCLOSE_TRIPLE_BT:
    case IDM_EDIT_MODIFYLINES:
    case IDM_EDIT_ALIGN:
    case IDM_EDIT_COLUMNWRAP:
    case IDM_EDIT_CONVERTTABS:
    case IDM_EDIT_CONVERTTABS2:
    case IDM_EDIT_CONVERTSPACES:
    case IDM_EDIT_CONVERTSPACES2:
    case IDM_EDIT_COMPRESSWS:
    case IDM_EDIT_MERGEBLANKLINES:
    case IDM_EDIT_REMOVEBLANKLINES:
    case IDM_EDIT_JOINLINESEX:
    case IDM_EDIT_NUM2BIN:
    case IDM_EDIT_NUM2OCT:
    case IDM_EDIT_NUM2DEC:
    case IDM_EDIT_NUM2HEX:
    case CMD_INCREASENUM:
    case CMD_DECREASENUM:
        if (RejectRectangularEdit(d.hwnd))
        {
            return true;
        }
        break;
    }
    if (id == IDM_EDIT_PADWITHSPACES)
    {
        PadDocumentLines(d);
        return true;
    }
    for (auto item : cases)
    {
        if (item == id)
        {
            ApplyDocumentCaseMapping(d, id);
            return true;
        }
    }
    if (id == IDM_EDIT_LINECOMMENT || id == IDM_EDIT_STREAMCOMMENT)
    {
        ToggleDocumentComment(d, id == IDM_EDIT_STREAMCOMMENT);
        return true;
    }
    if (id == IDM_EDIT_STRIP1STCHAR || id == IDM_EDIT_STRIPLASTCHAR)
    {
        if (d.Send(SCI_SELECTIONISRECTANGLE))
        {
            return true; // Same restriction as upstream.
        }
        auto start = d.Send(SCI_GETSELECTIONSTART), end = d.Send(SCI_GETSELECTIONEND);
        auto first = d.Send(SCI_LINEFROMPOSITION, start), last = d.Send(SCI_LINEFROMPOSITION, end);
        if (first != last)
        {
            if (id == IDM_EDIT_STRIP1STCHAR)
            {
                if (start > d.Send(SCI_POSITIONFROMLINE, first))
                {
                    ++first;
                }
                if (end <= d.Send(SCI_POSITIONFROMLINE, last))
                {
                    --last;
                }
            }
            else
            {
                if (start >= d.Send(SCI_GETLINEENDPOSITION, first))
                {
                    ++first;
                }
                if (end < d.Send(SCI_GETLINEENDPOSITION, last))
                {
                    --last;
                }
            }
        }
        const auto nextMarked = d.Send(SCI_MARKERNEXT, (std::max)(LRESULT(0), first - 1), -1);
        const bool hasMarkers = nextMarked >= 0 && nextMarked <= last + 1;
        if (!hasMarkers && first < last && d.Send(SCI_GETSELECTIONS) <= 1)
        {
            const auto rStart = d.Send(SCI_POSITIONFROMLINE, first);
            const auto rEnd = d.Send(SCI_GETLINEENDPOSITION, last);
            const auto source = d.Range(static_cast<size_t>(rStart), static_cast<size_t>(rEnd - rStart));
            if (simd::IsValidUtf8(source))
            {
                const auto oldCaret = d.Send(SCI_GETCURRENTPOS), oldAnchor = d.Send(SCI_GETANCHOR);
                LRESULT caretDelta = 0, anchorDelta = 0;
                std::string out;
                out.reserve(source.size());
                bool changed = false;
                auto stripLine = [&](std::string_view lineText, std::string_view lineEol, size_t lineOffset)
                {
                    if (!lineText.empty())
                    {
                        changed = true;
                        size_t delOffset = 0, delLen = 0;
                        if (id == IDM_EDIT_STRIP1STCHAR)
                        {
                            const auto b = static_cast<unsigned char>(lineText.front());
                            delLen = (std::min)(lineText.size(), size_t(b < 0x80   ? 1
                                                                        : b < 0xE0 ? 2
                                                                        : b < 0xF0 ? 3
                                                                                   : 4));
                            out.append(lineText.substr(delLen));
                        }
                        else
                        {
                            size_t charStart = lineText.size() - 1;
                            while (charStart > 0 && (static_cast<unsigned char>(lineText[charStart]) & 0xC0) == 0x80)
                            {
                                --charStart;
                            }
                            delOffset = charStart;
                            delLen = lineText.size() - charStart;
                            out.append(lineText.substr(0, charStart));
                        }
                        const LRESULT delStart = rStart + static_cast<LRESULT>(lineOffset + delOffset);
                        const LRESULT delEnd = delStart + static_cast<LRESULT>(delLen);
                        if (oldCaret >= delEnd)
                        {
                            caretDelta += static_cast<LRESULT>(delLen);
                        }
                        else if (oldCaret > delStart)
                        {
                            caretDelta += oldCaret - delStart;
                        }
                        if (oldAnchor >= delEnd)
                        {
                            anchorDelta += static_cast<LRESULT>(delLen);
                        }
                        else if (oldAnchor > delStart)
                        {
                            anchorDelta += oldAnchor - delStart;
                        }
                    }
                    out.append(lineEol);
                };
                size_t pos = 0;
                while (pos < source.size())
                {
                    const auto eolPos = source.find_first_of("\r\n", pos);
                    if (eolPos == std::string::npos)
                    {
                        stripLine(std::string_view(source.data() + pos, source.size() - pos), {}, pos);
                        break;
                    }
                    size_t next = eolPos + 1;
                    if (source[eolPos] == '\r' && next < source.size() && source[next] == '\n')
                    {
                        ++next;
                    }
                    stripLine(std::string_view(source.data() + pos, eolPos - pos),
                              std::string_view(source.data() + eolPos, next - eolPos), pos);
                    pos = next;
                }
                if (changed)
                {
                    d.Send(SCI_BEGINUNDOACTION);
                    d.Send(SCI_SETTARGETRANGE, rStart, rEnd);
                    d.Send(SCI_REPLACETARGET, out.size(), reinterpret_cast<LPARAM>(out.data()));
                    d.Send(SCI_SETSEL, oldAnchor - anchorDelta, oldCaret - caretDelta);
                    d.Send(SCI_ENDUNDOACTION);
                }
                return true;
            }
        }
        d.Send(SCI_BEGINUNDOACTION);
        for (auto line = last; line >= first; --line)
        {
            auto begin = d.Send(SCI_POSITIONFROMLINE, line), finish = d.Send(SCI_GETLINEENDPOSITION, line);
            if (finish > begin)
            {
                auto position = id == IDM_EDIT_STRIP1STCHAR ? begin : d.Send(SCI_POSITIONBEFORE, finish);
                auto limit = id == IDM_EDIT_STRIP1STCHAR ? d.Send(SCI_POSITIONAFTER, begin) : finish;
                d.Send(SCI_DELETERANGE, position, limit - position);
            }
            if (line == 0)
            {
                break;
            }
        }
        d.Send(SCI_ENDUNDOACTION);
        return true;
    }
    Range r = Selection(d);
    std::string out;
    bool lineCommand = false;
    for (auto item : insertions)
    {
        if (item == id)
        {
            SYSTEMTIME time{};
            id == IDM_EDIT_INSERT_UTC_DATETIME ? GetSystemTime(&time) : GetLocalTime(&time);
            wchar_t date[256]{}, clock[256]{};
            switch (id)
            {
            case IDM_EDIT_INSERT_GUID:
            {
                GUID guid{};
                if (SUCCEEDED(CoCreateGuid(&guid)))
                {
                    char value[40]{};
                    sprintf_s(value, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
                              static_cast<unsigned>(guid.Data1), guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1],
                              guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);
                    out = value;
                }
                else
                {
                    out = Text(d, r);
                }
                break;
            }
            case IDM_EDIT_INSERT_ENCODING:
                out = InsertEncodingName(d);
                if (const auto* lexer = GetDocumentLexer(d);
                    lexer && (lexer->iLexer == SCLEX_PYTHON || lexer->iLexer == SCLEX_RUBY))
                {
                    auto position = d.Send(SCI_GETCURRENTPOS), line = d.Send(SCI_LINEFROMPOSITION, position);
                    if (line < 2 && position == d.Send(SCI_POSITIONFROMLINE, line))
                    {
                        out.insert(0, "#-*- coding: ");
                        out += " -*-";
                    }
                }
                break;
            case IDM_EDIT_INSERT_FILENAME:
                out = files::ToUtf8(d.path.empty() ? d.untitled : d.path.filename().wstring());
                break;
            case IDM_EDIT_INSERT_PATHNAME:
                out = files::ToUtf8(d.path.empty() ? d.untitled : d.path.wstring());
                break;
            case CMD_INSERTFILENAME_NOEXT:
                out = files::ToUtf8(d.path.empty() ? d.untitled : d.path.stem().wstring());
                break;
            case IDM_EDIT_INSERT_TIMESTAMP:
            case IDM_EDIT_INSERT_TIMESTAMP_MS:
            case IDM_EDIT_INSERT_TIMESTAMP_US:
            case IDM_EDIT_INSERT_TIMESTAMP_NS:
            {
                auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
                              std::chrono::system_clock::now().time_since_epoch())
                              .count();
                auto divisor = id == IDM_EDIT_INSERT_TIMESTAMP      ? 1000000000LL
                               : id == IDM_EDIT_INSERT_TIMESTAMP_MS ? 1000000LL
                               : id == IDM_EDIT_INSERT_TIMESTAMP_US ? 1000LL
                                                                    : 1LL;
                out = std::to_string(ns / divisor);
                break;
            }
            case IDM_EDIT_INSERT_LOC_DATE:
                swprintf_s(date, L"%04u-%02u-%02u", time.wYear, time.wMonth, time.wDay);
                out = files::ToUtf8(date);
                break;
            case IDM_EDIT_INSERT_LOC_DATETIME:
                swprintf_s(date, L"%04u-%02u-%02u %02u:%02u:%02u", time.wYear, time.wMonth, time.wDay, time.wHour,
                           time.wMinute, time.wSecond);
                out = files::ToUtf8(date);
                break;
            case IDM_EDIT_INSERT_UTC_DATETIME:
                swprintf_s(date, L"%04u-%02u-%02uT%02u:%02u:%02uZ", time.wYear, time.wMonth, time.wDay, time.wHour,
                           time.wMinute, time.wSecond);
                out = files::ToUtf8(date);
                break;
            default:
            {
                const auto& format = id == IDM_EDIT_INSERT_SHORTDATE ? d.runtime.dateTimeShort : d.runtime.dateTimeLong;
                if (!format.empty())
                {
                    auto now = std::time(nullptr);
                    std::tm local{};
                    localtime_s(&local, &now);
                    if (!wcsftime(date, 256, format.c_str(), &local))
                    {
                        throw std::runtime_error("Date/time template is invalid or too long; document retained.");
                    }
                    out = files::ToUtf8(date);
                }
                else
                {
                    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT,
                                    id == IDM_EDIT_INSERT_LONGDATE ? DATE_LONGDATE : DATE_SHORTDATE, &time, nullptr,
                                    date, 256, nullptr);
                    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &time, nullptr, clock, 256);
                    out = files::ToUtf8(clock) + " " + files::ToUtf8(date);
                }
                break;
            }
            }
            Replace(d, r, out);
            return true;
        }
    }
    switch (id)
    {
    case IDM_EDIT_CLEARCLIPBOARD:
        if (OpenClipboard(d.hwnd))
        {
            EmptyClipboard();
            CloseClipboard();
        }
        return true;
    case IDM_EDIT_COPYADD:
    {
        if (d.Send(SCI_SELECTIONISRECTANGLE))
        {
            return true;
        }
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            d.Send(SCI_COPY);
            return true;
        }
        auto added = r.start == r.end ? d.Text() : Text(d, r);
        if (!added.empty())
        {
            Copy(d, Clipboard(d.hwnd) + "\r\n\r\n" + added);
        }
        return true;
    }
    case IDM_EDIT_SWAP:
    {
        if (!IsClipboardFormatAvailable(CF_UNICODETEXT))
        {
            return true;
        }
        out = Clipboard(d.hwnd);
        const bool backwards = d.Send(SCI_GETCURRENTPOS) < d.Send(SCI_GETANCHOR);
        if (r.start == r.end)
        {
            Replace(d, r, out);
            if (OpenEditClipboard(d.hwnd))
            {
                EmptyClipboard();
                CloseClipboard();
            }
        }
        else
        {
            Copy(d, Text(d, r));
            Replace(d, r, out);
            d.Send(SCI_SETSEL, backwards ? r.start + out.size() : r.start, backwards ? r.start : r.start + out.size());
        }
        return true;
    }
    case CMD_COPYFILENAME:
        Copy(d, files::ToUtf8(d.path.empty() ? d.untitled : d.path.filename().wstring()));
        return true;
    case CMD_COPYFILENAME_NOEXT:
        Copy(d, files::ToUtf8(d.path.empty() ? d.untitled : d.path.stem().wstring()));
        return true;
    case CMD_COPYPATHNAME:
        Copy(d, files::ToUtf8(d.path.empty() ? d.untitled : d.path.wstring()));
        return true;
    case CMD_COPYWINPOS:
    {
        RECT rect{};
        GetWindowRect(GetAncestor(d.hwnd, GA_ROOT), &rect);
        Copy(d, std::to_string(rect.left) + "," + std::to_string(rect.top) + "," +
                    std::to_string(rect.right - rect.left) + "," + std::to_string(rect.bottom - rect.top));
        return true;
    }
    case IDM_EDIT_COPYRTF:
        CopyRichText(d);
        return true;
    case IDM_EDIT_SHOW_CHAR_INFO:
        ShowCharacterInfo(d);
        return true;
    case IDM_EDIT_SHOW_HEX:
    {
        const auto text = Text(d, r);
        if (!text.empty())
        {
            auto hex = "[" + Hex(SelectionBytes(d, text)) + "]";
            Replace(d, {r.end, r.end}, hex);
        }
        return true;
    }
    case IDM_EDIT_JOINLINESEX:
    {
        if (r.start == r.end)
        {
            return true;
        }
        r.start = d.Send(SCI_POSITIONFROMLINE, d.Send(SCI_LINEFROMPOSITION, r.start));
        const auto text = Text(d, r);
        out.clear();
        out.reserve(text.size());
        const auto eol = Eol(d);
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (text[i] == '\r' || text[i] == '\n')
            {
                if (text[i] == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                {
                    ++i;
                }
                if (i + 1 < text.size() && text[i + 1] != '\r' && text[i + 1] != '\n')
                {
                    out += ' ';
                }
                else
                {
                    while (i + 1 < text.size() && (text[i + 1] == '\r' || text[i + 1] == '\n'))
                    {
                        ++i;
                    }
                    if (i + 1 < text.size())
                    {
                        if (!out.empty())
                        {
                            out += eol;
                        }
                        out += eol;
                    }
                }
            }
            else
            {
                out += text[i];
            }
        }
        Replace(d, r, out);
        return true;
    }
    case IDM_EDIT_SPLITLINES:
        d.Send(SCI_TARGETFROMSELECTION);
        d.Send(SCI_LINESSPLIT);
        return true;
    case IDM_EDIT_JOINLINES:
        d.Send(SCI_TARGETFROMSELECTION);
        d.Send(SCI_LINESJOIN);
        return true;
    case CMD_ENCLOSE_TRIPLE_SQ:
        Enclose(d, r, std::string(3, '\''), std::string(3, '\''));
        return true;
    case CMD_ENCLOSE_TRIPLE_DQ:
        Enclose(d, r, "\"\"\"", "\"\"\"");
        return true;
    case CMD_ENCLOSE_TRIPLE_BT:
        Enclose(d, r, "```", "```");
        return true;
    case IDM_EDIT_ENCLOSESELECTION:
    case IDM_EDIT_INSERT_XMLTAG:
    {
        Options o;
        o.resource = id == IDM_EDIT_ENCLOSESELECTION ? IDD_ENCLOSESELECTION : IDD_INSERTTAG;
        if (!Dialog(d, o))
        {
            return true;
        }
        Enclose(d, r, o.prefix, o.suffix);
        return true;
    }
    case IDM_EDIT_STREAMCOMMENT:
    {
        const auto text = Text(d, r);
        std::string start = "/*", end = "*/";
        if (d.language == L"Python")
        {
            start = end = "\"\"\"";
        }
        if (text.starts_with(start) && text.ends_with(end))
        {
            out = text.substr(start.size(), text.size() - start.size() - end.size());
        }
        else
        {
            out = start + text + end;
        }
        break;
    }
    case IDM_EDIT_NUM2BIN:
    case IDM_EDIT_NUM2OCT:
    case IDM_EDIT_NUM2DEC:
    case IDM_EDIT_NUM2HEX:
        out = ConvertNumbers(Text(d, r), id == IDM_EDIT_NUM2BIN   ? 2
                                         : id == IDM_EDIT_NUM2OCT ? 8
                                         : id == IDM_EDIT_NUM2DEC ? 10
                                                                  : 16);
        break;
    case CMD_INCREASENUM:
    case CMD_DECREASENUM:
        out = ModifyNumber(Text(d, r), id == CMD_INCREASENUM);
        break;
    default:
        lineCommand = true;
        break;
    }
    if (!lineCommand)
    {
        Replace(d, r, out);
        return true;
    }
    const bool rectangular = d.Send(SCI_SELECTIONISRECTANGLE) != 0;
    const auto oldCaret = d.Send(SCI_GETCURRENTPOS), oldAnchor = d.Send(SCI_GETANCHOR);
    const auto caretLine = d.Send(SCI_LINEFROMPOSITION, oldCaret), anchorLine = d.Send(SCI_LINEFROMPOSITION, oldAnchor);
    const auto caretColumn = d.Send(SCI_GETCOLUMN, oldCaret), anchorColumn = d.Send(SCI_GETCOLUMN, oldAnchor);
    r = Selection(d, true);
    if ((id == IDM_EDIT_MODIFYLINES || id == IDM_EDIT_ALIGN) && d.Send(SCI_GETSELECTIONEMPTY))
    {
        auto line = d.Send(SCI_LINEFROMPOSITION, d.Send(SCI_GETCURRENTPOS));
        r.start = d.Send(SCI_POSITIONFROMLINE, line);
        r.end = line + 1 < d.Send(SCI_GETLINECOUNT) ? d.Send(SCI_POSITIONFROMLINE, line + 1) : d.Send(SCI_GETLENGTH);
    }
    if (id == IDM_EDIT_COLUMNWRAP)
    {
        r.end = d.Send(SCI_GETSELECTIONEND);
    }
    if (id == IDM_EDIT_MERGEBLANKLINES || id == IDM_EDIT_REMOVEBLANKLINES)
    {
        auto start = d.Send(SCI_GETSELECTIONSTART), end = d.Send(SCI_GETSELECTIONEND);
        if (start == end)
        {
            start = 0;
            end = d.Send(SCI_GETLENGTH);
        }
        auto first = d.Send(SCI_LINEFROMPOSITION, start), last = d.Send(SCI_LINEFROMPOSITION, end);
        if (start > d.Send(SCI_POSITIONFROMLINE, first))
        {
            ++first;
        }
        if (end <= d.Send(SCI_POSITIONFROMLINE, last) && last != d.Send(SCI_GETLINECOUNT) - 1)
        {
            --last;
        }
        if (last < first)
        {
            return true;
        }
        r.start = d.Send(SCI_POSITIONFROMLINE, first);
        r.end = last + 1 < d.Send(SCI_GETLINECOUNT) ? d.Send(SCI_POSITIONFROMLINE, last + 1) : d.Send(SCI_GETLENGTH);
    }
    if ((id == IDM_EDIT_STRIP1STCHAR || id == IDM_EDIT_STRIPLASTCHAR) && d.Send(SCI_GETSELECTIONEMPTY))
    {
        const auto line = d.Send(SCI_LINEFROMPOSITION, d.Send(SCI_GETCURRENTPOS));
        r.start = d.Send(SCI_POSITIONFROMLINE, line);
        r.end = d.Send(SCI_GETLINEENDPOSITION, line);
    }
    if (rectangular)
    {
        const auto firstLine = min(caretLine, anchorLine), lastLine = max(caretLine, anchorLine);
        r.start = d.Send(SCI_POSITIONFROMLINE, firstLine);
        r.end = lastLine + 1 < d.Send(SCI_GETLINECOUNT) ? d.Send(SCI_POSITIONFROMLINE, lastLine + 1)
                                                        : d.Send(SCI_GETLENGTH);
    }
    const std::string source = Text(d, r);
    auto lines = Lines(source);
    if (lines.empty() && id == IDM_EDIT_MODIFYLINES)
    {
        lines.push_back({"", ""});
    }
    Options options;
    options.columnSort = rectangular;
    if (id == IDM_EDIT_SORTLINES || id == IDM_EDIT_MODIFYLINES || id == IDM_EDIT_ALIGN || id == IDM_EDIT_COLUMNWRAP)
    {
        options.resource = id == IDM_EDIT_SORTLINES     ? IDD_SORT
                           : id == IDM_EDIT_MODIFYLINES ? IDD_MODIFYLINES
                           : id == IDM_EDIT_ALIGN       ? IDD_ALIGN
                                                        : IDD_COLUMNWRAP;
        if (!Dialog(d, options))
        {
            return true;
        }
    }
    if (id == IDM_EDIT_MODIFYLINES)
    {
        if (options.prefix.empty() && options.suffix.empty())
        {
            return true;
        }
        const auto firstLine = d.Send(SCI_LINEFROMPOSITION, r.start);
        const size_t totalLines = lines.size();
        const size_t lastDocLine = static_cast<size_t>(firstLine) + totalLines;
        const auto prefixTpl = LineTemplate::Compile(options.prefix, totalLines, lastDocLine);
        const auto suffixTpl = LineTemplate::Compile(options.suffix, totalLines, lastDocLine);
        const auto nextMarked = d.Send(SCI_MARKERNEXT, (std::max)(LRESULT(0), firstLine - 1), -1);
        const bool hasMarkers = nextMarked >= 0 && nextMarked <= firstLine + static_cast<LRESULT>(totalLines);
        if (hasMarkers || (totalLines == 1 && oldCaret == oldAnchor))
        {
            struct LineEdit
            {
                LRESULT start, end;
                size_t lineNumber, modIndex;
            };
            std::vector<LineEdit> edits;
            edits.reserve(totalLines);
            LRESULT pos = r.start;
            size_t modified = 0;
            for (size_t i = 0; i < totalLines; ++i)
            {
                const auto& line = lines[i];
                const LRESULT lineEnd = pos + static_cast<LRESULT>(line.text.size());
                if (!options.skip || !line.text.empty())
                {
                    edits.push_back({pos, lineEnd, static_cast<size_t>(firstLine) + i + 1, modified});
                    ++modified;
                }
                pos = lineEnd + static_cast<LRESULT>(line.eol.size());
            }
            if (!edits.empty())
            {
                std::string prefixBuf, suffixBuf;
                d.Send(SCI_BEGINUNDOACTION);
                for (auto it = edits.rbegin(); it != edits.rend(); ++it)
                {
                    suffixBuf.clear();
                    suffixTpl.AppendTo(suffixBuf, it->lineNumber, it->modIndex);
                    if (!suffixBuf.empty())
                    {
                        d.Send(SCI_SETTARGETRANGE, it->end, it->end);
                        d.Send(SCI_REPLACETARGET, suffixBuf.size(), reinterpret_cast<LPARAM>(suffixBuf.data()));
                    }
                    prefixBuf.clear();
                    prefixTpl.AppendTo(prefixBuf, it->lineNumber, it->modIndex);
                    if (!prefixBuf.empty())
                    {
                        d.Send(SCI_SETTARGETRANGE, it->start, it->start);
                        d.Send(SCI_REPLACETARGET, prefixBuf.size(), reinterpret_cast<LPARAM>(prefixBuf.data()));
                    }
                }
                d.Send(SCI_ENDUNDOACTION);
            }
            if (oldCaret != oldAnchor)
            {
                auto start = d.Send(SCI_POSITIONFROMLINE, firstLine),
                     end = d.Send(SCI_POSITIONFROMLINE, firstLine + totalLines);
                d.Send(SCI_SETSEL, oldCaret < oldAnchor ? end : start, oldCaret < oldAnchor ? start : end);
            }
            return true;
        }
        out.clear();
        out.reserve(source.size() + totalLines * (options.prefix.size() + options.suffix.size()));
        size_t modified = 0;
        for (size_t i = 0; i < totalLines; ++i)
        {
            const auto& line = lines[i];
            if (!options.skip || !line.text.empty())
            {
                prefixTpl.AppendTo(out, static_cast<size_t>(firstLine) + i + 1, modified);
                out.append(line.text);
                suffixTpl.AppendTo(out, static_cast<size_t>(firstLine) + i + 1, modified);
                ++modified;
            }
            else
            {
                out.append(line.text);
            }
            out.append(line.eol);
        }
        Replace(d, r, out);
        if (oldCaret != oldAnchor)
        {
            auto start = d.Send(SCI_POSITIONFROMLINE, firstLine),
                 end = d.Send(SCI_POSITIONFROMLINE, firstLine + totalLines);
            d.Send(SCI_SETSEL, oldCaret < oldAnchor ? end : start, oldCaret < oldAnchor ? start : end);
        }
        return true;
    }
    const int tab = static_cast<int>(d.Send(SCI_GETTABWIDTH));
    const auto finalEol = lines.empty() ? std::string_view{} : lines.back().eol;
    const auto eol = Eol(d);
    size_t emittedLines = 0;
    out.clear();
    if (id == IDM_EDIT_MERGEBLANKLINES || id == IDM_EDIT_REMOVEBLANKLINES)
    {
        out.reserve(source.size());
        bool wasBlank = false;
        std::string_view pendingEol;
        for (const auto& line : lines)
        {
            if (Blank(line.text))
            {
                if (id == IDM_EDIT_REMOVEBLANKLINES)
                {
                    continue;
                }
                if (wasBlank)
                {
                    continue;
                }
                wasBlank = true;
            }
            else
            {
                wasBlank = false;
            }
            if (emittedLines)
            {
                out.append(pendingEol);
            }
            out.append(line.text);
            pendingEol = line.eol;
            ++emittedLines;
        }
        if (emittedLines)
        {
            out.append(finalEol);
        }
    }
    else if (id == IDM_EDIT_MERGEDUPLICATELINE)
    {
        out.reserve(source.size());
        std::unordered_set<std::string_view> seen;
        seen.reserve(lines.size());
        for (const auto& line : lines)
        {
            if (!seen.insert(line.text).second)
            {
                continue;
            }
            if (emittedLines)
            {
                out.append(eol);
            }
            out.append(line.text);
            ++emittedLines;
        }
        if (emittedLines)
        {
            out.append(finalEol);
        }
    }
    else if (id == IDM_EDIT_REMOVEDUPLICATELINE)
    {
        out.reserve(source.size());
        std::unordered_map<std::string_view, size_t> duplicateCount;
        duplicateCount.reserve(lines.size());
        for (const auto& line : lines)
        {
            ++duplicateCount[line.text];
        }
        for (const auto& line : lines)
        {
            if (duplicateCount[line.text] > 1)
            {
                continue;
            }
            if (emittedLines)
            {
                out.append(eol);
            }
            out.append(line.text);
            ++emittedLines;
        }
        if (emittedLines)
        {
            out.append(finalEol);
        }
    }
    else if (id == IDM_EDIT_ALIGN)
    {
        const auto profile = InspectUtf8(source, false);
        size_t minIndent = SIZE_MAX;
        for (const auto& line : lines)
        {
            if (Blank(line.text))
            {
                continue;
            }
            size_t indent = 0;
            for (char character : line.text)
            {
                if (character == ' ')
                {
                    ++indent;
                }
                else if (character == '\t')
                {
                    indent += tab - indent % tab;
                }
                else
                {
                    break;
                }
            }
            minIndent = min(minIndent, indent);
        }
        if (minIndent == SIZE_MAX)
        {
            minIndent = 0;
        }
        auto displayWidth = [&](std::string_view text) -> size_t
        {
#ifdef MULTIPAD4_TRANSFORM_TEST
#include "../../tests/hooks/EditAdvanced.cpp.05.inc"
#endif
            if (profile.ascii)
            {
                size_t column = 0;
                for (char ch : text)
                {
                    column += ch == '\t' ? (tab - column % tab) : 1;
                }
                return column;
            }
            if (profile.validUtf8)
            {
                return simd::MeasureUtf8(text, 0, static_cast<size_t>(tab)).column;
            }
            auto wide = TRANSFORM_WIDE(std::string(text));
            size_t column = 0;
            for (size_t i = 0; i < wide.size(); ++i)
            {
                if (wide[i] == L'\t')
                {
                    column += tab - column % tab;
                }
                else
                {
                    ++column;
                    if (wide[i] >= 0xD800 && wide[i] <= 0xDBFF && i + 1 < wide.size())
                    {
                        ++i;
                    }
                }
            }
            return column;
        };
        size_t width = 0;
        for (const auto& line : lines)
        {
            width = max(width, displayWidth(line.text));
        }
        const size_t contentWidth = width > minIndent ? width - minIndent : width;
        out.reserve(source.size() + lines.size() * (minIndent + (options.align == IDC_ALIGN_LEFT ? 0 : 8)));
        std::vector<std::string_view> words;
        words.reserve(16);
        for (size_t i = 0; i < lines.size(); ++i)
        {
            const auto& line = lines[i];
            const std::string_view trimmed = TrimRightView(TrimLeftView(line.text));
            if (trimmed.empty())
            {
                out.append(line.eol);
                ++emittedLines;
                continue;
            }
            words.clear();
            size_t letters = 0;
            size_t wordUtf16Sum = 0;
            for (size_t pos = 0; pos < trimmed.size();)
            {
                const auto endPos = trimmed.find_first_of(" \t", pos);
                const auto stop = endPos == std::string_view::npos ? trimmed.size() : endPos;
                if (stop > pos)
                {
                    const auto word = trimmed.substr(pos, stop - pos);
                    words.push_back(word);
                    letters += word.size();
                    wordUtf16Sum += profile.ascii       ? word.size()
                                    : profile.validUtf8 ? Utf16LengthFromValidUtf8(word)
                                                        : TRANSFORM_WIDE(std::string(word)).size();
                }
                pos = trimmed.find_first_not_of(" \t", stop);
                if (pos == std::string_view::npos)
                {
                    break;
                }
            }
            const size_t compactUtf16Len = wordUtf16Sum + (words.size() > 1 ? words.size() - 1 : 0);
            if (options.align == IDC_ALIGN_RIGHT)
            {
                const size_t pad = contentWidth > compactUtf16Len ? contentWidth - compactUtf16Len : 0;
                out.append(minIndent + pad, ' ');
                for (size_t w = 0; w < words.size(); ++w)
                {
                    if (w)
                    {
                        out.push_back(' ');
                    }
                    out.append(words[w]);
                }
            }
            else if (options.align == IDC_ALIGN_CENTER)
            {
                const size_t pad = contentWidth > compactUtf16Len ? (contentWidth - compactUtf16Len) / 2 : 0;
                out.append(minIndent + pad, ' ');
                for (size_t w = 0; w < words.size(); ++w)
                {
                    if (w)
                    {
                        out.push_back(' ');
                    }
                    out.append(words[w]);
                }
            }
            else if ((options.align == IDC_ALIGN_JUSTIFY || options.align == IDC_ALIGN_JUSTIFY_PAR) &&
                     words.size() >= 2)
            {
                const bool finalParagraphLine = i + 1 >= lines.size() || Blank(lines[i + 1].text);
                if (options.align != IDC_ALIGN_JUSTIFY_PAR || !finalParagraphLine || lines.size() == 1 ||
                    letters * 4 > contentWidth * 3)
                {
                    const size_t spaces = contentWidth > wordUtf16Sum ? contentWidth - wordUtf16Sum : words.size() - 1;
                    out.append(minIndent, ' ');
                    const size_t gaps = words.size() - 1;
                    const size_t baseGap = spaces / gaps;
                    const size_t extraThreshold = gaps - spaces % gaps;
                    for (size_t w = 0; w < words.size(); ++w)
                    {
                        out.append(words[w]);
                        if (w < gaps)
                        {
                            out.append(baseGap + (w >= extraThreshold ? 1 : 0), ' ');
                        }
                    }
                }
                else
                {
                    out.append(minIndent, ' ');
                    for (size_t w = 0; w < words.size(); ++w)
                    {
                        if (w)
                        {
                            out.push_back(' ');
                        }
                        out.append(words[w]);
                    }
                }
            }
            else
            {
                out.append(minIndent, ' ');
                for (size_t w = 0; w < words.size(); ++w)
                {
                    if (w)
                    {
                        out.push_back(' ');
                    }
                    out.append(words[w]);
                }
            }
            out.append(line.eol);
            ++emittedLines;
        }
    }
    else if (id == IDM_EDIT_SORTLINES)
    {
        const auto profile = (!options.ignoreCase && !options.logical)
                                 ? InspectUtf8(source, options.order == IDC_SORT_ASC || options.order == IDC_SORT_DESC)
                                 : Utf8Profile{};
        const bool canUseUtf8 = !options.ignoreCase && !options.logical && profile.validUtf8 &&
                                (options.order == IDC_SORT_NONE || options.order == IDC_SORT_SHUFFLE ||
                                 !(profile.hasHighBmp && profile.hasSupplementary));
        const LRESULT targetCol = rectangular ? min(caretColumn, anchorColumn) : caretColumn;
        const bool adjacentDup = (options.order == IDC_SORT_ASC || options.order == IDC_SORT_DESC) &&
                                 !options.columnSort && !options.group && !options.logical;
        out.reserve(source.size());
        auto emitSortedLine = [&](std::string_view text)
        {
            if (emittedLines)
            {
                out.append(eol);
            }
            out.append(text);
            ++emittedLines;
        };
        if (canUseUtf8 && !options.columnSort && !options.group)
        {
            std::vector<std::string_view> keys;
            keys.reserve(lines.size());
            for (const auto& line : lines)
            {
                keys.push_back(line.text);
            }
            if (options.order == IDC_SORT_SHUFFLE)
            {
                std::mt19937 engine(std::random_device{}());
                std::shuffle(keys.begin(), keys.end(), engine);
            }
            else if (options.order != IDC_SORT_NONE)
            {
                std::stable_sort(keys.begin(), keys.end(),
                                 [&](std::string_view a, std::string_view b)
                                 {
                                     return options.order == IDC_SORT_DESC ? a.compare(b) > 0 : a.compare(b) < 0;
                                 });
            }
            if (adjacentDup && (options.remove || options.unique || options.merge))
            {
                for (size_t i = 0; i < keys.size();)
                {
                    size_t j = i + 1;
                    while (j < keys.size() && keys[j] == keys[i])
                    {
                        ++j;
                    }
                    const size_t runLen = j - i;
                    if (!((options.remove && runLen > 1) || (options.unique && runLen == 1)))
                    {
                        if (options.merge)
                        {
                            emitSortedLine(keys[i]);
                        }
                        else
                        {
                            for (size_t k = i; k < j; ++k)
                            {
                                emitSortedLine(keys[k]);
                            }
                        }
                    }
                    i = j;
                }
            }
            else if (options.remove || options.unique || options.merge)
            {
                std::unordered_map<std::string_view, size_t> count;
                if (options.remove || options.unique)
                {
                    count.reserve(keys.size());
                    for (std::string_view k : keys)
                    {
                        ++count[k];
                    }
                }
                std::unordered_set<std::string_view> emitted;
                if (options.merge)
                {
                    emitted.reserve(keys.size());
                }
                for (std::string_view k : keys)
                {
                    if ((options.remove && count[k] > 1) || (options.unique && count[k] == 1) ||
                        (options.merge && !emitted.insert(k).second))
                    {
                        continue;
                    }
                    emitSortedLine(k);
                }
            }
            else
            {
                for (std::string_view k : keys)
                {
                    emitSortedLine(k);
                }
            }
        }
        else if (canUseUtf8)
        {
            struct Utf8SortItem
            {
                std::string_view full, key, ext;
            };
            std::vector<Utf8SortItem> items;
            items.reserve(lines.size());
            for (const auto& line : lines)
            {
                const auto full = line.text;
                const auto colKey = options.columnSort ? SliceFromColumnUtf8(full, targetCol, tab) : full;
                std::string_view ext;
                if (options.group)
                {
                    const auto dot = colKey.rfind('.');
                    if (dot != std::string_view::npos)
                    {
                        ext = colKey.substr(dot);
                    }
                }
                items.push_back({full, colKey, ext});
            }
            if (options.order == IDC_SORT_SHUFFLE)
            {
                std::mt19937 engine(std::random_device{}());
                std::shuffle(items.begin(), items.end(), engine);
            }
            else if (options.order != IDC_SORT_NONE)
            {
                std::stable_sort(items.begin(), items.end(),
                                 [&](const Utf8SortItem& x, const Utf8SortItem& y)
                                 {
                                     int compare = options.group ? x.ext.compare(y.ext) : 0;
                                     if (!compare)
                                     {
                                         compare = x.key.compare(y.key);
                                     }
                                     if (!compare)
                                     {
                                         compare = x.full.compare(y.full);
                                     }
                                     return options.order == IDC_SORT_DESC ? compare > 0 : compare < 0;
                                 });
            }
            std::unordered_map<std::string_view, size_t> count;
            if (options.remove || options.unique)
            {
                count.reserve(items.size());
                for (const auto& item : items)
                {
                    ++count[item.full];
                }
            }
            std::unordered_set<std::string_view> emitted;
            if (options.merge)
            {
                emitted.reserve(items.size());
            }
            for (const auto& item : items)
            {
                if ((options.remove && count[item.full] > 1) || (options.unique && count[item.full] == 1) ||
                    (options.merge && !emitted.insert(item.full).second))
                {
                    continue;
                }
                emitSortedLine(item.full);
            }
        }
        else
        {
            auto fullKey = [&](std::string_view lineText)
            {
                auto wide = TRANSFORM_WIDE(std::string(lineText));
                if (options.ignoreCase && !wide.empty())
                {
                    int size = LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_UPPERCASE, wide.data(),
                                             static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr, 0);
                    std::wstring mapped(size, L'\0');
                    if (size && LCMapStringEx(LOCALE_NAME_USER_DEFAULT, LCMAP_UPPERCASE, wide.data(),
                                              static_cast<int>(wide.size()), mapped.data(), size, nullptr, nullptr, 0))
                    {
                        wide = std::move(mapped);
                    }
                }
                return wide;
            };
            auto key = [&](std::wstring_view wide)
            {
                size_t position = 0;
                LRESULT column = 0;
                while (position < wide.size() && column < targetCol)
                {
                    if (wide[position] == L'\t')
                    {
                        auto next = column + tab - column % tab;
                        if (next > targetCol)
                        {
                            break;
                        }
                        column = next;
                        ++position;
                    }
                    else
                    {
                        ++column;
                        if (wide[position] >= 0xD800 && wide[position] <= 0xDBFF && position + 1 < wide.size())
                        {
                            ++position;
                        }
                        ++position;
                    }
                }
                return std::wstring(wide.substr(position));
            };
            struct SortKeys
            {
                std::wstring full, column, extension;
            };
            std::vector<SortKeys> keys;
            std::vector<size_t> order;
            keys.reserve(lines.size());
            order.reserve(lines.size());
            for (size_t i = 0; i < lines.size(); ++i)
            {
                auto full = fullKey(lines[i].text);
                auto column = options.columnSort ? key(full) : std::wstring{};
                std::wstring extension;
                if (options.group)
                {
                    const auto& base = options.columnSort ? column : full;
                    const auto dot = base.find_last_of(L'.');
                    if (dot != std::wstring::npos)
                    {
                        extension = base.substr(dot);
                    }
                }
                keys.push_back({std::move(full), std::move(column), std::move(extension)});
                order.push_back(i);
            }
            if (options.order == IDC_SORT_SHUFFLE)
            {
                std::mt19937 engine(std::random_device{}());
                std::shuffle(order.begin(), order.end(), engine);
            }
            else if (options.order != IDC_SORT_NONE)
            {
                std::stable_sort(order.begin(), order.end(),
                                 [&](size_t a, size_t b)
                                 {
                                     const auto& x = keys[a];
                                     const auto& y = keys[b];
                                     const auto& xKey = options.columnSort ? x.column : x.full;
                                     const auto& yKey = options.columnSort ? y.column : y.full;
                                     int compare = options.group ? x.extension.compare(y.extension) : 0;
                                     if (!compare)
                                     {
                                         compare = options.logical ? StrCmpLogicalW(xKey.c_str(), yKey.c_str())
                                                                   : xKey.compare(yKey);
                                     }
                                     if (!compare && (options.columnSort || options.group))
                                     {
                                         compare = options.logical ? StrCmpLogicalW(x.full.c_str(), y.full.c_str())
                                                                   : x.full.compare(y.full);
                                     }
                                     return options.order == IDC_SORT_DESC ? compare > 0 : compare < 0;
                                 });
            }
            if (adjacentDup && (options.remove || options.unique || options.merge))
            {
                for (size_t i = 0; i < order.size();)
                {
                    size_t j = i + 1;
                    while (j < order.size() && keys[order[j]].full == keys[order[i]].full)
                    {
                        ++j;
                    }
                    const size_t runLen = j - i;
                    if (!((options.remove && runLen > 1) || (options.unique && runLen == 1)))
                    {
                        if (options.merge)
                        {
                            emitSortedLine(lines[order[i]].text);
                        }
                        else
                        {
                            for (size_t k = i; k < j; ++k)
                            {
                                emitSortedLine(lines[order[k]].text);
                            }
                        }
                    }
                    i = j;
                }
            }
            else
            {
                std::unordered_map<std::wstring_view, size_t> count;
                if (options.remove || options.unique)
                {
                    count.reserve(keys.size());
                    for (const auto& k : keys)
                    {
                        ++count[k.full];
                    }
                }
                std::unordered_set<std::wstring_view> emitted;
                if (options.merge)
                {
                    emitted.reserve(keys.size());
                }
                for (size_t i : order)
                {
                    const std::wstring_view k = keys[i].full;
                    if ((options.remove && count[k] > 1) || (options.unique && count[k] == 1) ||
                        (options.merge && !emitted.insert(k).second))
                    {
                        continue;
                    }
                    emitSortedLine(lines[i].text);
                }
            }
        }
        if (emittedLines)
        {
            out.append(finalEol);
        }
    }
    else if (id == IDM_EDIT_COLUMNWRAP)
    {
        const auto profile = InspectUtf8(source, false);
        const size_t colLimit = static_cast<size_t>(options.column);
        out.reserve(source.size() + lines.size() * eol.size());
        if (profile.validUtf8)
        {
            for (const auto& line : lines)
            {
                const auto lineText = line.text;
                if (profile.ascii)
                {
                    size_t offset = 0;
                    while (lineText.size() - offset > colLimit)
                    {
                        size_t split = lineText.rfind(' ', offset + colLimit);
                        if (split == std::string_view::npos || split <= offset)
                        {
                            split = offset + colLimit;
                        }
                        out.append(lineText.substr(offset, split - offset));
                        out.append(eol);
                        offset = split;
                        while (offset < lineText.size() && lineText[offset] == ' ')
                        {
                            ++offset;
                        }
                    }
                    out.append(lineText.substr(offset));
                    out.append(line.eol);
                }
                else
                {
                    size_t offset = 0;
                    while (offset < lineText.size())
                    {
                        size_t pos = offset;
                        size_t units = 0;
                        size_t lastSpace = std::string_view::npos;
                        size_t splitOver = offset;
                        size_t unitsAtOver = 0;
                        size_t overCharBytes = 0;
                        bool exceeded = false;
                        while (pos < lineText.size())
                        {
                            const auto b = static_cast<unsigned char>(lineText[pos]);
                            const size_t charBytes = b < 0x80 ? 1 : b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                            const size_t charUnits = charBytes == 4 ? 2 : 1;
                            if (units + charUnits > colLimit)
                            {
                                exceeded = true;
                                splitOver = pos;
                                unitsAtOver = units;
                                overCharBytes = charBytes;
                                break;
                            }
                            if (b == ' ')
                            {
                                lastSpace = pos;
                            }
                            units += charUnits;
                            pos += charBytes;
                        }
                        if (!exceeded)
                        {
                            break;
                        }
                        if (lineText[splitOver] == ' ')
                        {
                            lastSpace = splitOver;
                        }
                        size_t splitByte = splitOver;
                        if (lastSpace != std::string_view::npos && lastSpace > offset)
                        {
                            splitByte = lastSpace;
                        }
                        else if (overCharBytes == 4 && unitsAtOver < colLimit)
                        {
                            if (splitOver == offset)
                            {
                                splitByte = (std::min)(lineText.size(), splitOver + overCharBytes);
                            }
                        }
                        if (splitByte == offset)
                        {
                            splitByte = (std::min)(lineText.size(), offset + overCharBytes);
                        }
                        out.append(lineText.substr(offset, splitByte - offset));
                        out.append(eol);
                        offset = splitByte;
                        while (offset < lineText.size() && lineText[offset] == ' ')
                        {
                            ++offset;
                        }
                    }
                    out.append(lineText.substr(offset));
                    out.append(line.eol);
                }
                ++emittedLines;
            }
        }
        else
        {
            for (const auto& line : lines)
            {
                auto wide = TRANSFORM_WIDE(std::string(line.text));
                size_t offset = 0;
                while (wide.size() - offset > colLimit)
                {
                    size_t split = wide.rfind(L' ', offset + colLimit);
                    if (split == std::wstring::npos || split <= offset)
                    {
                        split = offset + colLimit;
                    }
                    if (split < wide.size() && wide[split] >= 0xDC00 && wide[split] <= 0xDFFF)
                    {
                        if (split == offset + 1)
                        {
                            ++split;
                        }
                        else
                        {
                            --split;
                        }
                    }
                    if (split == offset)
                    {
                        split = min(wide.size(), offset + 2);
                    }
                    out.append(files::ToUtf8(wide.substr(offset, split - offset)));
                    out.append(eol);
                    offset = split;
                    while (offset < wide.size() && wide[offset] == L' ')
                    {
                        ++offset;
                    }
                }
                out.append(files::ToUtf8(wide.substr(offset)));
                out.append(line.eol);
                ++emittedLines;
            }
        }
    }
    else
    {
        out.reserve(source.size());
        for (const auto& line : lines)
        {
            out.append(line.text);
            out.append(line.eol);
            ++emittedLines;
        }
    }
    Replace(d, r, out);
    if (rectangular && emittedLines)
    {
        const auto first = min(caretLine, anchorLine), last = first + static_cast<LRESULT>(emittedLines) - 1;
        auto newCaretLine = caretLine < anchorLine ? first : last;
        auto newAnchorLine = caretLine < anchorLine ? last : first;
        d.Send(SCI_SETSELECTIONMODE, SC_SEL_RECTANGLE);
        d.Send(SCI_SETRECTANGULARSELECTIONCARET, d.Send(SCI_FINDCOLUMN, newCaretLine, caretColumn));
        d.Send(SCI_SETRECTANGULARSELECTIONANCHOR, d.Send(SCI_FINDCOLUMN, newAnchorLine, anchorColumn));
    }
    return true;
}
