#include "SimdText.h"
#include "SimdGraphics.h"
#include "SimdUtf8.h"
#include "../tools/isa-benchmark/Corpus.h"
#include <chrono>
#ifdef MULTIPAD4_TEST_HIGHWAY
#include "HighwayAscii.h"
#endif
#include <windows.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <iostream>
#include <random>
#include <stdexcept>
#include <string>
void Require(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void Check(std::string_view text) {
    size_t counts[3]{};
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\r') {
            if (i + 1 < text.size() && text[i + 1] == '\n') { ++counts[0]; ++i; }
            else ++counts[1];
        } else if (text[i] == '\n') ++counts[2];
    }
    for (int preferred = 0; preferred < 3; ++preferred) {
        auto actual = simd::AnalyzeLineEndings(text, preferred);
        Require(std::equal(std::begin(counts), std::end(counts), actual.linesCount), "SIMD EOL counts differ");
        auto maximum = (std::max)({counts[0], counts[1], counts[2]});
        int mode = preferred;
        if (counts[mode] != maximum) mode = counts[0] == maximum ? 0 : counts[2] == maximum ? 2 : 1;
        Require(actual.iEOLMode == mode, "EOL majority/tie selection differs");
        Require(actual.totalLineCount == counts[0] + counts[1] + counts[2] + 1, "Line allocation count differs");
        Require(actual.bInconsistent == ((counts[0] != 0) + (counts[1] != 0) + (counts[2] != 0) > 1), "Mixed EOL detection differs");
    }
    const size_t initialColumn = 3, tabWidth = 5;
    size_t characters = 0, column = initialColumn;
    for (unsigned char byte : text) {
        if ((byte & 0xC0) == 0x80) continue;
        ++characters;
        if (byte == '\t') column += tabWidth - column % tabWidth;
        else if (byte != '\r' && byte != '\n') ++column;
    }
    const auto measured = simd::MeasureUtf8(text, initialColumn, tabWidth);
    Require(measured.characters == characters && measured.column == column, "SIMD UTF-8 measurements differ");
    const auto countOnly = simd::MeasureUtf8(text, initialColumn);
    Require(countOnly.characters == characters && countOnly.column == initialColumn, "SIMD UTF-8 character count differs");
    bool ascii = std::all_of(text.begin(), text.end(), [](unsigned char c) { return c < 128; });
    Require(simd::IsAscii(text) == ascii, "SIMD ASCII detection differs");
#ifdef MULTIPAD4_TEST_HIGHWAY
    simd::CheckHighwayAscii(text, ascii);
#endif
    bool utf8 = text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0) != 0;
    Require(simd::IsValidUtf8(text) == utf8, "SIMD UTF-8 differs from strict Windows validation");
    Require(simd::IsValidUtf8BaselineForTest(text) == utf8, "Baseline UTF-8 differs from strict Windows validation");
    static const bool avx2 = simd::HasAvx2Text();
    if (avx2)
        Require(simd::IsValidUtf8Avx2(text.data(), static_cast<DWORD>(text.size())) == utf8,
                "AVX2 UTF-8 differs from strict Windows validation");
    simd::DetectIndentation(text);
    simd::DetectUtf16(text);
}
void BenchmarkScans()
{
    using Clock = std::chrono::steady_clock;
    using Microseconds = std::chrono::duration<double, std::micro>;
    const auto text = Corpus(128, 1);
    const auto start = Clock::now();
    const bool valid = simd::IsValidUtf8(text);
    const auto first = Microseconds(Clock::now() - start);
    Require(valid, "Initial UTF-8 check failed");
    const auto target = simd::HasAvx2Text() ? "avx2" : "baseline";
    std::cout << "layout,operation,bytes,iterations,us_per_op\n";
    std::cout << target << ",utf8_first,128,1," << first.count() << '\n';
    for (const size_t size : {16, 64, 127, 128, 129, 4096, 1048576, 16777216})
    {
        const auto ascii = Corpus(size, 0);
        const auto mixed = Corpus(size, 1);
        size_t lines = 1;
        for (size_t i = 0; i < ascii.size(); ++i)
        {
            if (ascii[i] == '\r' || (ascii[i] == '\n' && (i == 0 || ascii[i - 1] != '\r')))
            {
                ++lines;
            }
        }
        const size_t repeats = size >= 1048576 ? 8 : 8192;
        const auto measure = [&](const char* layout, const char* name, size_t expected, auto scan)
        {
            size_t result = 0;
            const auto begin = Clock::now();
            for (size_t iteration = 0; iteration < repeats; ++iteration)
            {
                result += scan();
            }
            const auto elapsed = Microseconds(Clock::now() - begin);
            Require(result == expected * repeats, "Scan benchmark result mismatch");
            std::cout << layout << ',' << name << ',' << size << ',' << repeats << ',' << elapsed.count() / repeats
                      << '\n';
        };
        measure("ascii", "ascii", 1,
                [&]
                {
                    return simd::IsAscii(ascii);
                });
        measure("ascii", "eol", lines,
                [&]
                {
                    return simd::AnalyzeLineEndings(ascii).totalLineCount;
                });
        measure("baseline", "utf8", 1,
                [&]
                {
                    return simd::IsValidUtf8BaselineForTest(mixed);
                });
        measure(size >= 128 ? target : "baseline", "utf8_dispatch", 1,
                [&]
                {
                    return simd::IsValidUtf8(mixed);
                });
    }
}

int main(int argc, char** argv)
{
    try {
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark-scans")
        {
            BenchmarkScans();
            return 0;
        }
#ifdef MULTIPAD4_TEST_HIGHWAY
        if (argc == 2 && std::string_view(argv[1]) == "--benchmark-ascii")
        {
            simd::BenchmarkHighwayAscii();
            return 0;
        }
#endif
        Require(argc == 1, "Unexpected arguments. --benchmark-ascii requires MULTIPAD4_TEST_HIGHWAY=ON.");
        constexpr unsigned leaf1 = (1u << 26) | (1u << 27) | (1u << 28) | (1u << 12);
        constexpr unsigned leaf7 = (1u << 3) | (1u << 5) | (1u << 8);
        Require(simd::SupportsAvx2Utf8(leaf1, leaf7, 6), "AVX2 capabilities rejected");
        for (unsigned bit : {12u, 26u, 27u, 28u})
            Require(!simd::SupportsAvx2Utf8(leaf1 & ~(1u << bit), leaf7, 6), "Missing AVX state accepted");
        for (unsigned bit : {3u, 5u, 8u})
            Require(!simd::SupportsAvx2Utf8(leaf1, leaf7 & ~(1u << bit), 6), "Missing AVX2 feature accepted");
        for (ULONGLONG state : {0ull, 2ull, 4ull})
            Require(!simd::SupportsAvx2Utf8(leaf1, leaf7, state), "Missing OS vector state accepted");
        SYSTEM_INFO system{};
        GetSystemInfo(&system);
        const size_t page = system.dwPageSize;
        auto* memory = static_cast<char*>(VirtualAlloc(nullptr, page * 3, MEM_RESERVE, PAGE_NOACCESS));
        Require(memory != nullptr, "Reserve guard pages failed");
        struct Allocation {
            void* p;
            ~Allocation() { VirtualFree(p, 0, MEM_RELEASE); }
        } allocation{memory};
        Require(VirtualAlloc(memory + page, page, MEM_COMMIT, PAGE_READWRITE) != nullptr, "Commit page failed");
        // NOLINTNEXTLINE(bugprone-random-generator-seed): guard-page cases must be reproducible.
        std::mt19937 random(0x12345678);
        Check({});
        for (size_t size = 0; size <= 512; ++size) {
            for (int variant = 0; variant < 6; ++variant) {
                std::string text(size, 'a');
                for (auto& c : text) {
                    auto value = random();
                    if (variant == 0) c = value & 1 ? '\r' : '\n';
                    if (variant == 1) c = static_cast<char>(value);
                    if (variant == 2) c = " \r\n\txyz"[value % 7];
                }
                if (variant == 3 && size)
                {
                    text.back() = '\x80';
                }
                // Both ends abut inaccessible pages in separate runs.
                for (char* target : {memory + page, memory + 2 * page - size}) {
                    std::memcpy(target, text.data(), size);
                    Check(std::string_view(target, size));
                }
            }
        }
        for (const std::string_view sequence : {"\xc2\xa2", "\xdf\xbf", "\xe0\xa0\x80",
                 "\xe4\xb8\xad", "\xed\x9f\xbf", "\xee\x80\x80",
                 "\xf0\x90\x80\x80", "\xf0\x9f\x98\x80", "\xf4\x8f\xbf\xbf",
                 "\xc1\xbf", "\xe0\x9f\xbf", "\xed\xa0\x80",
                 "\xed\xbf\xbf", "\xf0\x8f\xbf\xbf", "\xf4\x90\x80\x80",
                 "\xc0\x80"}) {
            for (size_t offset : {size_t(0), size_t(1), size_t(14), size_t(15), size_t(16), size_t(17), size_t(31), size_t(32), size_t(63), size_t(64), size_t(127), size_t(129)}) {
                for (size_t count = 1; count <= sequence.size(); ++count) {
                    auto text = std::string(offset, 'x');
                    text.append(sequence.substr(0, count));
                    Check(text); text += std::string(130, 'x'); Check(text);
                }
            }
        }
        // Validate UTF-8 crossing the 16 MiB wrapper boundary, including truncation.
        auto large = std::string(16 * 1024 * 1024 - 1, 'x') + "\xf0\x9f\x98\x80";
        Require(simd::IsValidUtf8(large), "Chunk boundary rejected valid UTF-8");
        large.pop_back();
        Require(!simd::IsValidUtf8(large), "Chunk boundary accepted truncated UTF-8");
        // Verify single-character UTF-8 decoding and ASCII/Unicode word classification parity.
        {
            simd::DecodedUtf8Char out{};
            Require(!simd::DecodeUtf8Char({}, out), "DecodeUtf8Char accepted empty input");
            for (const std::string_view seq : {
                     std::string_view("\x00", 1), std::string_view("A"), std::string_view("\x7F"),
                     std::string_view("\xC2\x80"), std::string_view("\xDF\xBF"),
                     std::string_view("\xE0\xA0\x80"), std::string_view("\xE4\xB8\xAD"),
                     std::string_view("\xED\x9F\xBF"), std::string_view("\xEE\x80\x80"),
                     std::string_view("\xF0\x90\x80\x80"), std::string_view("\xF0\x9F\x98\x80"),
                     std::string_view("\xF4\x8F\xBF\xBF")}) {
                wchar_t expected[2]{};
                const int units = seq.size() == 1 && seq[0] == '\0'
                                      ? (expected[0] = L'\0', 1)
                                      : MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, seq.data(),
                                                            static_cast<int>(seq.size()), expected, 2);
                Require(units > 0 && simd::DecodeUtf8Char(seq, out) && out.unitCount == static_cast<unsigned>(units) &&
                            out.byteCount == seq.size() &&
                            std::equal(expected, expected + units, out.units),
                        "DecodeUtf8Char valid sequence differed from Windows");
                for (size_t cut = 1; cut < seq.size(); ++cut)
                    Require(!simd::DecodeUtf8Char(seq.substr(0, cut), out), "DecodeUtf8Char accepted truncated UTF-8");
            }
            for (const std::string_view invalid : {
                     std::string_view("\x80"), std::string_view("\xBF"), std::string_view("\xC0\x80"),
                     std::string_view("\xC1\xBF"), std::string_view("\xE0\x9F\xBF"),
                     std::string_view("\xED\xA0\x80"), std::string_view("\xED\xBF\xBF"),
                     std::string_view("\xF0\x8F\xBF\xBF"), std::string_view("\xF4\x90\x80\x80"),
                     std::string_view("\xF5\x80\x80\x80"), std::string_view("\xC2\x41")}) {
                Require(!simd::DecodeUtf8Char(invalid, out), "DecodeUtf8Char accepted invalid UTF-8");
            }
            for (unsigned c = 0; c < 128; ++c) {
                wchar_t wc = static_cast<wchar_t>(c);
                WORD type = 0;
                const bool expected =
                    wc == L'_' || (GetStringTypeW(CT_CTYPE1, &wc, 1, &type) != FALSE && (type & (C1_ALPHA | C1_DIGIT)) != 0);
                Require(simd::IsAsciiWordChar(static_cast<unsigned char>(c)) == expected,
                        "IsAsciiWordChar differed from GetStringTypeW");
                Require(simd::IsWordCodeUnit(wc) == expected, "IsWordCodeUnit ASCII differed");
            }
            for (wchar_t wc : {L'é', L'α', L'中', L'0', L'_', L' ', L'。', L'\u3000'}) {
                WORD type = 0;
                const bool expected =
                    wc == L'_' || (GetStringTypeW(CT_CTYPE1, &wc, 1, &type) != FALSE && (type & (C1_ALPHA | C1_DIGIT)) != 0);
                Require(simd::IsWordCodeUnit(wc) == expected, "IsWordCodeUnit Unicode differed");
            }
        }
        Require(simd::DetectIndentation("a\r  b\r    c\r  d\r") == 2, "CR indentation detection failed");
        Require(simd::DetectIndentation("a\n\tb\n\tc\n") == 9, "Tab indentation detection failed");
        Require(simd::DetectUtf16(std::string("a\0b\0c\0", 6)) == 1, "UTF16 LE detection failed");
        Require(simd::DetectUtf16(std::string("\0a\0b\0c", 6)) == 2, "UTF16 BE detection failed");
        Require(simd::NarrowAsciiTag(L"input") == "input", "SIMD tag conversion failed");
        for (size_t size = 0; size < 65; ++size) Require(simd::NarrowAsciiTag(std::wstring(size, L'z')) == std::string(size, 'z'), "Tag vector boundary failed");
        auto checkContrast = [](COLORREF a, COLORREF b) {
            int r1 = GetRValue(a), g1 = GetGValue(a), b1 = GetBValue(a);
            int r2 = GetRValue(b), g2 = GetGValue(b), b2 = GetBValue(b);
            bool expected = abs(3 * r1 + 5 * g1 + b1 - 3 * r2 - 6 * g2 - b2) >= 400 ||
                            abs(r1 - r2) + abs(g1 - g2) + abs(b1 - b2) >= 400;
            Require(simd::VerifyContrast(a, b) == expected, "Color contrast differs");
        };
        checkContrast(RGB(0, 0, 0), RGB(0, 0, 0));
        checkContrast(RGB(255, 255, 255), RGB(0, 0, 0));
        checkContrast(RGB(133, 0, 0), RGB(0, 0, 0)); // 3*133 = 399
        checkContrast(RGB(134, 0, 0), RGB(0, 0, 0)); // 3*134 = 402
        checkContrast(RGB(0, 80, 0), RGB(0, 0, 0));  // 5*80 = 400
        checkContrast(RGB(200, 200, 0), RGB(0, 0, 0)); // |r|+|g|=400
        checkContrast(RGB(200, 199, 0), RGB(0, 0, 0));
        for (unsigned i = 0; i < 1000; ++i) {
            checkContrast(random() & 0xffffff, random() & 0xffffff);
        }
        for (int height : {1, 2, 3}) {
            for (int width = 1; width <= 17; ++width) {
                BITMAPINFO info{}; info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = width; info.bmiHeader.biHeight = height;
                info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
                void* pixels = nullptr;
                auto bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
                Require(bitmap != nullptr, "Create test DIB failed");
                struct Bitmap { HBITMAP p; ~Bitmap() { DeleteObject(p); } } owner{bitmap};
                const size_t total = static_cast<size_t>(width) * height;
                for (int a = 0; a <= 255; a += (width <= 5 && height == 1 ? 1 : 51)) {
                    const BYTE alpha = static_cast<BYTE>(a);
                    auto* data = static_cast<RGBQUAD*>(pixels);
                    for (size_t i = 0; i < total; ++i) {
                        data[i] = {static_cast<BYTE>((37 + i * 13) & 0xff), static_cast<BYTE>((139 + i * 7) & 0xff),
                                   static_cast<BYTE>((241 + i * 5) & 0xff), 77};
                    }
                    Require(simd::BitmapAlphaBlend(bitmap, RGB(11, 22, 33), alpha), "Blend rejected DIB");
                    for (size_t i = 0; i < total; ++i) {
                        const BYTE b = static_cast<BYTE>((37 + i * 13) & 0xff);
                        const BYTE g = static_cast<BYTE>((139 + i * 7) & 0xff);
                        const BYTE r = static_cast<BYTE>((241 + i * 5) & 0xff);
                        Require(data[i].rgbBlue == (b * alpha + 33 * (255 - alpha)) / 255 &&
                                data[i].rgbGreen == (g * alpha + 22 * (255 - alpha)) / 255 &&
                                data[i].rgbRed == (r * alpha + 11 * (255 - alpha)) / 255 &&
                                data[i].rgbReserved == 77, "Bitmap blend/tail differs");
                    }
                    for (size_t i = 0; i < total; ++i) {
                        data[i] = {static_cast<BYTE>((37 + i * 13) & 0xff), static_cast<BYTE>((139 + i * 7) & 0xff),
                                   static_cast<BYTE>((241 + i * 5) & 0xff), alpha};
                    }
                    Require(simd::BitmapMergeAlpha(bitmap, RGB(11, 22, 33)), "Merge rejected DIB");
                    for (size_t i = 0; i < total; ++i) {
                        const BYTE b = static_cast<BYTE>((37 + i * 13) & 0xff);
                        const BYTE g = static_cast<BYTE>((139 + i * 7) & 0xff);
                        const BYTE r = static_cast<BYTE>((241 + i * 5) & 0xff);
                        Require(data[i].rgbBlue == (b * alpha + 33 * (255 - alpha)) / 255 &&
                                data[i].rgbGreen == (g * alpha + 22 * (255 - alpha)) / 255 &&
                                data[i].rgbRed == (r * alpha + 11 * (255 - alpha)) / 255 &&
                                data[i].rgbReserved == 255, "Bitmap merge/tail differs");
                    }
                }
            }
        }
        // Verify segmented AnalyzeLineEndings, DetectIndentation, and MeasureUtf8 across all split points and guard pages.
        for (const std::string_view corpus : {
                 std::string_view(""),
                 std::string_view("\r\n"),
                 std::string_view("a\r\nb\rc\n\r\nd\r\n"),
                 std::string_view("\r\n\r\n\r\n"),
                 std::string_view("a\r  b\r    c\r  d\r"),
                 std::string_view("  \r\n    /**\r\n     * doc\r\n     */\r\n"),
                 std::string_view("\t\ta\n\t\tb\n"),
                 std::string_view("        "),
                 std::string_view("    single_line_no_eol"),
                 std::string_view("a\t中😀\tb\r\nc\t𠮷\t"),
             }) {
            for (size_t split = 0; split <= corpus.size(); ++split) {
                const auto a = corpus.substr(0, split);
                const auto b = corpus.substr(split);
                char* pA = memory + 2 * page - a.size();
                if (!a.empty()) std::memcpy(pA, a.data(), a.size());
                const std::string_view first(a.empty() ? "" : pA, a.size());
                std::string scratch(b);
                const std::string_view second(scratch);
                for (int preferred = 0; preferred < 3; ++preferred) {
                    const auto expected = simd::AnalyzeLineEndings(corpus, preferred);
                    const auto actual = simd::AnalyzeLineEndings(first, second, preferred);
                    Require(std::equal(std::begin(expected.linesCount), std::end(expected.linesCount), actual.linesCount) &&
                                actual.iEOLMode == expected.iEOLMode &&
                                actual.bInconsistent == expected.bInconsistent &&
                                actual.totalLineCount == expected.totalLineCount,
                            "Segmented AnalyzeLineEndings differed at seam");
                }
                Require(simd::DetectIndentation(first, second) == simd::DetectIndentation(corpus),
                        "Segmented DetectIndentation differed at seam");
                const auto expectedM = simd::MeasureUtf8(corpus, 3, 5);
                const auto m1 = simd::MeasureUtf8(first, 3, 5);
                const auto m2 = simd::MeasureUtf8(second, m1.column, 5);
                Require(m1.characters + m2.characters == expectedM.characters && m2.column == expectedM.column,
                        "Segmented MeasureUtf8 differed at seam");
                // Also test second abutting guard page with first in separate storage.
                char* pB = memory + 2 * page - b.size();
                if (!b.empty()) std::memcpy(pB, b.data(), b.size());
                const std::string_view firstCopy(a);
                const std::string_view secondGuard(b.empty() ? "" : pB, b.size());
                const auto actualGuard = simd::AnalyzeLineEndings(firstCopy, secondGuard, 0);
                const auto expectedGuard = simd::AnalyzeLineEndings(corpus, 0);
                Require(std::equal(std::begin(expectedGuard.linesCount), std::end(expectedGuard.linesCount),
                                   actualGuard.linesCount) &&
                            actualGuard.iEOLMode == expectedGuard.iEOLMode,
                        "Segmented AnalyzeLineEndings differed at guard page");
                Require(simd::DetectIndentation(firstCopy, secondGuard) == simd::DetectIndentation(corpus),
                        "Segmented DetectIndentation differed at guard page");
            }
        }
        std::cout << "SIMD guard-page, encoding, newline, indentation, graphics checks passed\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
