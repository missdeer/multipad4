// Selection-range and conversion semantics adapted from notepad4 Edit.cpp.
#include "EditWhitespace.h"
#include "EditSelection.h"
#include "SimdText.h"
#include "resource.h"
namespace
{
void Replace(EditorDocument& d, LRESULT start, LRESULT end, const std::string& input, const std::string& output)
{
    if (input == output)
    {
        return;
    }
    d.Send(SCI_BEGINUNDOACTION);
    d.Send(SCI_SETTARGETRANGE, start, end);
    d.Send(SCI_REPLACETARGET, output.size(), reinterpret_cast<LPARAM>(output.data()));
    d.Send(SCI_ENDUNDOACTION);
}
} // namespace
bool ExecuteWhitespaceEdit(EditorDocument& d, UINT id)
{
    if (id != IDM_EDIT_TRIMLINES && id != IDM_EDIT_TRIMLEAD && id != IDM_EDIT_COMPRESSWS &&
        id != IDM_EDIT_CONVERTTABS && id != IDM_EDIT_CONVERTTABS2 && id != IDM_EDIT_CONVERTSPACES &&
        id != IDM_EDIT_CONVERTSPACES2)
    {
        return false;
    }
    if (d.Send(SCI_GETREADONLY))
    {
        return true;
    }
    if (id == IDM_EDIT_TRIMLINES || id == IDM_EDIT_TRIMLEAD)
    {
        const bool rectangle = d.Send(SCI_SELECTIONISRECTANGLE) != 0;
        const bool selection = !rectangle && !d.Send(SCI_GETSELECTIONEMPTY);
        if (!d.FastView() && d.Send(SCI_GETSELECTIONS) <= 1)
        {
            d.search.lastMatchStart = d.search.lastMatchEnd = -1;
            const auto total = d.Send(SCI_GETLENGTH);
            const auto start = selection ? d.Send(SCI_GETSELECTIONSTART) : 0;
            const auto end = selection ? d.Send(SCI_GETSELECTIONEND) : total;
            if (start >= end)
            {
                return true;
            }
            const auto firstLine = d.Send(SCI_LINEFROMPOSITION, start);
            const auto lastLine = d.Send(SCI_LINEFROMPOSITION, end);
            const auto nextMarked = d.Send(SCI_MARKERNEXT, (std::max)(LRESULT(0), firstLine - 1), -1);
            const bool hasMarkers = nextMarked >= 0 && nextMarked <= lastLine + 1;
            const auto input = d.Range(static_cast<size_t>(start), static_cast<size_t>(end - start));
            const auto oldCaret = d.Send(rectangle ? SCI_GETRECTANGULARSELECTIONCARET : SCI_GETCURRENTPOS);
            const auto oldAnchor = d.Send(rectangle ? SCI_GETRECTANGULARSELECTIONANCHOR : SCI_GETANCHOR);
            LRESULT caretDelta = 0, anchorDelta = 0;
            std::string output;
            struct DelSpan
            {
                LRESULT start, len;
            };
            std::vector<DelSpan> deletions;
            size_t copied = 0;
            auto recordDelete = [&](size_t localStart, size_t localEnd)
            {
                if (localStart >= localEnd)
                {
                    return;
                }
                const LRESULT delStart = start + static_cast<LRESULT>(localStart);
                const LRESULT delEnd = start + static_cast<LRESULT>(localEnd);
                const LRESULT delLen = delEnd - delStart;
                if (hasMarkers)
                {
                    deletions.push_back({delStart, delLen});
                    return;
                }
                if (output.empty() && copied == 0)
                {
                    output.reserve(input.size());
                }
                output.append(input.data() + copied, localStart - copied);
                copied = localEnd;
                if (oldCaret >= delEnd)
                {
                    caretDelta += delLen;
                }
                else if (oldCaret > delStart)
                {
                    caretDelta += oldCaret - delStart;
                }
                if (oldAnchor >= delEnd)
                {
                    anchorDelta += delLen;
                }
                else if (oldAnchor > delStart)
                {
                    anchorDelta += oldAnchor - delStart;
                }
            };
            if (id == IDM_EDIT_TRIMLINES)
            {
                const bool endAtLineEnd =
                    end == total || d.Send(SCI_GETCHARAT, end) == '\r' || d.Send(SCI_GETCHARAT, end) == '\n';
                size_t pos = 0;
                while (pos < input.size())
                {
                    const auto eol = input.find_first_of("\r\n", pos);
                    const bool hasEol = eol != std::string::npos;
                    if (!hasEol && !endAtLineEnd)
                    {
                        break;
                    }
                    const size_t lineEnd = hasEol ? eol : input.size();
                    size_t trimStart = lineEnd;
                    while (trimStart > pos && (input[trimStart - 1] == ' ' || input[trimStart - 1] == '\t'))
                    {
                        --trimStart;
                    }
                    if (trimStart < lineEnd)
                    {
                        recordDelete(trimStart, lineEnd);
                    }
                    if (!hasEol)
                    {
                        break;
                    }
                    pos = eol + 1;
                    if (input[eol] == '\r' && pos < input.size() && input[pos] == '\n')
                    {
                        ++pos;
                    }
                }
            }
            else
            {
                bool atLineStart =
                    start == 0 || d.Send(SCI_GETCHARAT, start - 1) == '\r' || d.Send(SCI_GETCHARAT, start - 1) == '\n';
                if (start > 0 && d.Send(SCI_GETCHARAT, start - 1) == '\r' && input[0] == '\n')
                {
                    atLineStart = false;
                }
                size_t pos = 0;
                while (pos < input.size())
                {
                    if (atLineStart)
                    {
                        size_t trimEnd = pos;
                        while (trimEnd < input.size() && (input[trimEnd] == ' ' || input[trimEnd] == '\t'))
                        {
                            ++trimEnd;
                        }
                        if (trimEnd > pos)
                        {
                            recordDelete(pos, trimEnd);
                        }
                        pos = trimEnd;
                    }
                    const auto eol = input.find_first_of("\r\n", pos);
                    if (eol == std::string::npos)
                    {
                        break;
                    }
                    pos = eol + 1;
                    if (input[eol] == '\r' && pos < input.size() && input[pos] == '\n')
                    {
                        ++pos;
                    }
                    atLineStart = true;
                }
            }
            if (deletions.empty() && copied == 0)
            {
                return true;
            }
            if (!hasMarkers)
            {
                output.append(input.data() + copied, input.size() - copied);
            }
            // Scintilla clears virtual space when a deletion reaches the endpoint.
            const auto caretSpace = rectangle ? d.Send(SCI_GETRECTANGULARSELECTIONCARETVIRTUALSPACE) : 0;
            const auto anchorSpace = rectangle ? d.Send(SCI_GETRECTANGULARSELECTIONANCHORVIRTUALSPACE) : 0;
            d.Send(SCI_BEGINUNDOACTION);
            if (hasMarkers)
            {
                for (auto it = deletions.rbegin(); it != deletions.rend(); ++it)
                {
                    d.Send(SCI_DELETERANGE, it->start, it->len);
                }
            }
            else
            {
                d.Send(SCI_SETTARGETRANGE, start, end);
                d.Send(SCI_REPLACETARGET, output.size(), reinterpret_cast<LPARAM>(output.data()));
                if (rectangle)
                {
                    // SCI_SETSELECTION does not clamp positions if the replacement failed.
                    if (d.Send(SCI_GETLENGTH) != static_cast<LRESULT>(output.size()))
                    {
                        d.Send(SCI_ENDUNDOACTION);
                        return true;
                    }
                    // Set both endpoints together to avoid building a temporary rectangle from line zero.
                    d.Send(SCI_SETSELECTION, oldCaret - caretDelta, oldAnchor - anchorDelta);
                    d.Send(SCI_CHANGESELECTIONMODE, SC_SEL_RECTANGLE);
                }
                else
                {
                    d.Send(SCI_SETSEL, oldAnchor - anchorDelta, oldCaret - caretDelta);
                }
            }
            if (caretSpace)
            {
                d.Send(SCI_SETRECTANGULARSELECTIONCARETVIRTUALSPACE, caretSpace);
            }
            if (anchorSpace)
            {
                d.Send(SCI_SETRECTANGULARSELECTIONANCHORVIRTUALSPACE, anchorSpace);
            }
            d.Send(SCI_ENDUNDOACTION);
            return true;
        }
        struct Restore
        {
            EditorDocument& d;
            SearchState saved;
            ~Restore()
            {
                d.search = std::move(saved);
                d.search.lastMatchStart = d.search.lastMatchEnd = -1;
            }
        } restore{d, d.search};
        d.search = {};
        d.search.regex = true;
        d.search.findText = id == IDM_EDIT_TRIMLINES ? L"[ \\t]+$" : L"^[ \\t]+";
        d.ReplaceAll(selection);
        return true;
    }
    if (RejectRectangularEdit(d.hwnd))
    {
        return true;
    }
    const auto total = d.Send(SCI_GETLENGTH);
    auto start = d.Send(SCI_GETSELECTIONSTART), end = d.Send(SCI_GETSELECTIONEND);
    if (id == IDM_EDIT_COMPRESSWS)
    {
        if (start == end)
        {
            start = 0;
            end = total;
        }
        const auto input = d.Range(start, end - start);
        const char following = end < total ? static_cast<char>(d.Send(SCI_GETCHARAT, end)) : '\n';
        char previous = start ? static_cast<char>(d.Send(SCI_GETCHARAT, start - 1)) : '\n';
        std::string output;
        output.reserve(input.size());
        for (size_t i = 0; i < input.size();)
        {
            const char character = input[i++];
            if (character != ' ' && character != '\t')
            {
                previous = character;
                output += character;
            }
            else if (previous != '\n' && previous != '\r')
            {
                while (i < input.size() && (input[i] == ' ' || input[i] == '\t'))
                {
                    ++i;
                }
                const char next = i < input.size() ? input[i] : following;
                if (next != '\n' && next != '\r')
                {
                    previous = ' ';
                    output += ' ';
                }
            }
        }
        Replace(d, start, end, input, output);
        return true;
    }
    if (start == end)
    {
        return true;
    }
    start = d.Send(SCI_POSITIONFROMLINE, d.Send(SCI_LINEFROMPOSITION, start));
    const auto input = d.Range(start, end - start);
    const auto width = static_cast<size_t>(max<LRESULT>(1, d.Send(SCI_GETTABWIDTH)));
    const bool indentOnly = id == IDM_EDIT_CONVERTTABS2 || id == IDM_EDIT_CONVERTSPACES2;
    if (simd::IsValidUtf8(input))
    {
        std::string output;
        output.reserve(input.size());
        bool leading = true;
        size_t column = 0;
        const size_t length = input.size();
        if (id == IDM_EDIT_CONVERTTABS || id == IDM_EDIT_CONVERTTABS2)
        {
            for (size_t index = 0; index < length;)
            {
                const auto b = static_cast<unsigned char>(input[index]);
                if (b < 0x80)
                {
                    const char c = static_cast<char>(b);
                    if (c == '\t' && (!indentOnly || leading))
                    {
                        output.append(width - column % width, ' ');
                        column = 0;
                    }
                    else
                    {
                        ++column;
                        if (c == '\r' || c == '\n')
                        {
                            column = 0;
                            leading = true;
                        }
                        else if (c != ' ')
                        {
                            leading = false;
                        }
                        output += c;
                    }
                    ++index;
                }
                else
                {
                    const size_t charBytes = b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                    const size_t count = (std::min)(charBytes, length - index);
                    column += (count == 4 ? 2 : 1);
                    leading = false;
                    output.append(input.data() + index, count);
                    index += count;
                }
            }
        }
        else
        {
            std::string spaces;
            for (size_t index = 0; index < length;)
            {
                const auto b = static_cast<unsigned char>(input[index]);
                if (b < 0x80)
                {
                    const char c = static_cast<char>(b);
                    if ((c == ' ' || c == '\t') && (!indentOnly || leading))
                    {
                        spaces += c;
                        if (spaces.size() == width - column % width || c == '\t')
                        {
                            const char next = index + 1 < length ? input[index + 1] : '\0';
                            if (spaces.size() > 1 || next == ' ' || next == '\t')
                            {
                                output += '\t';
                            }
                            else
                            {
                                output += c;
                            }
                            column = 0;
                            spaces.clear();
                        }
                    }
                    else
                    {
                        column += spaces.size() + 1;
                        output += spaces;
                        spaces.clear();
                        if (c == '\n' || c == '\r')
                        {
                            column = 0;
                            leading = true;
                        }
                        else
                        {
                            leading = false;
                        }
                        output += c;
                    }
                    ++index;
                }
                else
                {
                    const size_t charBytes = b < 0xE0 ? 2 : b < 0xF0 ? 3 : 4;
                    const size_t count = (std::min)(charBytes, length - index);
                    column += spaces.size() + (count == 4 ? 2 : 1);
                    output += spaces;
                    spaces.clear();
                    leading = false;
                    output.append(input.data() + index, count);
                    index += count;
                }
            }
            output += spaces;
        }
        Replace(d, start, end, input, output);
        return true;
    }
    auto wide = files::FromUtf8(input);
    const auto length = wide.size();
    wide += L'\0';
    std::wstring output;
    bool leading = true;
    size_t column = 0;
    if (id == IDM_EDIT_CONVERTTABS || id == IDM_EDIT_CONVERTTABS2)
    {
        for (size_t index = 0; index < length; ++index)
        {
            wchar_t c = wide[index];
            if (c == L'\t' && (!indentOnly || leading))
            {
                output.append(width - column % width, L' ');
                column = 0;
            }
            else
            {
                ++column;
                if (c == L'\r' || c == L'\n')
                {
                    column = 0;
                    leading = true;
                }
                else if (c != L' ')
                {
                    leading = false;
                }
                output += c;
            }
        }
    }
    else
    {
        std::wstring spaces;
        for (size_t index = 0; index < length; ++index)
        {
            wchar_t c = wide[index];
            if ((c == L' ' || c == L'\t') && (!indentOnly || leading))
            {
                spaces += c;
                if (spaces.size() == width - column % width || c == L'\t')
                {
                    if (spaces.size() > 1 || wide[index + 1] == L' ' || wide[index + 1] == L'\t')
                    {
                        output += L'\t';
                    }
                    else
                    {
                        output += c;
                    }
                    column = 0;
                    spaces.clear();
                }
            }
            else
            {
                column += spaces.size() + 1;
                output += spaces;
                spaces.clear();
                if (c == L'\n' || c == L'\r')
                {
                    column = 0;
                    leading = true;
                }
                else
                {
                    leading = false;
                }
                output += c;
            }
        }
        output += spaces;
    }
    Replace(d, start, end, input, files::ToUtf8(output));
    return true;
}
