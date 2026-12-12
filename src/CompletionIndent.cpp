#include "LanguageConfiguration.h"
// Adapted from pinned notepad4 EditAutoC.cpp, with explicit document state.
// See 3rdparty/notepad4/License.txt for original copyright and license.
#include "StyleManager.h"
#include "../3rdparty/notepad4/src/EditLexer.h"
#include "resource.h"
#include <algorithm>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <shlwapi.h>
#include <bit>
#include <emmintrin.h>
namespace
{
bool Same(const char* a, const char* b)
{
    return strcmp(a, b) == 0;
}
bool IsASpaceOrTab(char ch)
{
    return ch == ' ' || ch == '\t';
}
bool IsAlpha(char ch)
{
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z');
}
void* Allocate(size_t size)
{
    return calloc(1, size);
}
LRESULT IndentationBytes(EditorDocument& document, LRESULT start, LRESULT length)
{
    if (length <= 0)
    {
        return 0;
    }
    const auto segments = document.Segments(static_cast<size_t>(start), static_cast<size_t>(length));
    LRESULT indentation = 0;
    const auto space = _mm_set1_epi8(' '), tab = _mm_set1_epi8('\t');
    for (const std::string_view segment : {segments.first, segments.second})
    {
        const char* bytes = segment.data();
        const LRESULT count = static_cast<LRESULT>(segment.size());
        LRESULT spaces = 0;
        while (spaces + 16 <= count)
        {
            const auto value = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bytes + spaces));
            const auto other = static_cast<unsigned>(~_mm_movemask_epi8(
                                   _mm_or_si128(_mm_cmpeq_epi8(value, space), _mm_cmpeq_epi8(value, tab)))) &
                               0xffff;
            if (other)
            {
                spaces += std::countr_zero(other);
                break;
            }
            spaces += 16;
        }
        while (spaces < count && IsASpaceOrTab(bytes[spaces]))
        {
            ++spaces;
        }
        indentation += spaces;
        if (spaces != count)
        {
            break;
        }
    }
    return indentation;
}
bool ContainsTransaction(EditorDocument& document, LRESULT first, LRESULT last)
{
    if (last <= first)
    {
        return false;
    }
    const auto segments = document.Segments(static_cast<size_t>(first), static_cast<size_t>(last - first));
    constexpr std::string_view needle = "transaction";
    auto eq = [](char a, char b) noexcept
    {
        return (a >= 'A' && a <= 'Z' ? static_cast<char>(a + ('a' - 'A')) : a) == b;
    };
    std::string bridge;
    for (const std::string_view segment : {segments.first, segments.second})
    {
        if (segment.empty())
        {
            continue;
        }
        const size_t nul = segment.find('\0');
        const auto view = segment.substr(0, nul);
        if (!bridge.empty())
        {
            const size_t prefix = (std::min)(view.size(), needle.size() - 1);
            bridge.append(view.substr(0, prefix));
            if (std::search(bridge.begin(), bridge.end(), needle.begin(), needle.end(), eq) != bridge.end())
            {
                return true;
            }
        }
        if (std::search(view.begin(), view.end(), needle.begin(), needle.end(), eq) != view.end())
        {
            return true;
        }
        if (nul != std::string_view::npos)
        {
            return false;
        }
        const size_t keep = (std::min)(view.size(), needle.size() - 1);
        bridge.assign(view.substr(view.size() - keep));
    }
    return false;
}
} // namespace
enum AutoIndentType
{
    AutoIndentType_None,
    AutoIndentType_IndentOnly,
    AutoIndentType_IndentAndClose,
};

static const char* EditKeywordIndent(const LanguageDefinition* pLex, int dialect, const char* head,
                                     AutoIndentType* indent, EditorDocument& document, LRESULT headPosition,
                                     LRESULT lineEnd)
{
    char word[16] = "";
    char word_low[16] = "";
    int length = 0;
    const char* endPart = nullptr;
    *indent = AutoIndentType_None;

    while (*head && length < 15)
    {
        const char lower = static_cast<char>(tolower(static_cast<unsigned char>(*head)));
        if (lower < 'a' || lower > 'z')
        {
            break;
        }
        word[length] = *head;
        word_low[length] = lower;
        ++length;
        ++head;
    }

    switch (pLex->rid)
    {
    // case NP2LEX_AUTOIT3:
    case NP2LEX_BASH:
        if (dialect == IDM_LEXER_CSHELL)
        {
            if (Same(word, "if"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "endif";
            }
            else if (Same(word, "switch"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "endsw";
            }
            else if (Same(word, "foreach") || Same(word, "while"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "end";
            }
        }
        else
        {
            if (Same(word, "if"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "fi";
            }
            else if (Same(word, "case"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "esac";
            }
            else if (Same(word, "do"))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "done";
            }
        }
        break;

    case NP2LEX_CMAKE:
        if (Same(word, "function"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endfunction()";
        }
        else if (Same(word, "macro"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endmacro()";
        }
        else if (Same(word, "if"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endif()";
        }
        else if (Same(word, "foreach"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endforeach()";
        }
        else if (Same(word, "while"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endwhile()";
        }
        break;
        // case NP2LEX_CPP:
        // case NP2LEX_RESOURCESCRIPT:

        // case NP2LEX_INNOSETUP:

    case NP2LEX_JULIA:
    {
        LPCSTR pKeywords = pLex->pszKeyWords[1];
        LPCSTR p = strstr(pKeywords, word);
        if (p == pKeywords || (p != nullptr && p[-1] == ' '))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "end";
        }
    }
    break;

    case NP2LEX_LUA:
        if (Same(word, "function") || Same(word, "if") || Same(word, "do"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "end";
        }
        break;

    case NP2LEX_MAKEFILE:
        if (Same(word, "if"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endif";
        }
        else if (Same(word, "define"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endef";
        }
        else if (Same(word, "for"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "endfor";
        }
        break;
    case NP2LEX_MATLAB:
        if (Same(word, "function"))
        {
            *indent = AutoIndentType_IndentOnly;
            // 'end' is optional
        }
        else if (Same(word, "if") || Same(word, "for") || Same(word, "while") || Same(word, "switch") ||
                 Same(word, "try"))
        {
            *indent = AutoIndentType_IndentAndClose;
            if (dialect == IDM_LEXER_OCTAVE)
            {
                if (Same(word, "if"))
                {
                    endPart = "endif";
                }
                else if (Same(word, "for"))
                {
                    endPart = "endfor";
                }
                else if (Same(word, "while"))
                {
                    endPart = "endwhile";
                }
                else if (Same(word, "switch"))
                {
                    endPart = "endswitch";
                }
                else if (Same(word, "try"))
                {
                    endPart = "end_try_catch";
                }
            }
            if (endPart == nullptr)
            {
                endPart = "end";
            }
        }
        break;

    // case NP2LEX_NSIS:
    // case NP2LEX_PASCAL:
    case NP2LEX_RUBY:
        if (Same(word, "if") || Same(word, "do") || Same(word, "while") || Same(word, "for"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "end";
        }
        break;

    case NP2LEX_SQL:
        if (Same(word_low, "if"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "END IF;";
        }
        else if (Same(word_low, "while"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "END WHILE;";
        }
        else if (Same(word_low, "repeat"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "END REPEAT;";
        }
        else if (Same(word_low, "loop") || Same(word_low, "for"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "END LOOP;";
        }
        else if (Same(word_low, "case"))
        {
            *indent = AutoIndentType_IndentAndClose;
            endPart = "END CASE;";
        }
        else if (Same(word_low, "begin"))
        {
            *indent = AutoIndentType_IndentAndClose;
            if (ContainsTransaction(document, headPosition + length, lineEnd))
            {
                endPart = "COMMIT;";
            }
            else
            {
                endPart = "END";
            }
        }
        else if (Same(word_low, "start"))
        {
            if (ContainsTransaction(document, headPosition + length, lineEnd))
            {
                *indent = AutoIndentType_IndentAndClose;
                endPart = "COMMIT;";
            }
        }
        break;

        // case NP2LEX_VISUALBASIC:
        // case NP2LEX_VBSCRIPT:
        // case NP2LEX_VERILOG:
        // case NP2LEX_VHDL:
    }
    return endPart;
}

void ApplyDocumentAutoIndent(EditorDocument& d)
{
    const auto* pLexCurrent = GetDocumentLexer(d);
    const LRESULT iCurPos = d.Send(SCI_GETCURRENTPOS);
    // const LRESULT iAnchorPos = SciCall_GetAnchor();
    const LRESULT iCurLine = d.Send(SCI_LINEFROMPOSITION, iCurPos);
    // const LRESULT iLineLength = SciCall_GetLineLength(iCurLine);
    // const LRESULT iIndentBefore = SciCall_GetLineIndentation(iCurLine - 1);

    // Move bookmark along with line if inserting lines (pressing return at beginning of line) because Scintilla does
    // not do this for us
    if (iCurLine > 0)
    {
        const LRESULT iPrevLineLength =
            d.Send(SCI_GETLINEENDPOSITION, iCurLine - 1) - d.Send(SCI_POSITIONFROMLINE, iCurLine - 1);
        if (iPrevLineLength == 0)
        {
            const unsigned bitmask = static_cast<unsigned>(d.Send(SCI_MARKERGET, iCurLine - 1));
            if (bitmask & 1)
            {
                d.Send(SCI_MARKERDELETE, iCurLine - 1, 0);
                d.Send(SCI_MARKERADD, iCurLine, 0);
            }
        }
    }

    if (iCurLine > 0 /* && iLineLength <= 2*/)
    {
        const LRESULT iPrevLineLength = d.Send(SCI_LINELENGTH, iCurLine - 1);
        if (iPrevLineLength < 2)
        {
            return;
        }
        const auto previousStart = d.Send(SCI_POSITIONFROMLINE, iCurLine - 1);
        const auto indentation = IndentationBytes(d, previousStart, iPrevLineLength);
        const auto prefixLength = (std::min)(iPrevLineLength, indentation + 16);
        const auto tailStart = (std::max)(LRESULT(0), iPrevLineLength - 5);
        const auto tail = d.Range(previousStart + tailStart, static_cast<size_t>(iPrevLineLength - tailStart));
        auto tailAt = [&](LRESULT offset)
        {
            return static_cast<uint8_t>(tail[static_cast<size_t>(offset - tailStart)]);
        };
        const auto padding = (std::max)(d.Send(SCI_GETINDENT), d.Send(SCI_GETTABWIDTH));
        char* pLineBuf = static_cast<char*>(Allocate(static_cast<size_t>(2 * prefixLength + padding * 2 + 67)));
        if (pLineBuf == nullptr)
        {
            return;
        }

        const int iEOLMode = static_cast<int>(d.Send(SCI_GETEOLMODE));
        AutoIndentType indent = AutoIndentType_None;
        LRESULT iIndentLen = 0;
        int commentStyle = 0;
        try
        {
            const auto segments = d.Segments(static_cast<size_t>(previousStart), static_cast<size_t>(prefixLength));
            memcpy(pLineBuf, segments.first.data(), segments.first.size());
            if (!segments.second.empty())
            {
                memcpy(pLineBuf + segments.first.size(), segments.second.data(), segments.second.size());
            }
        }
        catch (...)
        {
            free(pLineBuf);
            throw;
        }

        int ch = tailAt(iPrevLineLength - 2);
        if (ch == '\r')
        {
            ch = iPrevLineLength >= 3 ? tailAt(iPrevLineLength - 3) : 0;
            iIndentLen = 1;
        }
        if (ch == '{' || ch == '[' || ch == '(')
        {
            indent = AutoIndentType_IndentAndClose;
        }
        else if (ch == ':')
        { // case label/Python
            indent = AutoIndentType_IndentOnly;
        }
        else if (ch == '*' || ch == '!')
        { // indent block comment
            iIndentLen = iPrevLineLength - (2 + iIndentLen);
            if (iIndentLen >= 2 && tailAt(iIndentLen - 2) == '/' && tailAt(iIndentLen - 1) == '*')
            {
                indent = AutoIndentType_IndentOnly;
                commentStyle = 1;
            }
        }

        ch = static_cast<int>(d.Send(SCI_GETCHARAT, d.Send(SCI_POSITIONFROMLINE, iCurLine)));
        const bool closeBrace = (ch == '}' || ch == ']' || ch == ')');
        if (indent == AutoIndentType_IndentAndClose && !closeBrace)
        {
            indent = AutoIndentType_IndentOnly;
        }

        char* pPos;
        const char* endPart = nullptr;
        iIndentLen = indentation;
        pPos = pLineBuf + iIndentLen;
        if (*pPos)
        {
            if (indent == AutoIndentType_None && IsAlpha(*pPos))
            { // indent on keywords
                const int style = static_cast<int>(
                    d.Send(SCI_GETSTYLEINDEXAT, d.Send(SCI_POSITIONFROMLINE, iCurLine - 1) + iIndentLen));
                if (style != 0 && style == pLexCurrent->autoIdentWordStyle)
                {
                    endPart = EditKeywordIndent(pLexCurrent, d.style.dialect, pPos, &indent, d,
                                                previousStart + iIndentLen, previousStart + iPrevLineLength);
                }
            }
            if (indent != AutoIndentType_None)
            {
                *pPos = '\0';
            }
            *pPos = '\0';
        }

        if (indent == AutoIndentType_IndentAndClose && endPart)
        {
            const int level = static_cast<int>(d.Send(SCI_GETFOLDLEVEL, iCurLine));
            if (!(level & SC_FOLDLEVELHEADERFLAG))
            {
                const LRESULT parent = d.Send(SCI_GETFOLDPARENT, iCurLine);
                if (parent >= 0 && parent + 1 == iCurLine)
                {
                    const LRESULT child = d.Send(SCI_GETLASTCHILD, parent, -1);
                    // TODO: check endPart is on this line
                    if (d.Send(SCI_LINELENGTH, child))
                    {
                        indent = AutoIndentType_IndentOnly;
                    }
                }
                else
                {
                    indent = AutoIndentType_None;
                }
            }
        }

        LRESULT iIndentPos = iCurPos;
        if (indent != AutoIndentType_None)
        {
            int pad = static_cast<int>(d.Send(SCI_GETINDENT));
            iIndentPos += iIndentLen;
            ch = ' ';
            if (d.Send(SCI_GETTABINDENTS))
            {
                if (!d.Send(SCI_GETUSETABS))
                {
                    pad = static_cast<int>(d.Send(SCI_GETTABWIDTH));
                    ch = ' ';
                }
                else
                {
                    pad = 1;
                    ch = '\t';
                }
            }
            if (commentStyle)
            {
                iIndentPos += 2;
                *pPos++ = ' ';
                *pPos++ = '*';
            }
            else
            {
                iIndentPos += pad;
                while (pad-- > 0)
                {
                    *pPos++ = static_cast<char>(ch);
                }
            }
            if (indent == AutoIndentType_IndentAndClose)
            {
                switch (iEOLMode)
                {
                default: // SC_EOL_CRLF
                    *pPos++ = '\r';
                    *pPos++ = '\n';
                    break;
                case SC_EOL_LF:
                    *pPos++ = '\n';
                    break;
                case SC_EOL_CR:
                    *pPos++ = '\r';
                    break;
                }
                strncpy(pPos, pLineBuf, iIndentLen + 1);
                pPos += iIndentLen;
                if (endPart)
                {
                    iIndentLen = strlen(endPart);
                    memcpy(pPos, endPart, iIndentLen);
                    pPos += iIndentLen;
                }
            }
            *pPos = '\0';
        }

        if (*pLineBuf)
        {
            d.Send(SCI_ADDTEXT, strlen(pLineBuf), reinterpret_cast<LPARAM>(pLineBuf));
            if (indent != AutoIndentType_None)
            {
                d.Send(SCI_SETSEL, iIndentPos, iIndentPos);
            }

            // const LRESULT iPrevLineStartPos = d.Send(SCI_POSITIONFROMLINE,iCurLine-1);
            // const LRESULT iPrevLineEndPos = d.Send(SCI_GETLINEENDPOSITION,iCurLine-1);
            // const LRESULT iPrevLineIndentPos = SciCall_GetLineIndentPosition(iCurLine - 1);

            // if (iPrevLineEndPos == iPrevLineIndentPos) {
            //	SciCall_DeleteRange(iPrevLineStartPos, iPrevLineEndPos - iPrevLineStartPos);
            // }
        }

        free(pLineBuf);
        // const LRESULT iIndent = SciCall_GetLineIndentation(iCurLine);
        // SciCall_SetLineIndentation(iCurLine, iIndentBefore);
        // iIndentLen = SciCall_GetLineIndentation(iCurLine);
        // if (iIndentLen > 0)
        //	SciCall_SetSel(iAnchorPos + iIndentLen, iCurPos + iIndentLen);
    }
}
