#include <cstddef>
#include <cstdint>
#include <cassert>
#include <cstring>
#include <cstdio>
#include <stdexcept>
#include <compare>
#include <string>
#include <string_view>
#include <vector>
#include <array>
#include <forward_list>
#include <optional>
#include <algorithm>
#include <memory>
#include <map>
#include <random>
#include <chrono>
#include <windows.h>
#include <psapi.h>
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
#include "CaseFolder.h"
#include "Document.h"
#include "LiteralSearchMetrics.h"
#include "LexerCheckpointTests.h"
#include "ChunkedBufferTests.h"
#include "Geometry.h"
#include "Platform.h"
#include "XPM.h"
#include "ParallelSupport.h"
namespace Scintilla::Internal
{
class Selection;
class Style;
class ViewStyle;
} // namespace Scintilla::Internal
#include "PositionCache.h"

using namespace Scintilla;
using namespace Scintilla::Internal;
// This document-only test never invokes the host case-conversion command.
char* EditMapTextCase(int, const char*, size_t&, unsigned int) noexcept { std::terminate(); }
static void Require(bool value) { if (!value) throw std::runtime_error("Literal search cache regression"); }
static std::string Text(Document& document) {
    std::string text(document.Length(), '\0');
    document.GetCharRange(text.data(), 0, document.Length());
    return text;
}
static void Compare(Document& document, std::string_view pattern, Sci::Position start, Sci::Position end, int flags) {
    Document fresh(DocumentOption::StylesNone);
    fresh.SetDBCSCodePage(document.dbcsCodePage);
    fresh.SetCaseFolder(std::make_unique<CaseFolderUnicode>());
    fresh.InsertString(0, Text(document));
    Sci::Position expectedLength = pattern.size(), length = pattern.size();
    const auto expected = fresh.FindText(start, end, pattern.data(), static_cast<FindOption>(flags), &expectedLength);
    const auto found = document.FindText(start, end, pattern.data(), static_cast<FindOption>(flags), &length);
    Require(found == expected && length == expectedLength);
}
static void CheckGuardedStorage(char* guard)
{
    SpecialRepresentations representations;
    std::copy_n("abcd", 4, guard - 4);
    for (size_t length = 0; length <= 4; ++length)
    {
        const std::string_view key(guard - length, length);
        representations.SetRepresentation(key, "TEST");
        const auto* found = representations.RepresentationFromCharacter(key);
        Require(found && found->GetStringRep() == "TEST");
        representations.ClearRepresentation(key);
        Require(!representations.RepresentationFromCharacter(key));
    }

    Lexilla::WordList words;
    for (const size_t size : {0, 1, 15, 16, 17, 31, 32, 33, 63, 64, 65})
    {
        char* list = guard - size - 1;
        std::memset(list, ' ', size);
        list[size] = '\0';
        Require(words.Set(list) && !words.InList("a"));
        if (size >= 3)
        {
            std::memcpy(list + size - 3, "\xe4\xb8\xad", 3);
            Require(words.Set(list) && words.InList("\xe4\xb8\xad"));
        }
        const auto mixed = std::string(size, ' ') + "alpha\t\xe4\xb8\xad \xc3\xa9 \xff beta\r\n";
        Require(words.Set(mixed.c_str()) && words.InList("alpha") && words.InList("beta") &&
                words.InList("\xe4\xb8\xad") && words.InList("\xc3\xa9") && words.InList("\xff"));
    }
    Require(words.Set("Caf\xc3\xa9 \xc3\xa9~test \xc3\xa9xyz()", Lexilla::WordList::KeywordAttr_MakeLower));
    Require(words.InList("caf\xc3\xa9") && words.InListAbbreviated("\xc3\xa9te", '~') &&
            words.InListPrefixed("\xc3\xa9xyz", '('));

    Require(words.Set("éi() éj() ék() él() ém()"));
    Require(words.InListPrefixed("ék", '(') && !words.InListPrefixed("éC", '('));
    for (size_t count = 0; count <= 33; ++count)
    {
        auto* input = reinterpret_cast<unsigned char*>(guard) - 4 * count;
        std::vector<unsigned char> output(4 * count + 2, 0x5a);
        for (size_t i = 0; i < 4 * count; ++i)
        {
            input[i] = static_cast<unsigned char>(i * 97 + count);
        }
        RGBAImage::BGRAFromRGBA(output.data() + 1, input, count);
        Require(output.front() == 0x5a && output.back() == 0x5a);
        for (size_t i = 0; i < 4 * count; i += 4)
        {
            const int alpha = input[i + 3];
            for (size_t channel = 0; channel < 3; ++channel)
            {
                Require(output[1 + i + channel] == (input[i + 2 - channel] * alpha + 127) / 255);
            }
            Require(output[1 + i + 3] == alpha);
        }
    }
}
static void Regression() {
    SYSTEM_INFO system{}; GetSystemInfo(&system);
    auto pages = static_cast<char*>(VirtualAlloc(nullptr, system.dwPageSize * 2, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    Require(pages != nullptr);
    DWORD previous{};
    Require(VirtualProtect(pages + system.dwPageSize, system.dwPageSize, PAGE_NOACCESS, &previous) != FALSE);
    CheckGuardedStorage(pages + system.dwPageSize);
    for (int size : {1, 15, 16, 17, 31, 32, 33, 63, 64, 65}) {
        char* pattern = pages + system.dwPageSize - size;
        memset(pattern, 'a', size);
        Document guarded(DocumentOption::StylesNone);
        guarded.SetDBCSCodePage(65001);
        guarded.InsertString(0, std::string(size + 1, 'a'));
        for (int gap = 0; gap <= size + 1; ++gap) {
            guarded.InsertString(gap, "!"); guarded.DeleteChars(gap, 1);
            for (int end = 0; end <= size + 1; ++end) {
                Sci::Position length = size;
                Require(guarded.FindText(0, end, pattern, FindOption::MatchCase, &length) == (end < size ? -1 : 0));
            }
        }
    }
    VirtualFree(pages, 0, MEM_RELEASE);
    // Byte oracle is independent of FindText, including every possible gap location.
    const std::string mixed = " ab aab 中a😀\xff\xc0" "a ab\r\na";
    for (size_t gap = 0; gap <= mixed.size(); ++gap) {
        Document split(DocumentOption::StylesNone);
        split.SetDBCSCodePage(65001);
        split.InsertString(0, mixed);
        split.InsertString(gap, "!"); split.DeleteChars(gap, 1);
        for (const std::string pattern : {std::string("a"), std::string("ab"), std::string("aab"), std::string(65, 'a')}) {
            for (size_t start = 0; start <= mixed.size(); ++start) for (size_t end = start; end <= mixed.size(); ++end) {
                for (auto flags : {FindOption::MatchCase, FindOption::MatchCase | FindOption::WholeWord, FindOption::MatchCase | FindOption::WordStart}) {
                    const auto first = split.MovePositionOutsideChar(start, 1, false);
                    const auto last = split.MovePositionOutsideChar(end, 1, false);
                    Sci::Position expected = -1;
                    for (auto at = first; at + static_cast<Sci::Position>(pattern.size()) <= last; ++at) {
                        if (mixed.compare(at, pattern.size(), pattern) == 0 && split.MatchesWordOptions(flags, at, pattern.size())) { expected = at; break; }
                    }
                    Sci::Position length = pattern.size();
                    Require(split.FindText(start, end, pattern.data(), flags, &length) == expected && length == static_cast<Sci::Position>(pattern.size()));
                }
            }
        }
    }
    Document document(DocumentOption::StylesNone), peer(DocumentOption::StylesNone);
    const std::string text = "ab abab ABC word ab_word 中ab😀 ab\r\nlast abab";
    document.InsertString(0, text);
    peer.InsertString(0, "different abab and zzzz");
    document.SetCaseFolder(std::make_unique<CaseFolderUnicode>());
    std::mt19937 random(139);
    for (int codePage : {65001, 0, 932, 936, 65001}) {
        document.SetDBCSCodePage(codePage);
        for (const std::string& pattern : {std::string(), std::string("a"), std::string("ab"), std::string("abab"), std::string("zz"), std::string("ab_word"), std::string("中"), std::string(64, 'a'), std::string(65, 'a')}) {
            for (int flags : {SCFIND_MATCHCASE, SCFIND_MATCHCASE | SCFIND_WHOLEWORD, SCFIND_MATCHCASE | SCFIND_WORDSTART}) {
                for (int repeat = 0; repeat < 3; ++repeat) {
                    Compare(document, pattern, 0, document.Length(), flags);
                    Compare(document, pattern, document.Length(), 0, flags);
                }
                for (int i = 0; i < 10; ++i) {
                    const auto start = random() % (text.size() + 1), end = random() % (text.size() + 1);
                    Compare(document, pattern, start, end, flags);
                }
            }
        }
    }
    document.SetDBCSCodePage(65001);
    document.SetCaseFolder(std::make_unique<CaseFolderUnicode>());
    char reused[] = "abab";
    for (int i = 0; i < 1000; ++i) {
        memcpy(reused, i % 2 ? "abab" : "word", 4);
        Compare(document, std::string_view(reused, 4), 0, document.Length(), SCFIND_MATCHCASE);
        Compare(peer, "abab", peer.Length(), 0, SCFIND_MATCHCASE);
    }
    for (int flags : {0, SCFIND_MATCHCASE, SCFIND_MATCHCASE | SCFIND_WHOLEWORD}) Compare(document, "ab", 0, document.Length(), flags);
    // Move the gap without changing the bytes, then edit with the same cached pattern.
    document.InsertString(10, "!"); document.DeleteChars(10, 1);
    Compare(document, "ab", 0, document.Length(), SCFIND_MATCHCASE);
    document.InsertString(0, "ab ");
    Compare(document, "ab", 0, document.Length(), SCFIND_MATCHCASE);
    document.DeleteChars(0, 3);
    document.SetSavePoint();
    document.BeginUndoAction();
    size_t count = 0;
    for (Sci::Position start = 0;;) {
        Sci::Position length = 2;
        const auto found = document.FindText(start, document.Length(), "ab", FindOption::MatchCase, &length);
        if (found < 0) break;
        document.DeleteChars(found, length);
        document.InsertString(found, "xyz");
        ++count; start = found + 3;
    }
    document.EndUndoAction();
    auto expected = text;
    size_t expectedCount = 0;
    for (size_t at = 0; (at = expected.find("ab", at)) != std::string::npos; at += 3) { expected.replace(at, 2, "xyz"); ++expectedCount; }
    Require(count == expectedCount && Text(document) == expected && !document.IsSavePoint());
    document.Undo(); Require(Text(document) == text && document.IsSavePoint());
    document.Redo(); Require(Text(document) == expected);
    Document legacy(DocumentOption::StylesNone), longLine(DocumentOption::StylesNone);
    legacy.SetDBCSCodePage(932);
    legacy.InsertString(0, "\x81\x61" "ab \x82\xa0" "ab");
    for (int repeat = 0; repeat < 3; ++repeat) {
        Compare(legacy, "ab", 0, legacy.Length(), SCFIND_MATCHCASE);
        Compare(legacy, "ab", legacy.Length(), 1, SCFIND_MATCHCASE);
        Compare(legacy, std::string_view("\x81\x61", 2), 0, legacy.Length(), SCFIND_MATCHCASE);
    }
    longLine.InsertString(0, std::string(160, 'a') + 'b');
    for (int length : {64, 65}) for (int repeat = 0; repeat < 3; ++repeat) {
        const auto pattern = std::string(length - 1, 'a') + 'b';
        Compare(longLine, pattern, 0, longLine.Length(), SCFIND_MATCHCASE);
        Compare(longLine, pattern, longLine.Length(), 0, SCFIND_MATCHCASE);
    }
}
static void VerifyMetrics() {
    Document document(DocumentOption::StylesNone);
    document.InsertString(0, "ab ac ab");
    literalSearchMetrics::Reset();
    std::puts("case,calls,preparations,copied_bytes");
    const auto check = [&](const char* name, std::string_view pattern, bool reverse, int flags, unsigned long long preparations) {
        Sci::Position length = pattern.size();
        document.FindText(reverse ? document.Length() : 0, reverse ? 0 : document.Length(), pattern.data(), static_cast<FindOption>(flags), &length);
        Require(literalSearchMetrics::calls != 0 && literalSearchMetrics::preparations == preparations);
        std::printf("%s,%llu,%llu,%llu\n", name, literalSearchMetrics::calls, literalSearchMetrics::preparations, literalSearchMetrics::copiedBytes);
    };
    char reused[] = "ab";
    check("first", reused, false, SCFIND_MATCHCASE, 1);
    check("repeat", reused, false, SCFIND_MATCHCASE, 1);
    memcpy(reused, "ac", 2);
    check("same-address-new-bytes", reused, false, SCFIND_MATCHCASE, 2);
    check("direction", reused, true, SCFIND_MATCHCASE, 3);
    check("word-option", reused, true, SCFIND_MATCHCASE | SCFIND_WHOLEWORD, 3);
    document.SetDBCSCodePage(0);
    check("encoding", reused, true, SCFIND_MATCHCASE, 3);
    check("long-fallback", std::string(65, 'x'), false, SCFIND_MATCHCASE, 4);
    check("restore-small", reused, true, SCFIND_MATCHCASE, 4);
    check("single-byte", "a", false, SCFIND_MATCHCASE, 4);
    check("miss", "zz", false, SCFIND_MATCHCASE, 5);
    check("repeat-miss", "zz", false, SCFIND_MATCHCASE, 5);
}
int main(int argc, char** argv) {
    if (argc > 1 && std::string_view(argv[1]) == "--verify-cache-metrics") { VerifyMetrics(); return 0; }
    if (argc == 1) { Regression(); lexerCheckpointTests::Regression(); RunChunkedBufferTests(); RunChunkedDocumentTests(); return 0; }
    if (std::string_view(argv[1]) == "--checkpoint-benchmark") { lexerCheckpointTests::Benchmark(); return 0; }
    if (std::string_view(argv[1]) == "--checkpoint-metrics") { lexerMetrics::Reset(); lexerCheckpointTests::Benchmark(); return 0; }
    if (std::string_view(argv[1]) == "--storage-benchmark")
    {
        BenchmarkChunkedDocument();
        return 0;
    }
    if (std::string_view(argv[1]) == "--storage-isa-benchmark")
    {
        BenchmarkStorageISA();
        return 0;
    }

    std::puts("length,density,round,find_all_us,find_next_mean_us,hits,calls,preparations,copied_bytes,cold_first_us,cold_preparations,cold_copied_bytes");
    for (int length : {1, 2, 4, 8, 16, 64, 65}) for (int density = 0; density < 3; ++density) {
        const std::string pattern = std::string(length - 1, 'a') + 'b';
        const bool small = std::string_view(argv[1]) == "--benchmark-short";
        const bool mixed = std::string_view(argv[1]) == "--benchmark-mixed";
        std::string text(small ? 128 : 1024 * 1024, 'x');
        if (mixed) for (size_t at = 0; at + 7 < text.size(); at += 16) text.replace(at, 6, "中文");
        const size_t stride = density == 0 ? length + 1 : 4096;
        size_t expected = 0;
        if (density != 2) for (size_t at = 0; at + pattern.size() <= text.size(); at += stride) { text.replace(at, pattern.size(), pattern); ++expected; }
        Document document(DocumentOption::StylesNone);
        document.SetDBCSCodePage(65001);
        document.SetUndoCollection(false); document.InsertString(0, text);
        literalSearchMetrics::Reset();
        Sci::Position firstLength = pattern.size();
        const auto firstBegin = std::chrono::steady_clock::now();
        const auto first = document.FindText(0, document.Length(), pattern.data(), FindOption::MatchCase, &firstLength);
        const double cold = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - firstBegin).count();
        Require(first == (density == 2 ? -1 : 0));
        const auto coldPreparations = literalSearchMetrics::preparations, coldCopied = literalSearchMetrics::copiedBytes;
        for (int round = -3; round < 30; ++round) {
            literalSearchMetrics::Reset();
            size_t hits = 0;
            const auto begin = std::chrono::steady_clock::now();
            for (Sci::Position start = 0;;) {
                Sci::Position size = pattern.size();
                const auto found = document.FindText(start, document.Length(), pattern.data(), FindOption::MatchCase, &size);
                if (found < 0) break;
                Require(size == length && found == static_cast<Sci::Position>(hits * stride));
                ++hits; start = found + size;
            }
            const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - begin).count();
            Require(hits == expected);
            const auto calls = literalSearchMetrics::calls, preparations = literalSearchMetrics::preparations, copied = literalSearchMetrics::copiedBytes;
            const int clicks = static_cast<int>(std::min<size_t>(density == 0 ? 128 : 4, std::max<size_t>(1, expected)));
            Sci::Position start = 0;
            const auto nextBegin = std::chrono::steady_clock::now();
            for (int click = 0; click < clicks; ++click) {
                Sci::Position size = pattern.size();
                const auto found = document.FindText(start, document.Length(), pattern.data(), FindOption::MatchCase, &size);
                Require(found == (density == 2 ? -1 : static_cast<Sci::Position>(click * stride)));
                if (found >= 0) start = found + size;
            }
            const double next = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - nextBegin).count() / clicks;
            if (round >= 0) std::printf("%d,%d,%d,%.3f,%.6f,%zu,%llu,%llu,%llu,%.3f,%llu,%llu\n", length, density, round, us, next, hits,
                calls, preparations, copied, cold, coldPreparations, coldCopied);
        }
    }
    FILETIME created{}, exited{}, kernel{}, user{};
    GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user);
    const auto ticks = [](FILETIME value) { return (static_cast<unsigned long long>(value.dwHighDateTime) << 32) | value.dwLowDateTime; };
    PROCESS_MEMORY_COUNTERS memory{}; memory.cb = sizeof(memory);
    GetProcessMemoryInfo(GetCurrentProcess(), &memory, sizeof(memory));
    std::fprintf(stderr, "cpu_seconds=%.6f,peak_private_bytes=%zu,peak_working_set_bytes=%zu,document_bytes=%zu\n",
        (ticks(kernel) + ticks(user)) / 10000000.0, memory.PeakPagefileUsage, memory.PeakWorkingSetSize, sizeof(Document));
}
