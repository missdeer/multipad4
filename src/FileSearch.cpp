#include "FileSearch.h"
#include "SimdText.h"
#include <windows.h>
#include <shlwapi.h>
#include <emmintrin.h>
#define BOOST_REGEX_STANDALONE
#include <boost/regex.hpp>
#include <algorithm>
#include <array>
#include <cwctype>
#include <stdexcept>
#include <cstring>

namespace files
{
namespace
{
#ifdef MULTIPAD4_FILE_STREAM_TEST
#include "../tests/hooks/FileSearch.cpp.01.inc"
#endif

constexpr size_t StreamSliceBytes = 64 * 1024;
constexpr size_t MaxStreamRegexUnits = 4096;
constexpr size_t MaxStreamRegexRepeat = 1024;

bool IsHighSurrogate(wchar_t c) noexcept
{
    return c >= 0xD800 && c <= 0xDBFF;
}
bool IsLowSurrogate(wchar_t c) noexcept
{
    return c >= 0xDC00 && c <= 0xDFFF;
}

bool IsWordUtf8At(std::string_view sv, size_t offset, size_t& charBytes)
{
    const auto first = static_cast<unsigned char>(sv[offset]);
    if (first < 0x80)
    {
        charBytes = 1;
        return simd::IsAsciiWordChar(first);
    }
    charBytes = first >= 0xF0 ? 4 : first >= 0xE0 ? 3 : first >= 0xC2 ? 2 : 1;
    if (offset + charBytes > sv.size())
    {
        throw std::runtime_error("Truncated encoded search input.");
    }
    simd::DecodedUtf8Char decoded{};
    if (!simd::DecodeUtf8Char(sv.substr(offset, charBytes), decoded))
    {
        throw std::runtime_error("Invalid encoded search input.");
    }
    return simd::IsWordCodeUnit(decoded.units[0]);
}

bool IsWordUtf8Before(std::string_view sv, size_t offset, bool prevTailWord)
{
    if (offset == 0)
    {
        return prevTailWord;
    }
    size_t prev = offset - 1;
    for (int i = 0; i < 3 && prev > 0 && (static_cast<unsigned char>(sv[prev]) & 0xC0) == 0x80; ++i)
    {
        --prev;
    }
    size_t dummy = 0;
    return IsWordUtf8At(sv, prev, dummy);
}

size_t CompleteUtf8End(std::string_view sv) noexcept
{
    if (sv.empty())
    {
        return 0;
    }
    if (static_cast<unsigned char>(sv.back()) < 0x80)
    {
        return sv.size();
    }
    size_t pos = sv.size() - 1;
    for (int i = 0; i < 3 && pos > 0 && (static_cast<unsigned char>(sv[pos]) & 0xC0) == 0x80; ++i)
    {
        --pos;
    }
    const auto lead = static_cast<unsigned char>(sv[pos]);
    if (lead < 0x80)
    {
        return sv.size();
    }
    const size_t expected = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC2 ? 2 : 1;
    return (pos + expected <= sv.size()) ? sv.size() : pos;
}

size_t AlignUtf8BoundaryBack(std::string_view sv, size_t offset) noexcept
{
    while (offset > 0 && offset < sv.size() && (static_cast<unsigned char>(sv[offset]) & 0xC0) == 0x80)
    {
        --offset;
    }
    return offset;
}

void FoldAsciiInto(std::string_view src, std::string& dst)
{
    dst.assign(src);
    size_t at = 0;
    const auto lower = _mm_set1_epi8('A' - 1), upper = _mm_set1_epi8('Z' + 1), bit = _mm_set1_epi8(32);
    for (; at + 16 <= dst.size(); at += 16)
    {
        const auto value = _mm_loadu_si128(reinterpret_cast<const __m128i*>(dst.data() + at));
        const auto letters = _mm_and_si128(_mm_cmpgt_epi8(value, lower), _mm_cmpgt_epi8(upper, value));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst.data() + at), _mm_or_si128(value, _mm_and_si128(letters, bit)));
    }
    for (; at < dst.size(); ++at)
    {
        auto& c = dst[at];
        if (c >= 'A' && c <= 'Z')
        {
            c += 'a' - 'A';
        }
    }
}

void Utf8ToWide(std::string_view sv, std::wstring& wideBuf, bool& isAscii)
{
    isAscii = simd::IsAscii(sv);
    if (sv.empty())
    {
        wideBuf.clear();
        return;
    }
    if (isAscii)
    {
        wideBuf.resize(sv.size());
        const auto* src = reinterpret_cast<const unsigned char*>(sv.data());
        auto* dst = wideBuf.data();
        for (size_t i = 0; i < sv.size(); ++i)
        {
            dst[i] = src[i];
        }
        return;
    }
    const int needed =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sv.data(), static_cast<int>(sv.size()), nullptr, 0);
    if (needed <= 0)
    {
        throw std::runtime_error("Invalid UTF-8.");
    }
    wideBuf.resize(static_cast<size_t>(needed));
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sv.data(), static_cast<int>(sv.size()), wideBuf.data(),
                             needed))
    {
        throw std::runtime_error("Invalid UTF-8.");
    }
}

void BuildWideOffsets(std::string_view sv, const std::wstring& wideBuf, std::vector<uint32_t>& wideOffsets)
{
    wideOffsets.resize(wideBuf.size() + 1);
    size_t byte = 0, character = 0;
    while (byte < sv.size())
    {
        const auto c = static_cast<unsigned char>(sv[byte]);
        const size_t width = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        wideOffsets[character++] = static_cast<uint32_t>(byte);
        if (character < wideBuf.size() && IsHighSurrogate(wideBuf[character - 1]) && IsLowSurrogate(wideBuf[character]))
        {
            wideOffsets[character++] = static_cast<uint32_t>(byte);
        }
        byte += width;
    }
    if (character != wideBuf.size())
    {
        throw std::runtime_error("Invalid character mapping in search input.");
    }
    wideOffsets.back() = static_cast<uint32_t>(sv.size());
}

size_t ByteOffsetForWideCount(std::string_view sv, size_t wideCount, bool isAscii) noexcept
{
    if (isAscii)
    {
        return (std::min)(wideCount, sv.size());
    }
    size_t byte = 0, units = 0;
    while (units < wideCount && byte < sv.size())
    {
        const auto c = static_cast<unsigned char>(sv[byte]);
        const size_t width = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        units += (width == 4) ? 2 : 1;
        byte += width;
    }
    return byte;
}

size_t WidePrevChar(const std::wstring& wideBuf, size_t index) noexcept
{
    size_t prev = index - 1;
    if (prev > 0 && IsLowSurrogate(wideBuf[prev]) && IsHighSurrogate(wideBuf[prev - 1]))
    {
        --prev;
    }
    return prev;
}

size_t WideAdvanceChar(const std::wstring& wideBuf, size_t index) noexcept
{
    if (index >= wideBuf.size())
    {
        return wideBuf.size();
    }
    if (IsHighSurrogate(wideBuf[index]) && index + 1 < wideBuf.size() && IsLowSurrogate(wideBuf[index + 1]))
    {
        return index + 2;
    }
    return index + 1;
}

// Conservative static analyzer for provably bounded, boundary-safe ECMAScript regexes.
class RegexBoundAnalyzer
{
    std::wstring_view pat;
    size_t pos = 0;

    static bool IsHex(wchar_t c) noexcept
    {
        return (c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f') || (c >= L'A' && c <= L'F');
    }
    static bool IsDigit(wchar_t c) noexcept
    {
        return c >= L'0' && c <= L'9';
    }

    std::optional<size_t> ParseNumber()
    {
        if (pos >= pat.size() || !IsDigit(pat[pos]))
        {
            return {};
        }
        size_t value = 0;
        while (pos < pat.size() && IsDigit(pat[pos]))
        {
            value = value * 10 + static_cast<size_t>(pat[pos] - L'0');
            if (value > MaxStreamRegexRepeat)
            {
                return {};
            }
            ++pos;
        }
        return value;
    }

    std::optional<size_t> ParseCharClass()
    {
        ++pos; // consume '['
        if (pos < pat.size() && pat[pos] == L'^')
        {
            ++pos;
        }
        if (pos >= pat.size() || pat[pos] == L']')
        {
            return {};
        }
        while (pos < pat.size() && pat[pos] != L']')
        {
            if (pat[pos] == L'\\')
            {
                ++pos;
                if (pos >= pat.size())
                {
                    return {};
                }
                const wchar_t esc = pat[pos++];
                if (esc == L'p' || esc == L'P' || esc == L'N' || esc == L'c')
                {
                    return {};
                }
            }
            else if (pat[pos] == L'[')
            {
                if (pos + 1 < pat.size() && pat[pos + 1] == L':')
                {
                    pos += 2;
                    while (pos + 1 < pat.size() && !(pat[pos] == L':' && pat[pos + 1] == L']'))
                    {
                        ++pos;
                    }
                    if (pos + 1 >= pat.size())
                    {
                        return {};
                    }
                    pos += 2;
                }
                else if (pos + 1 < pat.size() && (pat[pos + 1] == L'.' || pat[pos + 1] == L'='))
                {
                    return {};
                }
                else
                {
                    ++pos;
                }
            }
            else
            {
                ++pos;
            }
        }
        if (pos >= pat.size() || pat[pos] != L']')
        {
            return {};
        }
        ++pos;
        return 2;
    }

    std::optional<size_t> ParseEscape()
    {
        ++pos; // consume '\'
        if (pos >= pat.size())
        {
            return {};
        }
        const wchar_t esc = pat[pos++];
        if (esc == L'b' || esc == L'B')
        {
            return 0;
        }
        if (esc == L'd' || esc == L'D' || esc == L'w' || esc == L'W' || esc == L's' || esc == L'S' || esc == L'h' ||
            esc == L'H' || esc == L'v' || esc == L'V')
        {
            return 2;
        }
        if (esc == L'n' || esc == L'r' || esc == L't' || esc == L'f' || esc == L'a' || esc == L'e')
        {
            return 1;
        }
        if (esc == L'x')
        {
            if (pos < pat.size() && pat[pos] == L'{')
            {
                ++pos;
                size_t digits = 0;
                while (pos < pat.size() && IsHex(pat[pos]))
                {
                    ++pos;
                    ++digits;
                }
                if (!digits || digits > 6 || pos >= pat.size() || pat[pos] != L'}')
                {
                    return {};
                }
                ++pos;
                return 2;
            }
            if (pos + 2 > pat.size() || !IsHex(pat[pos]) || !IsHex(pat[pos + 1]))
            {
                return {};
            }
            pos += 2;
            return 1;
        }
        if (esc == L'u')
        {
            if (pos + 4 > pat.size())
            {
                return {};
            }
            for (size_t i = 0; i < 4; ++i)
            {
                if (!IsHex(pat[pos + i]))
                {
                    return {};
                }
            }
            pos += 4;
            return 1;
        }
        if (esc == L'0')
        {
            if (pos < pat.size() && IsDigit(pat[pos]))
            {
                return {};
            }
            return 1;
        }
        if ((esc >= L'1' && esc <= L'9') || iswalpha(esc))
        {
            return {};
        }
        return 1;
    }

    std::optional<size_t> ParseAtom()
    {
        if (pos >= pat.size())
        {
            return {};
        }
        const wchar_t c = pat[pos];
        if (c == L'^' || c == L'$')
        {
            ++pos;
            return 0;
        }
        if (c == L'.')
        {
            ++pos;
            return 2;
        }
        if (c == L'(')
        {
            ++pos;
            if (pos < pat.size() && pat[pos] == L'?')
            {
                if (pos + 1 >= pat.size() || pat[pos + 1] != L':')
                {
                    return {};
                }
                pos += 2;
            }
            auto inner = ParseAlternation();
            if (!inner || pos >= pat.size() || pat[pos] != L')')
            {
                return {};
            }
            ++pos;
            return inner;
        }
        if (c == L'[')
        {
            return ParseCharClass();
        }
        if (c == L'\\')
        {
            return ParseEscape();
        }
        if (c == L'*' || c == L'+' || c == L'?' || c == L'{' || c == L'}' || c == L']')
        {
            return {};
        }
        ++pos;
        if (IsHighSurrogate(c))
        {
            if (pos < pat.size() && IsLowSurrogate(pat[pos]))
            {
                ++pos;
                return 2;
            }
            return {};
        }
        if (IsLowSurrogate(c))
        {
            return {};
        }
        return 1;
    }

    std::optional<size_t> ParseConcat()
    {
        size_t total = 0;
        while (pos < pat.size() && pat[pos] != L'|' && pat[pos] != L')')
        {
            auto atom = ParseAtom();
            if (!atom)
            {
                return {};
            }
            size_t len = *atom;
            if (pos < pat.size())
            {
                const wchar_t q = pat[pos];
                if (q == L'*' || q == L'+')
                {
                    return {};
                }
                if (q == L'?')
                {
                    ++pos;
                    if (pos < pat.size() && pat[pos] == L'?')
                    {
                        ++pos;
                    }
                    if (pos < pat.size() && (pat[pos] == L'*' || pat[pos] == L'+'))
                    {
                        return {};
                    }
                }
                else if (q == L'{')
                {
                    ++pos;
                    auto minRep = ParseNumber();
                    if (!minRep || pos >= pat.size())
                    {
                        return {};
                    }
                    size_t maxRep = *minRep;
                    if (pat[pos] == L',')
                    {
                        ++pos;
                        if (pos >= pat.size() || pat[pos] == L'}')
                        {
                            return {};
                        }
                        auto parsedMax = ParseNumber();
                        if (!parsedMax || *parsedMax < *minRep || pos >= pat.size() || pat[pos] != L'}')
                        {
                            return {};
                        }
                        maxRep = *parsedMax;
                    }
                    else if (pat[pos] != L'}')
                    {
                        return {};
                    }
                    ++pos;
                    if (pos < pat.size() && pat[pos] == L'?')
                    {
                        ++pos;
                    }
                    if (pos < pat.size() && (pat[pos] == L'*' || pat[pos] == L'+'))
                    {
                        return {};
                    }
                    if (len > MaxStreamRegexUnits || maxRep > MaxStreamRegexRepeat ||
                        len * maxRep > MaxStreamRegexUnits)
                    {
                        return {};
                    }
                    len *= maxRep;
                }
            }
            if (len > MaxStreamRegexUnits - total)
            {
                return {};
            }
            total += len;
        }
        return total;
    }

    std::optional<size_t> ParseAlternation()
    {
        auto branch = ParseConcat();
        if (!branch)
        {
            return {};
        }
        size_t maxLen = *branch;
        while (pos < pat.size() && pat[pos] == L'|')
        {
            ++pos;
            auto next = ParseConcat();
            if (!next)
            {
                return {};
            }
            maxLen = (std::max)(maxLen, *next);
        }
        return maxLen;
    }

  public:
    explicit RegexBoundAnalyzer(std::wstring_view pattern) : pat(pattern)
    {
    }
    std::optional<size_t> Analyze()
    {
        if (pat.empty())
        {
            return {};
        }
        auto result = ParseAlternation();
        if (!result || pos != pat.size() || *result > MaxStreamRegexUnits)
        {
            return {};
        }
        return result;
    }
};

std::optional<size_t> AnalyzeStreamableRegex(const large::SearchOptions& options)
{
    if (!options.regex || options.pattern.empty())
    {
        return {};
    }
    return RegexBoundAnalyzer(options.pattern).Analyze();
}

class StreamMatcher
{
    enum class Mode
    {
        ExactBytes,
        CaseInsensitiveLiteral,
        BoundedRegex
    };
    Mode mode = Mode::ExactBytes;
    large::SearchOptions options;
    std::string needle, asciiNeedle, foldedBuf, buffer;
    std::wstring wideNeedle, wideBuf;
    std::vector<uint32_t> wideOffsets;
    boost::wregex expression;
    size_t maxMatchUnits = 0;
    bool isAsciiPattern = false;
    const std::atomic<bool>& cancel;
    large::Position base = 0, line = 0, lineStart = 0;
    size_t searchStartByte = 0, locateCursor = 0;
    bool cr = false, prevTailWord = false, finished = false;

    void CheckCancel() const
    {
        if (cancel.load(std::memory_order_relaxed))
        {
            throw std::runtime_error("Search cancelled.");
        }
    }

    void AdvanceLineTo(size_t limit, bool eof)
    {
        while (locateCursor < limit)
        {
            const char c = buffer[locateCursor];
            if (cr && c != '\n')
            {
                ++line;
                lineStart = base + (locateCursor - searchStartByte);
            }
            if (c == '\n')
            {
                ++line;
                lineStart = base + (locateCursor - searchStartByte) + 1;
            }
            cr = (c == '\r');
            ++locateCursor;
            if (!cr)
            {
                const auto next =
                    std::string_view(buffer).substr(locateCursor, limit - locateCursor).find_first_of("\r\n");
                locateCursor += (next == std::string_view::npos) ? (limit - locateCursor) : next;
            }
        }
        if (cr && ((limit < buffer.size() && buffer[limit] != '\n') || (eof && limit == buffer.size())))
        {
            ++line;
            lineStart = base + (limit - searchStartByte);
            cr = false;
        }
    }

    void ConsumeLiteral(size_t consumed, std::string_view completeView)
    {
        if (consumed == 0)
        {
            return;
        }
        if (options.wholeWord || options.wordStart)
        {
            prevTailWord = IsWordUtf8Before(completeView, consumed, prevTailWord);
        }
        AdvanceLineTo(consumed, false);
        buffer.erase(0, consumed);
        base += consumed;
        locateCursor = 0;
    }

    void ProcessExactBytes(bool eof)
    {
        const size_t completeEnd = eof ? buffer.size() : CompleteUtf8End(buffer);
        const std::string_view view(buffer.data(), completeEnd);
        size_t safe = 0;
        if (eof)
        {
            safe = completeEnd;
        }
        else if (options.wholeWord)
        {
            safe = completeEnd > needle.size() ? completeEnd - needle.size() : 0;
        }
        else
        {
            safe = completeEnd >= needle.size() ? completeEnd - needle.size() + 1 : 0;
        }
        size_t searched = 0;
        for (;;)
        {
            const auto found = view.find(needle, searched);
            if (found == std::string_view::npos || found >= safe)
            {
                break;
            }
            if ((hits->Count() & 4095) == 0)
            {
                CheckCancel();
            }
            const size_t finish = found + needle.size();
            const bool prevWord =
                (!options.wholeWord && !options.wordStart) ? false : IsWordUtf8Before(view, found, prevTailWord);
            bool nextWord = false;
            if (options.wholeWord && finish < view.size())
            {
                size_t dummy = 0;
                nextWord = IsWordUtf8At(view, finish, dummy);
            }
            const bool boundaryOk =
                ((!options.wholeWord && !options.wordStart) || !prevWord) && (!options.wholeWord || !nextWord);
            if (boundaryOk)
            {
                AdvanceLineTo(found, eof);
                large::SearchHit hit{base + found, base + finish, {}};
                hit.line = line;
                hit.lineStart = lineStart;
                hits->Append(hit);
                searched = finish;
            }
            else
            {
                searched = found + 1;
            }
        }
        if (eof)
        {
            AdvanceLineTo(completeEnd, true);
            buffer.clear();
            base += completeEnd;
            locateCursor = 0;
            return;
        }
        const size_t consumed = AlignUtf8BoundaryBack(view, (std::max)(safe, searched));
        ConsumeLiteral(consumed, view);
    }

    void ProcessCaseInsensitiveLiteral(bool eof)
    {
        const size_t completeEnd = eof ? buffer.size() : CompleteUtf8End(buffer);
        const std::string_view view(buffer.data(), completeEnd);
        if (view.empty())
        {
            return;
        }
        const bool asciiChunk = isAsciiPattern && simd::IsAscii(view);
        if (asciiChunk)
        {
            FoldAsciiInto(view, foldedBuf);
            size_t safe = 0;
            if (eof)
            {
                safe = completeEnd;
            }
            else if (options.wholeWord)
            {
                safe = completeEnd > asciiNeedle.size() ? completeEnd - asciiNeedle.size() : 0;
            }
            else
            {
                safe = completeEnd >= asciiNeedle.size() ? completeEnd - asciiNeedle.size() + 1 : 0;
            }
            size_t searched = 0;
            const std::string_view foldedView(foldedBuf);
            for (;;)
            {
                const auto found = foldedView.find(asciiNeedle, searched);
                if (found == std::string_view::npos || found >= safe)
                {
                    break;
                }
                if ((hits->Count() & 4095) == 0)
                {
                    CheckCancel();
                }
                const size_t finish = found + asciiNeedle.size();
                const bool prevWord =
                    found > 0 ? simd::IsAsciiWordChar(static_cast<unsigned char>(view[found - 1])) : prevTailWord;
                const bool nextWord =
                    finish < view.size() && simd::IsAsciiWordChar(static_cast<unsigned char>(view[finish]));
                const bool boundaryOk =
                    ((!options.wholeWord && !options.wordStart) || !prevWord) && (!options.wholeWord || !nextWord);
                if (boundaryOk)
                {
                    AdvanceLineTo(found, eof);
                    large::SearchHit hit{base + found, base + finish, {}};
                    hit.line = line;
                    hit.lineStart = lineStart;
                    hits->Append(hit);
                    searched = finish;
                }
                else
                {
                    searched = found + 1;
                }
            }
            if (eof)
            {
                AdvanceLineTo(completeEnd, true);
                buffer.clear();
                base += completeEnd;
                locateCursor = 0;
                return;
            }
            const size_t consumed = (std::max)(safe, searched);
            ConsumeLiteral(consumed, view);
            return;
        }

        bool isAscii = false;
        Utf8ToWide(view, wideBuf, isAscii);
        const size_t reserveUnits = (wideNeedle.empty() ? 0 : wideNeedle.size() - 1) + (options.wholeWord ? 1 : 0);
        size_t safeWide = 0;
        if (eof)
        {
            safeWide = wideBuf.size();
        }
        else if (wideBuf.size() > reserveUnits)
        {
            safeWide = wideBuf.size() - reserveUnits;
            if (safeWide > 0 && IsLowSurrogate(wideBuf[safeWide]))
            {
                --safeWide;
            }
        }
        bool offsetsBuilt = false;
        size_t wideFirst = 0;
        while (wideFirst < safeWide)
        {
            const int found = FindStringOrdinal(FIND_FROMSTART, wideBuf.data() + wideFirst,
                                                static_cast<int>(wideBuf.size() - wideFirst), wideNeedle.data(),
                                                static_cast<int>(wideNeedle.size()), TRUE);
            if (found < 0)
            {
                break;
            }
            const size_t at = wideFirst + static_cast<size_t>(found);
            if (at >= safeWide)
            {
                break;
            }
            if ((hits->Count() & 4095) == 0)
            {
                CheckCancel();
            }
            const size_t last = at + wideNeedle.size();
            if (!isAscii && !offsetsBuilt)
            {
                BuildWideOffsets(view, wideBuf, wideOffsets);
                offsetsBuilt = true;
            }
            const size_t startByte = isAscii ? at : wideOffsets[at];
            const size_t endByte = isAscii ? last : wideOffsets[last];
            const bool prevWord = at > 0 ? simd::IsWordCodeUnit(wideBuf[WidePrevChar(wideBuf, at)]) : prevTailWord;
            const bool nextWord = last < wideBuf.size() && simd::IsWordCodeUnit(wideBuf[last]);
            const bool boundaryOk =
                ((!options.wholeWord && !options.wordStart) || !prevWord) && (!options.wholeWord || !nextWord);
            if (boundaryOk)
            {
                AdvanceLineTo(startByte, eof);
                large::SearchHit hit{base + startByte, base + endByte, {}};
                hit.line = line;
                hit.lineStart = lineStart;
                hits->Append(hit);
                wideFirst = last;
            }
            else
            {
                wideFirst = at + 1;
                if (wideFirst < wideBuf.size() && IsLowSurrogate(wideBuf[wideFirst]))
                {
                    ++wideFirst;
                }
            }
        }
        if (eof)
        {
            AdvanceLineTo(completeEnd, true);
            buffer.clear();
            base += completeEnd;
            locateCursor = 0;
            return;
        }
        const size_t nextWide = (std::max)(safeWide, wideFirst);
        const size_t consumed = offsetsBuilt ? wideOffsets[nextWide] : ByteOffsetForWideCount(view, nextWide, isAscii);
        ConsumeLiteral(consumed, view);
    }

    void ProcessBoundedRegex(bool eof)
    {
        const size_t completeEnd = eof ? buffer.size() : CompleteUtf8End(buffer);
        const std::string_view view(buffer.data(), completeEnd);
        if (view.empty() && !eof)
        {
            return;
        }
        bool isAscii = false;
        Utf8ToWide(view, wideBuf, isAscii);
        size_t wideSearchStart = 0;
        if (searchStartByte > 0)
        {
            wideSearchStart =
                (static_cast<unsigned char>(buffer[0]) >= 0xF0 && wideBuf.size() >= 2 && IsHighSurrogate(wideBuf[0]))
                    ? 2
                    : 1;
        }
        size_t matchLimit = wideBuf.size();
        size_t safeWide = wideBuf.size();
        if (!eof)
        {
            if (wideBuf.size() <= maxMatchUnits + 4)
            {
                return;
            }
            matchLimit = wideBuf.size() - 2;
            if (matchLimit > 0 && IsLowSurrogate(wideBuf[matchLimit]))
            {
                --matchLimit;
            }
            if (matchLimit > 0 && wideBuf[matchLimit] == L'\n' && wideBuf[matchLimit - 1] == L'\r')
            {
                --matchLimit;
            }
            if (matchLimit <= maxMatchUnits + 1)
            {
                return;
            }
            safeWide = matchLimit - maxMatchUnits - 1;
            if (safeWide > 0 && IsLowSurrogate(wideBuf[safeWide]))
            {
                --safeWide;
            }
            if (safeWide > 0 && wideBuf[safeWide] == L'\n' && wideBuf[safeWide - 1] == L'\r')
            {
                --safeWide;
            }
            if (safeWide <= wideSearchStart)
            {
                return;
            }
        }

        bool offsetsBuilt = false;
        auto byteAtWide = [&](size_t w) -> size_t
        {
            if (isAscii)
            {
                return w;
            }
            if (!offsetsBuilt)
            {
                BuildWideOffsets(view, wideBuf, wideOffsets);
                offsetsBuilt = true;
            }
            return wideOffsets[w];
        };

        size_t current = wideSearchStart;
        while (eof ? (current <= safeWide) : (current < safeWide))
        {
            if (current > 0 && current < matchLimit && wideBuf[current] == L'\n' && wideBuf[current - 1] == L'\r')
            {
                ++current;
                if (eof ? (current > safeWide) : (current >= safeWide))
                {
                    break;
                }
            }
            if ((hits->Count() & 1023) == 0)
            {
                CheckCancel();
            }
            auto flags = boost::regex_constants::match_default;
            if (!options.dotAll)
            {
                flags |= boost::regex_constants::match_not_dot_newline;
            }
            if (current > 0)
            {
                flags |= boost::regex_constants::match_prev_avail | boost::regex_constants::match_not_bob;
            }
            if (!eof)
            {
                flags |= boost::regex_constants::match_not_eob;
                const wchar_t c = wideBuf[matchLimit];
                if (c != L'\n' && c != L'\r')
                {
                    flags |= boost::regex_constants::match_not_eol;
                }
            }
            boost::match_results<std::wstring::const_iterator> match;
            bool found = false;
            try
            {
                found = boost::regex_search(wideBuf.cbegin() + static_cast<std::ptrdiff_t>(current),
                                            wideBuf.cbegin() + static_cast<std::ptrdiff_t>(matchLimit), match,
                                            expression, flags, wideBuf.cbegin());
            }
            catch (const boost::regex_error& error)
            {
                throw std::runtime_error(std::string("Regular expression failed: ") + error.what());
            }
            if (!found)
            {
                break;
            }
            const size_t rawStartWide = static_cast<size_t>(match[0].first - wideBuf.cbegin());
            const size_t rawEndWide = static_cast<size_t>(match[0].second - wideBuf.cbegin());
            const size_t hitStartWide =
                (rawStartWide > 0 && rawStartWide < wideBuf.size() && IsLowSurrogate(wideBuf[rawStartWide]) &&
                 IsHighSurrogate(wideBuf[rawStartWide - 1]))
                    ? rawStartWide - 1
                    : rawStartWide;
            const size_t hitEndWide = (rawEndWide > 0 && rawEndWide < wideBuf.size() &&
                                       IsLowSurrogate(wideBuf[rawEndWide]) && IsHighSurrogate(wideBuf[rawEndWide - 1]))
                                          ? rawEndWide + 1
                                          : rawEndWide;
            if (eof ? (hitStartWide > safeWide) : (hitStartWide >= safeWide))
            {
                break;
            }

            const bool prevWord =
                hitStartWide > 0 && simd::IsWordCodeUnit(wideBuf[WidePrevChar(wideBuf, hitStartWide)]);
            const bool nextWord = hitEndWide < wideBuf.size() && simd::IsWordCodeUnit(wideBuf[hitEndWide]);
            const bool boundaryOk =
                ((!options.wholeWord && !options.wordStart) || !prevWord) && (!options.wholeWord || !nextWord);
            if (boundaryOk)
            {
                const size_t startByte = byteAtWide(hitStartWide);
                const size_t endByte = byteAtWide(hitEndWide);
                AdvanceLineTo(startByte, eof);
                large::SearchHit hit{base + (startByte - searchStartByte), base + (endByte - searchStartByte), {}};
                hit.line = line;
                hit.lineStart = lineStart;
                hits->Append(hit);
                if (startByte == endByte)
                {
                    if (eof && hitEndWide == wideBuf.size())
                    {
                        break;
                    }
                    current = WideAdvanceChar(wideBuf, hitEndWide);
                }
                else
                {
                    current = hitEndWide;
                }
            }
            else
            {
                if (hitStartWide >= matchLimit)
                {
                    break;
                }
                current = WideAdvanceChar(wideBuf, hitStartWide);
            }
        }

        if (eof)
        {
            AdvanceLineTo(completeEnd, true);
            buffer.clear();
            base += completeEnd - searchStartByte;
            searchStartByte = 0;
            locateCursor = 0;
            return;
        }

        size_t nextWide = (std::max)(safeWide, current);
        if (nextWide > 0 && nextWide < wideBuf.size() && wideBuf[nextWide] == L'\n' && wideBuf[nextWide - 1] == L'\r')
        {
            ++nextWide;
        }
        if (nextWide < wideBuf.size() && IsLowSurrogate(wideBuf[nextWide]))
        {
            --nextWide;
        }
        const size_t consumedByte =
            offsetsBuilt ? wideOffsets[nextWide] : ByteOffsetForWideCount(view, nextWide, isAscii);
        if (consumedByte <= searchStartByte)
        {
            return;
        }
        AdvanceLineTo(consumedByte, false);
        size_t keepFrom = consumedByte - 1;
        for (int i = 0; i < 3 && keepFrom > 0 && (static_cast<unsigned char>(buffer[keepFrom]) & 0xC0) == 0x80; ++i)
        {
            --keepFrom;
        }
        base += consumedByte - searchStartByte;
        buffer.erase(0, keepFrom);
        searchStartByte = consumedByte - keepFrom;
        locateCursor = searchStartByte;
    }

    void Process(bool eof)
    {
        switch (mode)
        {
        case Mode::ExactBytes:
            ProcessExactBytes(eof);
            break;
        case Mode::CaseInsensitiveLiteral:
            ProcessCaseInsensitiveLiteral(eof);
            break;
        case Mode::BoundedRegex:
            ProcessBoundedRegex(eof);
            break;
        }
    }

  public:
    std::shared_ptr<large::HitArchive> hits = std::make_shared<large::HitArchive>();

    static bool Supports(const large::SearchOptions& opts)
    {
        if (opts.pattern.empty())
        {
            return false;
        }
        if (!opts.regex)
        {
            return true;
        }
        return AnalyzeStreamableRegex(opts).has_value();
    }

    StreamMatcher(large::SearchOptions searchOptions, const std::atomic<bool>& stop)
        : options(std::move(searchOptions)), cancel(stop)
    {
        if (options.regex)
        {
            mode = Mode::BoundedRegex;
            const auto analyzed = AnalyzeStreamableRegex(options);
            if (!analyzed)
            {
                throw std::logic_error("Unsupported streaming regular expression.");
            }
            maxMatchUnits = *analyzed;
            boost::wregex::flag_type flags = boost::wregex::ECMAScript;
            if (!options.matchCase)
            {
                flags |= boost::wregex::icase;
            }
            expression.assign(options.pattern, flags);
        }
        else if (options.matchCase)
        {
            mode = Mode::ExactBytes;
            needle = ToUtf8(options.pattern);
        }
        else
        {
            mode = Mode::CaseInsensitiveLiteral;
            wideNeedle = options.pattern;
            isAsciiPattern = std::all_of(options.pattern.begin(), options.pattern.end(),
                                         [](wchar_t c)
                                         {
                                             return c < 128;
                                         });
            if (isAsciiPattern)
            {
                asciiNeedle = ToUtf8(options.pattern);
                for (char& c : asciiNeedle)
                {
                    if (c >= 'A' && c <= 'Z')
                    {
                        c += 'a' - 'A';
                    }
                }
            }
        }
    }

    void Reset()
    {
        hits = std::make_shared<large::HitArchive>();
        buffer.clear();
        base = 0;
        line = 0;
        lineStart = 0;
        searchStartByte = 0;
        locateCursor = 0;
        cr = false;
        prevTailWord = false;
        finished = false;
    }

    void Feed(std::string_view chunk)
    {
        CheckCancel();
        while (!chunk.empty())
        {
            const size_t take = (std::min)(chunk.size(), StreamSliceBytes);
            buffer.append(chunk.substr(0, take));
            chunk.remove_prefix(take);
            Process(false);
        }
    }

    void Finish()
    {
        if (finished)
        {
            return;
        }
        CheckCancel();
        finished = true;
        Process(true);
    }
};

class LiteralStream
{
    StreamMatcher matcher;

  public:
    std::shared_ptr<large::HitArchive>& hits = matcher.hits;
    LiteralStream(const std::string& pattern, const std::atomic<bool>& stop)
        : matcher(large::SearchOptions{FromUtf8(pattern), false, true, false, false, false}, stop)
    {
    }
    void Feed(std::string_view chunk)
    {
        matcher.Feed(chunk);
    }
    void Finish()
    {
        matcher.Finish();
    }
};

bool VerifyPathVersion(const std::filesystem::path& path, const MappedFile::FileInfo& expected)
{
    HANDLE handle =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return false;
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool hasInfo = GetFileInformationByHandle(handle, &info) != FALSE;
    FILE_ID_INFO id{};
    const bool hasId = GetFileInformationByHandleEx(handle, FileIdInfo, &id, sizeof(id)) != FALSE;
    CloseHandle(handle);
    if (!hasInfo || (info.dwFileAttributes &
                     (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0)
    {
        return false;
    }
    const auto size = (static_cast<unsigned long long>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    const auto write = (static_cast<unsigned long long>(info.ftLastWriteTime.dwHighDateTime) << 32) |
                       info.ftLastWriteTime.dwLowDateTime;
    if (size != expected.size || write != expected.writeTime)
    {
        return false;
    }
    if (expected.hasFileId)
    {
        if (!hasId)
        {
            return false;
        }
        unsigned long long high = 0, low = 0;
        std::memcpy(&low, id.FileId.Identifier, 8);
        std::memcpy(&high, id.FileId.Identifier + 8, 8);
        if (id.VolumeSerialNumber != expected.volume || low != expected.low || high != expected.high)
        {
            return false;
        }
    }
    return true;
}
class LineLocations
{
    static constexpr size_t BlockBytes = 64 * 1024;
    large::Document::ReadSession reader;
    const std::atomic<bool>& cancel;
    std::string block;
    large::Position blockStart = 0, blockEnd = 0, cursor = 0, line = 0, lineStart = 0;

  public:
    LineLocations(const large::Document::Snapshot& snapshot, const std::atomic<bool>& stop)
        : reader(snapshot), cancel(stop)
    {
    }
    void Set(large::SearchHit& hit)
    {
        while (cursor < hit.start)
        {
            if (cursor >= blockEnd)
            {
                if (cancel.load(std::memory_order_relaxed))
                {
                    throw std::runtime_error("Search cancelled.");
                }
                blockStart = cursor;
                block = reader.Read(cursor, BlockBytes + 1);
                blockEnd = cursor + (std::min)(block.size(), BlockBytes);
            }
            const auto offset = static_cast<size_t>(cursor - blockStart);
            const auto count = static_cast<size_t>((std::min)(hit.start, blockEnd) - cursor);
            const auto newline = std::string_view(block.data() + offset, count).find_first_of("\r\n");
            if (newline == std::string_view::npos)
            {
                cursor += count;
                continue;
            }
            cursor += newline;
            const auto index = offset + newline;
            const bool crlf = block[index] == '\r' && index + 1 < block.size() && block[index + 1] == '\n';
            if (crlf && cursor + 1 == hit.start)
            {
                break;
            }
            cursor += crlf ? 2 : 1;
            ++line;
            lineStart = cursor;
        }
        hit.line = line;
        hit.lineStart = lineStart;
    }
};
} // namespace
FileSearchResult SearchSnapshot(const large::Document::Snapshot& snapshot, large::SearchOptions pattern,
                                const std::atomic<bool>& cancel)
{
    FileSearchResult result;
    result.snapshot = std::make_shared<const large::Document::Snapshot>(snapshot);
    result.archive = std::make_shared<large::HitArchive>();
    pattern.workers = 1;
    large::Search matcher(snapshot, Encoding::Utf8, pattern, &cancel);
    LineLocations locations(snapshot, cancel);
    const auto size = large::Document::Size(snapshot);
    large::Position position = 0;
    while (position <= size && !cancel.load())
    {
        auto hit = matcher.Next(position, size);
        if (!hit)
        {
            break;
        }
        locations.Set(*hit);
        result.archive->Append(*hit);
        position = hit->end;
        if (hit->start == hit->end)
        {
            if (position == size)
            {
                break;
            }
            position = matcher.Advance(position);
        }
    }
    if (cancel.load())
    {
        throw std::runtime_error("Search cancelled.");
    }
    return result;
}
std::optional<FileIdentity> QueryIdentity(const std::filesystem::path& path)
{
    HANDLE file =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (file == INVALID_HANDLE_VALUE)
    {
        return {};
    }
    FILE_ID_INFO id{};
    if (GetFileInformationByHandleEx(file, FileIdInfo, &id, sizeof(id)))
    {
        FileIdentity value;
        value.volume = id.VolumeSerialNumber;
        memcpy(&value.low, id.FileId.Identifier, 8);
        memcpy(&value.high, id.FileId.Identifier + 8, 8);
        CloseHandle(file);
        return value;
    }
    CloseHandle(file);
    return {};
}
namespace
{
std::wstring IndexedPath(const std::filesystem::path& path)
{
    auto name = std::filesystem::absolute(path).lexically_normal().native();
    if (name.starts_with(L"\\\\?\\UNC\\"))
    {
        name = L"\\\\" + name.substr(8);
    }
    else if (name.starts_with(L"\\\\?\\"))
    {
        name.erase(0, 4);
    }
    return name;
}
} // namespace
OpenFileIndex::OpenFileIndex(std::vector<std::filesystem::path> open) : paths(std::move(open))
{
    for (size_t i = 0; i < paths.size(); ++i)
    {
        names[IndexedPath(paths[i])].push_back(i);
        if (auto id = QueryIdentity(paths[i]))
        {
            identities[*id].push_back(i);
        }
        else
        {
            unresolved.push_back(i);
        }
    }
}
std::optional<size_t> OpenFileIndex::Find(const std::filesystem::path& path) const
{
    if (paths.empty())
    {
        return {};
    }
    return Find(path, QueryIdentity(path));
}
std::optional<size_t> OpenFileIndex::Find(const std::filesystem::path& path,
                                          const std::optional<FileIdentity>& id) const
{
    if (paths.empty())
    {
        return {};
    }
    auto equivalent = [&](size_t index)
    {
        if (id)
        {
            if (auto other = QueryIdentity(paths[index]))
            {
                return *other == *id;
            }
        }
        std::error_code error;
        return std::filesystem::equivalent(paths[index], path, error);
    };
    if (id)
    {
        if (auto found = identities.find(*id); found != identities.end())
        {
            for (const auto index : found->second)
            {
                if (equivalent(index))
                {
                    return index;
                }
            }
        }
    }
    // Atomic saves change IDs while the same path still belongs to its live buffer.
    if (auto found = names.find(IndexedPath(path)); found != names.end())
    {
        for (const auto index : found->second)
        {
            if (equivalent(index))
            {
                return index;
            }
        }
    }
    // Retain equivalent's behavior when a provider cannot supply a stable file ID.
    for (size_t i = 0; i < (id ? unresolved.size() : paths.size()); ++i)
    {
        const auto index = id ? unresolved[i] : i;
        std::error_code error;
        if (std::filesystem::equivalent(paths[index], path, error))
        {
            return index;
        }
    }
    return {};
}
struct SearchWalker::Directory
{
    std::filesystem::path path;
    HANDLE find = INVALID_HANDLE_VALUE;
    WIN32_FIND_DATAW data{};
    bool first = true;
    DWORD error = ERROR_SUCCESS;
    explicit Directory(std::filesystem::path value) : path(std::move(value))
    {
        const auto query = path / L"*";
        find = FindFirstFileExW(query.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr,
                                FIND_FIRST_EX_LARGE_FETCH);
        if (find == INVALID_HANDLE_VALUE)
        {
            error = GetLastError();
        }
        if (find == INVALID_HANDLE_VALUE && (error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_SUPPORTED))
        {
            find = FindFirstFileExW(query.c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
            error = find == INVALID_HANDLE_VALUE ? GetLastError() : ERROR_SUCCESS;
        }
    }
    ~Directory()
    {
        if (find != INVALID_HANDLE_VALUE)
        {
            FindClose(find);
        }
    }
};
SearchWalker::SearchWalker(DirectorySearchOptions value) : options(std::move(value))
{
    if (options.filter.empty())
    {
        options.filter = L"*.*";
    }
    std::replace(options.filter.begin(), options.filter.end(), L' ', L';');
}
SearchWalker::~SearchWalker() = default;
std::optional<std::filesystem::path> SearchWalker::Next(const std::atomic<bool>& cancel, size_t& errors)
{
    return NextImpl(cancel, errors, nullptr);
}
std::optional<std::filesystem::path> SearchWalker::Next(const std::atomic<bool>& cancel, size_t& errors,
                                                        unsigned long long& sizeHint)
{
    return NextImpl(cancel, errors, &sizeHint);
}
std::optional<std::filesystem::path> SearchWalker::NextImpl(const std::atomic<bool>& cancel, size_t& errors,
                                                            unsigned long long* sizeHint)
{
    auto push = [&](const std::filesystem::path& path)
    {
        auto directory = std::make_unique<Directory>(path);
        if (directory->find == INVALID_HANDLE_VALUE)
        {
            if (directory->error != ERROR_FILE_NOT_FOUND)
            {
                ++errors;
            }
        }
        else
        {
            stack.push_back(std::move(directory));
        }
    };
    if (!started)
    {
        started = true;
        push(options.root);
    }
    while (!stack.empty() && !cancel.load(std::memory_order_relaxed))
    {
        auto& directory = *stack.back();
        if (!directory.first && !FindNextFileW(directory.find, &directory.data))
        {
            if (GetLastError() != ERROR_NO_MORE_FILES)
            {
                ++errors;
            }
            stack.pop_back();
            continue;
        }
        directory.first = false;
        const auto& data = directory.data;
        if (wcscmp(data.cFileName, L".") == 0 || wcscmp(data.cFileName, L"..") == 0)
        {
            continue;
        }
        if (!options.hidden && (data.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN))
        {
            continue;
        }
        if (data.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE))
        {
            continue;
        }
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
        {
            if (options.recursive)
            {
                push(directory.path / data.cFileName);
            }
            continue;
        }
        if (PathMatchSpecW(data.cFileName, options.filter.c_str()))
        {
            if (sizeHint)
            {
                *sizeHint = (static_cast<unsigned long long>(data.nFileSizeHigh) << 32) | data.nFileSizeLow;
            }
            return directory.path / data.cFileName;
        }
    }
    return {};
}
struct FileSearch::State
{
    struct QueuedResult
    {
        FileSearchResult result;
        size_t bytes = 0;
    };
    std::shared_ptr<work::SearchPermit> permit;
    SearchWalker walker;
    large::SearchOptions pattern;
    std::vector<std::filesystem::path> openPaths;
    std::unique_ptr<OpenFileIndex> openFiles;
    std::once_flag openIndexOnce;
    std::function<void()> onNotify;
    size_t maxQueuedResults = 64;
    size_t maxQueuedBytes = 16 * 1024 * 1024;
    std::atomic<bool> cancel{false};
    std::atomic<size_t> errors{0};
    std::mutex walkMutex, resultMutex;
    std::condition_variable space;
    std::deque<QueuedResult> results;
    size_t queuedBytes = 0;
    std::vector<work::SearchTask<void>> tasks;
    unsigned workers;
    size_t launchedWorkers = 0;
    size_t finishedWorkers = 0;
    bool started = false;
    bool launching = false;
    State(const DirectorySearchOptions& options, large::SearchOptions search,
          std::vector<std::filesystem::path> openDocuments, std::function<void()> notifyCallback)
        : walker(options), pattern(std::move(search)), openPaths(std::move(openDocuments)),
          onNotify(std::move(notifyCallback)),
          maxQueuedResults(options.maxQueuedResults ? options.maxQueuedResults : 64),
          maxQueuedBytes(options.maxQueuedBytes ? options.maxQueuedBytes : 16 * 1024 * 1024),
          workers((std::min)(8u, options.workers ? options.workers : work::Concurrency()))
    {
        pattern.workers = 1;
        large::Search validate({}, Encoding::Utf8, pattern);
    }
    void Run();
    void Publish(FileSearchResult result, size_t itemBytes);
    void Notify()
    {
        if (onNotify)
        {
            onNotify();
        }
    }
    void OnWorkerDone()
    {
        bool notify = false;
        {
            std::lock_guard guard(resultMutex);
            ++finishedWorkers;
            notify = !launching && finishedWorkers == launchedWorkers;
        }
        if (notify)
        {
            Notify();
        }
    }
    void Cancel()
    {
        {
            std::lock_guard guard(resultMutex);
            cancel.store(true);
        }
        space.notify_all();
    }
};
FileSearch::FileSearch(const DirectorySearchOptions& options, large::SearchOptions search,
                       std::vector<std::filesystem::path> openDocuments, std::function<void()> onNotify)
    : state(std::make_shared<State>(options, std::move(search), std::move(openDocuments), std::move(onNotify)))
{
    Start();
}
void FileSearch::Start()
{
    if (state->started || state->cancel.load())
    {
        return;
    }
    state->permit = work::TrySearchPermit();
    if (!state->permit)
    {
        return;
    }
    {
        std::lock_guard guard(state->resultMutex);
        state->started = true;
        state->launching = true;
        state->launchedWorkers = 0;
        state->finishedWorkers = 0;
    }
    bool notifyOnFinish = false;
    try
    {
        state->tasks.reserve(state->workers);
        for (unsigned i = 0; i < state->workers; ++i)
        {
            {
                std::lock_guard guard(state->resultMutex);
                if (state->cancel.load())
                {
                    break;
                }
                ++state->launchedWorkers;
            }
            state->tasks.emplace_back(state->permit,
                                      [state = state](const auto&)
                                      {
                                          state->Run();
                                      },
                                      [state = state]
                                      {
                                          state->Cancel();
                                      },
                                      [state = state]
                                      {
                                          state->OnWorkerDone();
                                      });
            if (!state->tasks.back().Valid())
            {
                state->tasks.pop_back();
                {
                    std::lock_guard guard(state->resultMutex);
                    --state->launchedWorkers;
                }
                state->Cancel();
                break;
            }
        }
        {
            std::lock_guard guard(state->resultMutex);
            state->launching = false;
            notifyOnFinish = state->finishedWorkers == state->launchedWorkers || state->cancel.load();
        }
    }
    catch (...)
    {
        {
            std::lock_guard guard(state->resultMutex);
            state->launching = false;
        }
        Stop();
        throw;
    }
    if (notifyOnFinish)
    {
        state->Notify();
    }
}
FileSearch::~FileSearch()
{
    Stop();
    if (state->started)
    {
        work::RetireOwner(std::move(state));
    }
}
void FileSearch::Stop()
{
    state->Cancel();
    for (auto& task : state->tasks)
    {
        task.Reset();
    }
    state->tasks.clear();
}
size_t FileSearch::Errors() const
{
    return state->errors.load();
}
std::shared_ptr<work::SearchPermit> FileSearch::WorkerPermit() const
{
    return state->permit;
}
void FileSearch::State::Publish(FileSearchResult result, size_t itemBytes)
{
    {
        std::unique_lock lock(resultMutex);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        const auto waitStarted = std::chrono::steady_clock::now();
#endif
        space.wait(lock,
                   [&]
                   {
                       return cancel.load(std::memory_order_acquire) || results.empty() ||
                              (results.size() < maxQueuedResults && queuedBytes + itemBytes <= maxQueuedBytes);
                   });
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        files::testing::queueWaitNs.fetch_add(
            static_cast<unsigned long long>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - waitStarted)
                    .count()),
            std::memory_order_relaxed);
        files::testing::publishCalls.fetch_add(1, std::memory_order_relaxed);
#endif
        if (cancel.load(std::memory_order_acquire))
        {
            return;
        }
        results.push_back({std::move(result), itemBytes});
        queuedBytes += itemBytes;
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
        files::testing::peakQueueBytes.store((std::max)(files::testing::peakQueueBytes.load(), queuedBytes));
        files::testing::peakQueueCount.store((std::max)(files::testing::peakQueueCount.load(), results.size()));
#endif
    }
    Notify();
}
bool FileSearch::Poll(FileSearchResult& result)
{
    Start();
    std::lock_guard lock(state->resultMutex);
    if (state->results.empty())
    {
        return false;
    }
    auto entry = std::move(state->results.front());
    state->results.pop_front();
    state->queuedBytes -= entry.bytes;
    result = std::move(entry.result);
    state->space.notify_all();
    return true;
}
bool FileSearch::HasQueuedResults() const
{
    std::lock_guard lock(state->resultMutex);
    return !state->results.empty();
}
size_t FileSearch::QueuedCount() const
{
    std::lock_guard lock(state->resultMutex);
    return state->results.size();
}
size_t FileSearch::QueuedBytes() const
{
    std::lock_guard lock(state->resultMutex);
    return state->queuedBytes;
}
bool FileSearch::Done()
{
    Start();
    std::lock_guard lock(state->resultMutex);
    return state->results.empty() && (state->cancel.load() || (state->started && !state->launching &&
                                                               state->finishedWorkers == state->launchedWorkers));
}
void FileSearch::State::Run()
{
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
    const auto workerStarted = std::chrono::steady_clock::now();
    const auto active = ++files::testing::activeWorkers;
    auto peak = files::testing::peakWorkers.load();
    while (peak < active && !files::testing::peakWorkers.compare_exchange_weak(peak, active))
    {
    }
    struct WorkerMetrics
    {
        std::chrono::steady_clock::time_point start;
        ~WorkerMetrics()
        {
            files::testing::workerNs.fetch_add(static_cast<unsigned long long>(
                std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - start)
                    .count()));
            const auto endNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
                                   std::chrono::steady_clock::now().time_since_epoch())
                                   .count();
            auto previous = files::testing::lastWorkerEndNs.load();
            while (previous < endNs && !files::testing::lastWorkerEndNs.compare_exchange_weak(previous, endNs))
            {
            }
            --files::testing::activeWorkers;
        }
    } workerMetrics{workerStarted};
#endif
    try
    {
        std::call_once(openIndexOnce,
                       [&]
                       {
                           openFiles = std::make_unique<OpenFileIndex>(openPaths);
                       });
        large::Search matcher({}, Encoding::Utf8, pattern, &cancel);
        const bool useStream =
#ifdef MULTIPAD4_FILE_STREAM_BASELINE
#include "../tests/hooks/FileSearch.cpp.02.inc"
#endif
            StreamMatcher::Supports(pattern);
        std::unique_ptr<StreamMatcher> stream;
        if (useStream)
        {
            stream = std::make_unique<StreamMatcher>(pattern, cancel);
        }
        while (!cancel.load())
        {
            std::optional<std::filesystem::path> path;
            unsigned long long sizeHint = 0;
            size_t walkErrors = 0;
            {
                std::lock_guard lock(walkMutex);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                const auto enumerateStart = std::chrono::steady_clock::now();
#endif
                path = walker.Next(cancel, walkErrors, sizeHint);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                files::testing::enumerateNs.fetch_add(
                    static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                        std::chrono::steady_clock::now() - enumerateStart)
                                                        .count()));
#endif
            }
            errors.fetch_add(walkErrors);
            if (!path)
            {
                break;
            }
            try
            {
                FileSearchResult result;
                result.path = *path;
                ReadOptions read;
                read.validationWorkers = 1;
                read.cancel = &cancel;
                read.backend = sizeHint >= 512 * 1024 ? ReadBackend::Mapped : ReadBackend::Buffered;

#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                ReadStats searchStats;
                struct FileMetrics
                {
                    ReadStats& value;
                    ~FileMetrics()
                    {
                        files::testing::readNs.fetch_add(static_cast<unsigned long long>(value.copyOrReadMs * 1000000));
                        files::testing::validationNs.fetch_add(
                            static_cast<unsigned long long>(value.validationMs * 1000000));
                        files::testing::decodeNs.fetch_add(static_cast<unsigned long long>(value.decodeMs * 1000000));
                        files::testing::consumerNs.fetch_add(
                            static_cast<unsigned long long>(value.callbackMs * 1000000));
                        files::testing::pageFaults.fetch_add(value.pageFaults);
                    }
                } fileMetrics{searchStats};
#endif
                std::optional<MappedFile> opened;
                MappedFile::FileInfo fileInfo{};
                try
                {
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                    const auto openStart = std::chrono::steady_clock::now();
#endif
                    opened.emplace(*path, nullptr, false, false, read.backend);
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                    files::testing::openNs.fetch_add(
                        static_cast<unsigned long long>(std::chrono::duration_cast<std::chrono::nanoseconds>(
                                                            std::chrono::steady_clock::now() - openStart)
                                                            .count()));
#endif
                    fileInfo = opened->Info();
                }
                catch (const std::exception&)
                {
                    if (!openPaths.empty() && openFiles->Find(*path))
                    {
                        result.openDocument = true;
                        Publish(std::move(result), 0);
                        continue;
                    }
                    throw;
                }
                if ((fileInfo.attributes &
                     (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0)
                {
                    continue;
                }
                if (!openPaths.empty())
                {
                    std::optional<FileIdentity> identity;
                    if (fileInfo.hasFileId)
                    {
                        identity = FileIdentity{fileInfo.volume, fileInfo.high, fileInfo.low};
                    }
                    if (openFiles->Find(*path, identity))
                    {
                        opened.reset();
                        result.openDocument = true;
                        Publish(std::move(result), 0);
                        continue;
                    }
                }

                matcher.Rebase({});
                if (stream)
                {
                    stream->Reset();
                }

                constexpr size_t MemoryLimit = 1024 * 1024;
                auto text = std::make_shared<std::string>();
                struct Spool
                {
                    HANDLE file = INVALID_HANDLE_VALUE;
                    std::filesystem::path path;
                    ~Spool()
                    {
                        if (file != INVALID_HANDLE_VALUE)
                        {
                            CloseHandle(file);
                        }
                        if (!path.empty())
                        {
                            DeleteFileW(path.c_str());
                        }
                    }
                    void Open()
                    {
                        wchar_t directory[32768]{}, name[32768]{};
                        if (!GetTempPathW(_countof(directory), directory) ||
                            !GetTempFileNameW(directory, L"MPS", 0, name))
                        {
                            throw std::runtime_error("Cannot create search snapshot.");
                        }
                        path = name;
                        file = CreateFileW(name, GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                           OPEN_EXISTING, FILE_ATTRIBUTE_TEMPORARY, nullptr);
                        if (file == INVALID_HANDLE_VALUE)
                        {
                            throw std::runtime_error("Cannot write search snapshot.");
                        }
                    }
                    void Write(std::string_view bytes)
                    {
#ifdef MULTIPAD4_FILE_STREAM_TEST
#include "../tests/hooks/FileSearch.cpp.03.inc"
#endif
                        DWORD written = 0;
                        if (!WriteFile(file, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) ||
                            written != bytes.size())
                        {
                            throw std::runtime_error("Cannot write search snapshot.");
                        }
                    }
                } spool;
                result.originalWriteTime = fileInfo.writeTime;
                result.originalSize = fileInfo.size;
                struct Binary
                {
                };
                auto capture = [&](std::string_view chunk)
                {
                    if (spool.file == INVALID_HANDLE_VALUE && text->size() + chunk.size() > MemoryLimit)
                    {
                        spool.Open();
                        spool.Write(*text);
                        text = std::make_shared<std::string>();
                    }
                    if (spool.file != INVALID_HANDLE_VALUE)
                    {
                        spool.Write(chunk);
                    }
                    else
                    {
                        text->append(chunk);
                    }
                };
                Encoding searchedEncoding = Encoding::Utf8;
                try
                {
                    searchedEncoding = ReadChunks(
                        *opened,
                        [&](std::string_view chunk)
                        {
#ifdef MULTIPAD4_FILE_STREAM_TEST
#include "../tests/hooks/FileSearch.cpp.04.inc"
#endif
                            if (cancel.load())
                            {
                                throw std::runtime_error("Search cancelled.");
                            }
                            if (chunk.find('\0') != std::string_view::npos)
                            {
                                // NOLINTNEXTLINE(bugprone-std-exception-baseclass): local sentinel is caught separately
                                // from I/O failures.
                                throw Binary{}; // NOLINT(bugprone-std-exception-baseclass): local sentinel caught
                            }
                            // separately.
                            if (stream)
                            {
                                stream->Feed(chunk);
                            }
                            else
                            {
                                capture(chunk);
                            }
                        },
                        read, {},
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
                        &searchStats
#else
                        nullptr
#endif
                    );
                    if (stream)
                    {
                        stream->Finish();
                        if (!stream->hits->Count())
                        {
                            continue;
                        }
                        ReadChunks(*opened,
                                   [&](std::string_view chunk)
                                   {
#ifdef MULTIPAD4_FILE_STREAM_TEST
#include "../tests/hooks/FileSearch.cpp.05.inc"
#endif
                                       capture(chunk);
                                   },
                                   read, searchedEncoding);
                    }
                }
                catch (const Binary&)
                {
                    continue;
                }
                opened.reset();
                if (cancel.load())
                {
                    break;
                }
                std::shared_ptr<large::Document> document;
                const bool spooled = spool.file != INVALID_HANDLE_VALUE;
                if (spooled)
                {
                    CloseHandle(spool.file);
                    spool.file = INVALID_HANDLE_VALUE;
                    auto mapped = std::make_shared<MappedFile>(spool.path, nullptr, true, true);
                    document = std::make_shared<large::Document>(mapped, Encoding::Utf8);
                    // The snapshot retains the handle after the temporary name is unlinked.
                }
                else
                {
                    document = large::Document::FromUtf8(text);
                }
                const auto snapshot = document->Capture();
                const auto size = document->Size();
                matcher.Rebase(snapshot);
                auto archive = std::make_shared<large::HitArchive>();
                if (stream)
                {
                    archive = stream->hits;
                }
                else
                {
                    LineLocations locations(snapshot, cancel);
                    large::Position position = 0;
                    while (position <= size && !cancel.load())
                    {
                        auto hit = matcher.Next(position, size);
                        if (!hit)
                        {
                            break;
                        }
                        locations.Set(*hit);
                        archive->Append(*hit);
                        position = hit->end;
                        if (hit->start == hit->end)
                        {
                            if (position == size)
                            {
                                break;
                            }
                            position = static_cast<size_t>(matcher.Advance(position));
                        }
                    }
                }
                if (archive->Count() && !cancel.load())
                {
                    result.snapshot = std::make_shared<const large::Document::Snapshot>(snapshot);
                    result.archive = archive;
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
#include "../tests/hooks/FileSearch.cpp.06.inc"
#endif
                    if (!VerifyPathVersion(*path, fileInfo))
                    {
                        throw std::runtime_error("File changed while searching.");
                    }
                    // Disk-backed snapshots have a fixed queue charge independent of their resident size.
                    const size_t resultBytes =
                        (spooled ? size_t(64 * 1024) : text->size()) + (std::min)(archive->Count(), size_t(4096)) * 32;
                    Publish(std::move(result), resultBytes);
                }
            }
            catch (const std::exception&)
            {
                if (!cancel.load())
                {
                    ++errors;
                }
            }
        }
    }
    catch (const std::exception&)
    {
        if (!cancel.load())
        {
            ++errors;
        }
    }
}
} // namespace files
