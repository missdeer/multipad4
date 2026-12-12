#include "FileReplace.h"
#include "SimdText.h"
#include <windows.h>
#include <array>
#include <bit>
#include <cassert>
#include <cstring>
#include <emmintrin.h>
#include <forward_list>
#include <limits>
#include <algorithm>
#include "Scintilla.h"
#include "ScintillaTypes.h"
#include "ILoader.h"
#include "ILexer.h"
#include "Debugging.h"
#include "VectorISA.h"
#include "CharacterSet.h"
#include "Position.h"
#include "SplitVector.h"
#include "Partitioning.h"
#include "RunStyles.h"
#include "CellBuffer.h"
#include "PerLine.h"
#include "CharClassify.h"
#include "Decoration.h"
#include "CaseConvert.h"
#include "CaseFolder.h"
#include "UniConversion.h"
#include "Document.h"
namespace files
{
namespace
{
constexpr bool IsCandidateAsciiFoldStart(unsigned char folded0) noexcept
{
    switch (folded0)
    {
    case 'a':
    case 'f':
    case 'h':
    case 'i':
    case 'j':
    case 'k':
    case 's':
    case 't':
    case 'w':
    case 'y':
        return true;
    default:
        return false;
    }
}
constexpr bool IsCandidateNonAsciiLead(unsigned char leadByte, unsigned char folded0) noexcept
{
    switch (leadByte)
    {
    case 0xC3:
        return folded0 == 's';
    case 0xC4:
        return folded0 == 'i';
    case 0xC5:
        return folded0 == 's';
    case 0xC7:
        return folded0 == 'j';
    case 0xE1:
        return folded0 == 'a' || folded0 == 'h' || folded0 == 's' || folded0 == 't' || folded0 == 'w' || folded0 == 'y';
    case 0xE2:
        return folded0 == 'k';
    case 0xEF:
        return folded0 == 'f' || folded0 == 's';
    default:
        return false;
    }
}
constexpr unsigned char FoldAsciiByte(unsigned char ch) noexcept
{
    return (ch >= 'A' && ch <= 'Z') ? static_cast<unsigned char>(ch + ('a' - 'A')) : ch;
}
// MatchCaseInsensitiveAt adapts the UTF-8 case-folded matching loop from
// Scintilla's Document::FindText (3rdparty/notepad4-scintilla/scintilla/src/Document.cxx).
//
// Copyright 1998-2026 by Neil Hodgson <neilh@scintilla.org>
//
// Permission to use, copy, modify, and distribute this software and its
// documentation for any purpose and without fee is hereby granted,
// provided that the above copyright notice appear in all copies and that
// both that copyright notice and this permission notice appear in
// supporting documentation.
bool MatchCaseInsensitiveAt(std::string_view view, size_t pos, std::string_view foldedNeedle,
                            const Scintilla::Internal::CaseFolderUnicode& caseFolder, size_t& matchEnd, size_t& nextPos)
{
    size_t posDoc = pos;
    size_t indexSearch = 0;
    size_t widthFirstCharacter = 1;
    bool characterMatches = true;
    for (;;)
    {
        if (posDoc >= view.size())
        {
            characterMatches = false;
            break;
        }
        const unsigned char leadByte = static_cast<unsigned char>(view[posDoc]);
        size_t widthChar = 1;
        size_t lenFlat = 1;
        if (leadByte < 0x80)
        {
            characterMatches = static_cast<unsigned char>(foldedNeedle[indexSearch]) == FoldAsciiByte(leadByte);
        }
        else
        {
            char bytes[Scintilla::Internal::UTF8MaxBytes + 1]{static_cast<char>(leadByte)};
            const int widthCharBytes = Scintilla::Internal::UTF8BytesOfLead(leadByte);
            for (int b = 1; b < widthCharBytes; ++b)
            {
                bytes[b] = (posDoc + static_cast<size_t>(b) < view.size()) ? view[posDoc + static_cast<size_t>(b)] : 0;
            }
            widthChar = static_cast<size_t>(
                Scintilla::Internal::UTF8ClassifyMulti(reinterpret_cast<const unsigned char*>(bytes), widthCharBytes) &
                Scintilla::Internal::UTF8MaskWidth);
            if (indexSearch == 0)
            {
                widthFirstCharacter = widthChar;
            }
            if (posDoc + widthChar > view.size())
            {
                characterMatches = false;
                break;
            }
            char folded[Scintilla::Internal::UTF8MaxBytes * Scintilla::Internal::maxExpansionCaseConversion + 1];
            lenFlat = caseFolder.Fold(folded, sizeof(folded), bytes, widthChar);
            if (indexSearch + lenFlat > foldedNeedle.size())
            {
                characterMatches = false;
                break;
            }
            characterMatches = std::memcmp(folded, foldedNeedle.data() + indexSearch, lenFlat) == 0;
        }
        if (!characterMatches)
        {
            break;
        }
        posDoc += widthChar;
        indexSearch += lenFlat;
        if (indexSearch >= foldedNeedle.size())
        {
            break;
        }
    }
    if (characterMatches && indexSearch == foldedNeedle.size())
    {
        matchEnd = posDoc;
        return true;
    }
    nextPos = pos + widthFirstCharacter;
    return false;
}
bool FindNextCaseInsensitive(std::string_view view, size_t& pos, std::string_view foldedNeedle,
                             const Scintilla::Internal::CaseFolderUnicode& caseFolder, const std::atomic<bool>& cancel,
                             size_t& nextCancel, size_t& matchStart, size_t& matchEnd)
{
    constexpr size_t CancelChunk = 1024 * 1024;
    const unsigned char f0 = static_cast<unsigned char>(foldedNeedle[0]);
    const bool asciiF0 = f0 < 0x80;
    const bool asciiLetterF0 = f0 >= 'a' && f0 <= 'z';
    const bool nonAsciiCanStartF0 = asciiF0 && IsCandidateAsciiFoldStart(f0);
    const __m128i bit32 = _mm_set1_epi8(32);
    const __m128i vF0 = _mm_set1_epi8(static_cast<char>(f0));

    while (pos < view.size())
    {
        if (pos >= nextCancel)
        {
            if (cancel.load(std::memory_order_relaxed))
            {
                throw std::runtime_error("Replacement cancelled.");
            }
            nextCancel = pos + CancelChunk;
        }
        if (asciiF0)
        {
            while (pos + 16 <= view.size())
            {
                if (pos >= nextCancel)
                {
                    if (cancel.load(std::memory_order_relaxed))
                    {
                        throw std::runtime_error("Replacement cancelled.");
                    }
                    nextCancel = pos + CancelChunk;
                }
                const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(view.data() + pos));
                const __m128i folded = asciiLetterF0 ? _mm_or_si128(chunk, bit32) : chunk;
                unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(_mm_cmpeq_epi8(folded, vF0)));
                if (nonAsciiCanStartF0)
                {
                    mask |= static_cast<unsigned>(_mm_movemask_epi8(chunk));
                }
                if (!mask)
                {
                    pos += 16;
                    continue;
                }
                pos += static_cast<size_t>(std::countr_zero(mask));
                break;
            }
        }
        else
        {
            while (pos + 16 <= view.size())
            {
                if (pos >= nextCancel)
                {
                    if (cancel.load(std::memory_order_relaxed))
                    {
                        throw std::runtime_error("Replacement cancelled.");
                    }
                    nextCancel = pos + CancelChunk;
                }
                const __m128i chunk = _mm_loadu_si128(reinterpret_cast<const __m128i*>(view.data() + pos));
                const unsigned mask = static_cast<unsigned>(_mm_movemask_epi8(chunk));
                if (!mask)
                {
                    pos += 16;
                    continue;
                }
                pos += static_cast<size_t>(std::countr_zero(mask));
                break;
            }
        }
        if (pos >= view.size())
        {
            break;
        }

        const unsigned char lead = static_cast<unsigned char>(view[pos]);
        if (lead < 0x80)
        {
            if (!asciiF0 || FoldAsciiByte(lead) != f0)
            {
                ++pos;
                continue;
            }
            if (foldedNeedle.size() == 1)
            {
                matchStart = pos;
                matchEnd = pos + 1;
                pos = matchEnd;
                return true;
            }
            if (pos + foldedNeedle.size() <= view.size())
            {
                size_t i = 1;
                bool allAsciiMatched = true;
                for (; i < foldedNeedle.size(); ++i)
                {
                    const unsigned char c = static_cast<unsigned char>(view[pos + i]);
                    if (c >= 0x80)
                    {
                        allAsciiMatched = false;
                        break;
                    }
                    if (FoldAsciiByte(c) != static_cast<unsigned char>(foldedNeedle[i]))
                    {
                        allAsciiMatched = false;
                        i = 0;
                        break;
                    }
                }
                if (allAsciiMatched)
                {
                    matchStart = pos;
                    matchEnd = pos + foldedNeedle.size();
                    pos = matchEnd;
                    return true;
                }
                if (i == 0)
                {
                    ++pos;
                    continue;
                }
            }
        }
        else if (asciiF0 && !IsCandidateNonAsciiLead(lead, f0))
        {
            char bytes[Scintilla::Internal::UTF8MaxBytes + 1]{static_cast<char>(lead)};
            const int widthCharBytes = Scintilla::Internal::UTF8BytesOfLead(lead);
            for (int b = 1; b < widthCharBytes; ++b)
            {
                bytes[b] = (pos + static_cast<size_t>(b) < view.size()) ? view[pos + static_cast<size_t>(b)] : 0;
            }
            pos += static_cast<size_t>(
                Scintilla::Internal::UTF8ClassifyMulti(reinterpret_cast<const unsigned char*>(bytes), widthCharBytes) &
                Scintilla::Internal::UTF8MaskWidth);
            continue;
        }

        size_t candidateEnd = 0;
        size_t nextPos = pos + 1;
        if (MatchCaseInsensitiveAt(view, pos, foldedNeedle, caseFolder, candidateEnd, nextPos))
        {
            matchStart = pos;
            matchEnd = candidateEnd;
            pos = candidateEnd;
            return true;
        }
        pos = nextPos;
    }
    return false;
}
} // namespace
Text ReadReplacement(const std::filesystem::path& path, const std::atomic<bool>& cancel)
{
    struct Input
    {
        HANDLE file = INVALID_HANDLE_VALUE, mapping = nullptr;
        const char* view = nullptr;
        ~Input()
        {
            if (view)
            {
                UnmapViewOfFile(view);
            }
            if (mapping)
            {
                CloseHandle(mapping);
            }
            if (file != INVALID_HANDLE_VALUE)
            {
                CloseHandle(file);
            }
        }
    } input;
    if (cancel.load())
    {
        throw std::runtime_error("File read cancelled.");
    }
    input.file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    LARGE_INTEGER size{};
    if (input.file == INVALID_HANDLE_VALUE || !GetFileSizeEx(input.file, &size) || size.QuadPart < 0)
    {
        throw std::runtime_error("Cannot read replacement file.");
    }
    if (static_cast<unsigned long long>(size.QuadPart) > (std::numeric_limits<size_t>::max)())
    {
        throw std::runtime_error("File exceeds available address space.");
    }
    if (size.QuadPart)
    {
        input.mapping = CreateFileMappingW(input.file, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (input.mapping)
        {
            input.view = static_cast<const char*>(MapViewOfFile(input.mapping, FILE_MAP_READ, 0, 0, 0));
        }
        if (!input.view)
        {
            throw std::runtime_error("Cannot map replacement input; file retained.");
        }
    }
    ReadOptions options;
    options.cancel = &cancel;
    return DecodeMapped(std::string_view(input.view ? input.view : "", static_cast<size_t>(size.QuadPart)), options);
}
ReplaceResult ReplaceContents(Text text, const ReplacePattern& pattern, const std::atomic<bool>& cancel)
{
    using namespace Scintilla;
    using namespace Scintilla::Internal;
    ReplaceResult result;
    result.text.encoding = text.encoding;
    if (pattern.needle.empty())
    {
        return result;
    }
    if (cancel.load(std::memory_order_relaxed))
    {
        throw std::runtime_error("Replacement cancelled.");
    }
    auto source = std::make_shared<const std::string>(std::move(text.utf8));
    result.hits.snapshot =
        std::make_shared<const large::Document::Snapshot>(large::Document::FromUtf8(source)->Capture());
    result.hits.archive = std::make_shared<large::HitArchive>();
    // The temporary edit archive maps original UTF-8 spans to sequential replacement spans.
    result.edits = std::make_shared<ReplacementEdits>();
    auto& edits = *result.edits;
    const bool singlePass = (pattern.flags & (SCFIND_REGEXP | SCFIND_WHOLEWORD | SCFIND_WORDSTART)) == 0;
    const bool literalSequential =
        singlePass && !pattern.captures && simd::IsValidUtf8(pattern.needle) && simd::IsValidUtf8(pattern.replacement);
    if (literalSequential)
    {
        size_t originalLine = 0, originalLineStart = 0, nextBreak = source->find_first_of("\r\n");
        size_t copied = 0;
        auto recordMatch = [&](size_t matchStart, size_t matchEnd)
        {
            if ((result.replacements & 1023) == 0 && cancel.load(std::memory_order_relaxed))
            {
                throw std::runtime_error("Replacement cancelled.");
            }
            while (nextBreak < matchStart)
            {
                const size_t width =
                    (*source)[nextBreak] == '\r' && nextBreak + 1 < source->size() && (*source)[nextBreak + 1] == '\n'
                        ? 2
                        : 1;
                if (nextBreak + width > matchStart)
                {
                    break;
                }
                ++originalLine;
                originalLineStart = nextBreak + width;
                nextBreak = source->find_first_of("\r\n", originalLineStart);
            }
            large::SearchHit hit;
            hit.start = matchStart;
            hit.end = matchEnd;
            hit.line = originalLine;
            hit.lineStart = originalLineStart;
            result.hits.archive->Append(hit);

            if (result.replacements == 0)
            {
                const size_t matchLen = matchEnd - matchStart;
                const size_t margin = pattern.replacement.size() <= matchLen
                                          ? 0
                                          : (std::min<size_t>)(source->size() / 16, 4 * 1024 * 1024);
                const size_t reserveSize =
                    pattern.replacement.size() <= matchLen
                        ? source->size()
                        : (std::max)(source->size() + margin,
                                     matchStart + pattern.replacement.size() + (source->size() - matchEnd));
                result.text.utf8.reserve(reserveSize);
            }
            result.text.utf8.append(source->data() + copied, matchStart - copied);
            const large::Position resultStart = result.text.utf8.size();
            result.text.utf8.append(pattern.replacement);
            const large::Position resultEnd = result.text.utf8.size();
            edits.Append({matchStart, matchEnd, resultStart, resultEnd});
            copied = matchEnd;
            ++result.replacements;
        };

        const std::string_view view(*source);
        if (pattern.flags & SCFIND_MATCHCASE)
        {
            constexpr size_t CancelChunk = 1024 * 1024;
            const std::string_view needle(pattern.needle);
            const size_t needleLen = needle.size();
            for (size_t pos = 0; pos + needleLen <= view.size();)
            {
                if (cancel.load(std::memory_order_relaxed))
                {
                    throw std::runtime_error("Replacement cancelled.");
                }
                const size_t windowEnd = (std::min)(view.size(), pos + (std::max)(CancelChunk, needleLen));
                const size_t found = view.substr(0, windowEnd).find(needle, pos);
                if (found != std::string_view::npos)
                {
                    recordMatch(found, found + needleLen);
                    pos = found + needleLen;
                }
                else
                {
                    if (windowEnd == view.size())
                    {
                        break;
                    }
                    pos = windowEnd - (needleLen - 1);
                }
            }
        }
        else
        {
            CaseFolderUnicode caseFolder;
            std::string foldedNeedle(pattern.needle.size() * maxExpansionCaseConversion + 1, '\0');
            const size_t foldedSize =
                caseFolder.Fold(foldedNeedle.data(), foldedNeedle.size(), pattern.needle.data(), pattern.needle.size());
            foldedNeedle.resize(foldedSize);
            if (!foldedNeedle.empty())
            {
                size_t pos = 0, nextCancel = 0, matchStart = 0, matchEnd = 0;
                while (FindNextCaseInsensitive(view, pos, foldedNeedle, caseFolder, cancel, nextCancel, matchStart,
                                               matchEnd))
                {
                    recordMatch(matchStart, matchEnd);
                }
            }
        }
        if (cancel.load())
        {
            throw std::runtime_error("Replacement cancelled.");
        }
        if (result.replacements == 0)
        {
            result.text.utf8 = *source;
        }
        else if (copied < source->size())
        {
            const size_t tail = source->size() - copied;
            if (result.text.utf8.size() + tail > result.text.utf8.capacity() &&
                result.text.utf8.capacity() >= 1024 * 1024)
            {
                std::string exact;
                exact.reserve(result.text.utf8.size() + tail);
                exact.append(result.text.utf8);
                exact.append(source->data() + copied, tail);
                result.text.utf8 = std::move(exact);
            }
            else
            {
                result.text.utf8.append(source->data() + copied, tail);
            }
        }
    }
    else
    {
        Document document(DocumentOption::StylesNone);
        document.SetDBCSCodePage(65001);
        document.SetCaseFolder(std::make_unique<CaseFolderUnicode>());
        document.SetUndoCollection(false);
        document.InsertString(0, *source);
        const auto flags = static_cast<FindOption>(pattern.flags);
        auto search = [&](Sci::Position start)
        {
            if (cancel.load())
            {
                throw std::runtime_error("Replacement cancelled.");
            }
            Sci::Position length = pattern.needle.size();
            auto found = document.FindText(start, document.Length(), pattern.needle.data(), flags, &length);
            if (found == -2)
            {
                throw std::runtime_error("Invalid regular expression.");
            }
            return std::pair(found, length);
        };
        // Preserve the original Finder positions even when replacement changes later matches.
        if (!singlePass)
        {
            for (Sci::Position start = 0; start <= document.Length();)
            {
                const auto [found, length] = search(start);
                if (found < 0)
                {
                    break;
                }
                const auto line = document.LineFromPosition(found);
                large::SearchHit hit;
                hit.start = found;
                hit.end = found + length;
                hit.line = line;
                hit.lineStart = document.LineStart(line);
                result.hits.archive->Append(hit);
                if (length)
                {
                    start = found + length;
                }
                else
                {
                    if (found == document.Length())
                    {
                        break;
                    }
                    start = document.MovePositionOutsideChar(found + 1, 1, true);
                }
            }
        }
        Sci::Position delta = 0;
        size_t originalLine = 0, originalLineStart = 0, nextBreak = source->find_first_of("\r\n");
        for (Sci::Position start = 0; start <= document.Length();)
        {
            const auto [found, length] = search(start);
            if (found < 0)
            {
                break;
            }
            if (singlePass)
            {
                large::SearchHit hit;
                hit.start = found - delta;
                hit.end = hit.start + length;
                while (nextBreak < hit.start)
                {
                    const size_t width = (*source)[nextBreak] == '\r' && nextBreak + 1 < source->size() &&
                                                 (*source)[nextBreak + 1] == '\n'
                                             ? 2
                                             : 1;
                    if (nextBreak + width > hit.start)
                    {
                        break;
                    }
                    ++originalLine;
                    originalLineStart = nextBreak + width;
                    nextBreak = source->find_first_of("\r\n", originalLineStart);
                }
                hit.line = originalLine;
                hit.lineStart = originalLineStart;
                result.hits.archive->Append(hit);
            }
            Sci::Position size = pattern.replacement.size();
            const char* replacement = pattern.replacement.data();
            if (pattern.captures)
            {
                replacement = document.SubstituteByPosition(replacement, &size);
            }
            // Substitute storage belongs to the matcher, and remains valid through these edits.
            document.DeleteChars(found, length);
            document.InsertString(found, replacement, size);
            edits.Append({static_cast<large::Position>(found - delta),
                          static_cast<large::Position>(found - delta + length), static_cast<large::Position>(found),
                          static_cast<large::Position>(found + size)});
            delta += size - length;
            ++result.replacements;
            start = found + size;
            if (!length)
            {
                if (start >= document.Length())
                {
                    break;
                }
                start = document.MovePositionOutsideChar(start + 1, 1, true);
            }
        }
        if (cancel.load())
        {
            throw std::runtime_error("Replacement cancelled.");
        }
        result.text.utf8.assign(document.RangePointer(0, document.Length()), document.Length());
    }
    result.hits.replacementTargets = std::make_shared<ReplacementTargets>();
    size_t editIndex = 0, editPageStart = 0;
    auto editPage = edits.Page(0, (std::min)(size_t(4096), edits.Count()));
    auto edit = [&]() -> const ReplacementEdit*
    {
        if (editIndex >= edits.Count())
        {
            return nullptr;
        }
        if (editIndex >= editPageStart + editPage.size())
        {
            editPageStart = editIndex;
            editPage = edits.Page(editIndex, 4096);
        }
        return &editPage[editIndex - editPageStart];
    };
    Sci::Position shift = 0;
    auto map = [&](large::Position position, bool end, bool zero)
    {
        auto current = edit();
        while (current && current->sourceEnd <= position && (current->sourceStart < position || (!end && !zero)))
        {
            shift = static_cast<Sci::Position>(current->resultEnd) - static_cast<Sci::Position>(current->sourceEnd);
            ++editIndex;
            current = edit();
        }
        if (current && current->sourceStart <= position && position <= current->sourceEnd)
        {
            if (end && position == current->sourceStart && (!zero || current->sourceStart != current->sourceEnd))
            {
                return static_cast<large::Position>(static_cast<Sci::Position>(position) + shift);
            }
            return end ? current->resultEnd : current->resultStart;
        }
        return static_cast<large::Position>(static_cast<Sci::Position>(position) + shift);
    };
    const auto plain = result.text.encoding;
    const auto pageCode = CodePage(plain);
    const bool fullEditorOnly = pageCode == CP_UTF7 || pageCode == 50220 || pageCode == 50221 || pageCode == 50222 ||
                                pageCode == 50225 || pageCode == 50227 || pageCode == 50229 || pageCode == 52936;
    large::Position converted = 0, native = 0;
    auto encodedLength = [&](large::Position first, large::Position last) -> large::Position
    {
        if (first == last)
        {
            return 0;
        }
        if (plain == Encoding::Utf8 || plain == Encoding::Utf8Bom || fullEditorOnly)
        {
            return last - first;
        }
        large::Position length = 0;
        while (first < last)
        {
            if (cancel.load())
            {
                throw std::runtime_error("Replacement cancelled.");
            }
            auto end = (std::min)(last, first + 64 * 1024);
            while (end < last && (static_cast<unsigned char>(result.text.utf8[end]) & 0xC0) == 0x80)
            {
                --end;
            }
            length += EncodedByteLength(std::string_view(result.text.utf8).substr(first, end - first), plain, false);
            first = end;
        }
        return length;
    };
    ReplacementTarget previous{};
    for (size_t first = 0; first < result.hits.archive->Count();)
    {
        const auto page = result.hits.archive->Page(first, 4096);
        for (const auto& hit : page)
        {
            const bool zero = hit.start == hit.end;
            const auto start = map(hit.start, false, zero), end = map(hit.end, true, zero);
            native += encodedLength(converted, start);
            converted = start;
            const auto nativeEnd = previous.utf8Start == start && previous.utf8End == end
                                       ? previous.nativeEnd
                                       : native + encodedLength(start, end);
            previous = {start, end, native, nativeEnd};
            result.hits.replacementTargets->Append(previous);
        }
        first += page.size();
    }

    return result;
}
ReplaceVersion ReplacementVersion(const std::filesystem::path& path)
{
    HANDLE handle =
        CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                    OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        throw std::runtime_error("Cannot inspect replacement file.");
    }
    BY_HANDLE_FILE_INFORMATION info{};
    const bool ok = GetFileInformationByHandle(handle, &info) != FALSE;
    CloseHandle(handle);
    if (!ok || (info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)))
    {
        throw std::runtime_error("Replacement file changed.");
    }
    auto value = [](DWORD hi, DWORD lo)
    {
        return (static_cast<unsigned long long>(hi) << 32) | lo;
    };
    return {info.dwVolumeSerialNumber,
            info.nFileIndexHigh,
            info.nFileIndexLow,
            info.nNumberOfLinks,
            value(info.nFileSizeHigh, info.nFileSizeLow),
            value(info.ftLastWriteTime.dwHighDateTime, info.ftLastWriteTime.dwLowDateTime)};
}
void CommitReplacement(const std::filesystem::path& path, const Text& text, const ReplaceVersion& version,
                       const std::atomic<bool>& cancel, const std::function<void()>& committed)
{
    auto validate = [&]
    {
        if (cancel.load() || ReplacementVersion(path) != version)
        {
            throw std::runtime_error("Replacement conflict; file retained.");
        }
    };
    WriteAtomicChunks(path,
                      [&](const ChunkConsumer& consume)
                      {
                          EncodeChunks(text, consume);
                      },
                      validate, committed);
}
} // namespace files
namespace large
{
bool ResetHeadlessDocument(Scintilla::IDocumentEditable* handle, std::string_view text, bool readOnly)
{
    auto* doc = static_cast<Scintilla::Internal::Document*>(handle);
    return doc != nullptr && doc->ResetContents(text, readOnly);
}
} // namespace large
