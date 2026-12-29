// Adapted from notepad4 Edit.cpp / EditEncoding.cpp (see THIRD_PARTY.md).
// This file contains code from Notepad4; see 3rdparty/notepad4/License.txt.
// https://github.com/zwegner/faster-utf8-validator
// faster-utf8-validator
// Copyright (c) 2019 Zach Wegner
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "SimdText.h"
#include "SimdUtf8.h"
#include "highway/Storage.h"
#include <algorithm>
#include <bit>
#include <cstring>
#include <cstdlib>
#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "highway/Text.cpp"
#include "hwy/foreach_target.h"
#include "hwy/highway.h"

HWY_BEFORE_NAMESPACE();
namespace simd::HWY_NAMESPACE
{
namespace hn = hwy::HWY_NAMESPACE;

template <typename D> HWY_INLINE uint64_t Bits(D d, hn::MFromD<D> m)
{
    uint64_t bits = 0;
    hn::StoreMaskBits(d, m, reinterpret_cast<uint8_t*>(&bits));
    return bits;
}

using Bytes = hn::ScalableTag<uint8_t>;
constexpr size_t width = hn::MaxLanes(Bytes{});

// Pack whole vectors into the same 64-bit masks on x86-64 and NEON targets.
struct Breaks
{
    uint64_t cr{}, lf{};
};
HWY_INLINE Breaks Newlines(const uint8_t* p)
{
    const Bytes d;
    Breaks masks;
    for (size_t i = 0; i < 64; i += width)
    {
        const auto v = hn::LoadU(d, p + i);
        masks.cr |= Bits(d, hn::Eq(v, hn::Set(d, '\r'))) << i;
        masks.lf |= Bits(d, hn::Eq(v, hn::Set(d, '\n'))) << i;
    }
    return masks;
}

void CountBreaks(const uint8_t* p, size_t n, LineEndings& result)
{
    size_t cr = 0, lf = 0, pairs = 0;
    uint64_t last = 0;
    while (n >= 64)
    {
        const auto masks = Newlines(p);
        cr += std::popcount(masks.cr);
        lf += std::popcount(masks.lf);
        pairs += std::popcount(masks.lf & ((masks.cr << 1) | last));
        last = masks.cr >> 63;
        n -= 64;
        p += 64;
    }
    if (n)
    {
        uint8_t tail[64]{};
        std::memcpy(tail, p, n);
        const auto masks = Newlines(tail);
        cr += std::popcount(masks.cr);
        lf += std::popcount(masks.lf);
        pairs += std::popcount(masks.lf & ((masks.cr << 1) | last));
    }
    result.linesCount[0] = pairs;
    result.linesCount[1] = cr - pairs;
    result.linesCount[2] = lf - pairs;
}

// Default line ends only. Keep the last byte for Scintilla's join logic.
size_t ScanLines(const char*& p, const char* end, const char* begin, ptrdiff_t position, ptrdiff_t* out,
                 size_t capacity)
{
    size_t count = 0;
    while (end - p >= 64 && capacity - count >= 64)
    {
        const auto masks = Newlines(reinterpret_cast<const uint8_t*>(p));
        // Mark the last byte of each terminator. Carry a split CRLF into the next block.
        const auto next = uint64_t{(masks.cr >> 63) && p[64] == '\n'} << 63;
        auto ends = masks.lf | (masks.cr & ~((masks.lf >> 1) | next));
        const auto base = position + (p - begin) + 1;
        while (ends)
        {
            out[count++] = base + std::countr_zero(ends);
            ends &= ends - 1;
        }
        p += 64;
    }
    if (end - p < 64)
    {
        while (p < end && count < capacity)
        {
            const auto c = *p++;
            if (c == '\r' || c == '\n')
            {
                if (c == '\r' && *p == '\n')
                {
                    ++p;
                }
                out[count++] = position + (p - begin);
            }
        }
    }
    return count;
}

// A null depth asks for one candidate so Document can check styles and DBCS boundaries.
template <bool forward> size_t FindBrace(const char* text, size_t n, uint8_t brace, uint8_t seek, ptrdiff_t* depth)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text);
    size_t remaining = n;
    ptrdiff_t level = depth ? *depth : 0;
    while (remaining)
    {
        const auto count = (std::min)(remaining, width);
        const auto base = forward ? n - remaining : remaining - count;
        const auto v = hn::LoadN(d, p + base, count);
        const auto opens = Bits(d, hn::Eq(v, hn::Set(d, brace)));
        const auto closes = Bits(d, hn::Eq(v, hn::Set(d, seek)));
        auto mask = opens | closes;
        if (mask)
        {
            // With two pairs, an opener first and a closer last leave only ()() or (()).
            const int closeCount = std::popcount(closes);
            const bool lowOpen = (opens & (closes - 1)) != 0;
            const bool highOpen = opens > closes;
            const bool nested =
                (forward ? lowOpen : highOpen) &&
                (closeCount == 1 || (closeCount == 2 && std::popcount(opens) == 2 && (forward ? !highOpen : !lowOpen)));
            if (depth && (level > closeCount || nested))
            {
                level += std::popcount(opens) - closeCount;
            }
            else
            {
                while (mask)
                {
                    const auto bit = forward ? std::countr_zero(mask) : 63 - std::countl_zero(mask);
                    const auto flag = uint64_t{1} << bit;
                    level += (opens & flag) ? 1 : -1;
                    if (!depth || !level)
                    {
                        return base + bit;
                    }
                    mask ^= flag;
                }
            }
        }
        remaining -= count;
    }
    if (depth)
    {
        *depth = level;
    }
    return n;
}

template <typename D> HWY_INLINE size_t LinkTail(D d, const uint8_t* p, size_t n)
{
    // Any overlap with a previous vector is already known to contain no matching pair.
    const auto start = n - hn::Lanes(d);
    const auto bytes = hn::LoadU(d, p + start);
    const auto colon = Bits(d, hn::Eq(bytes, hn::Set(d, ':')));
    const auto slash = Bits(d, hn::Eq(bytes, hn::Set(d, '/')));
    const auto w = Bits(d, hn::Eq(bytes, hn::Set(d, 'w')));
    const auto pairs = (colon & (slash >> 1)) | (w & (w >> 1));
    return pairs ? start + std::countr_zero(pairs) : n - 1;
}

size_t SkipToLink(const char* text, size_t n)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text);
    size_t i = 0;
    while (n - i > width)
    {
        const auto a = hn::LoadU(d, p + i);
        const auto b = hn::LoadU(d, p + i + 1);
        const auto url = hn::And(hn::Eq(a, hn::Set(d, ':')), hn::Eq(b, hn::Set(d, '/')));
        const auto www = hn::And(hn::Eq(a, hn::Set(d, 'w')), hn::Eq(b, hn::Set(d, 'w')));
        const auto index = hn::FindFirstTrue(d, hn::Or(url, www));
        if (index >= 0)
        {
            return i + static_cast<size_t>(index);
        }
        i += width;
    }
    // Leave the last byte for Scintilla's cross-segment lookahead.
    if (n >= width)
    {
        return n - i == 1 ? i : LinkTail(d, p, n);
    }
    const hn::FixedTag<uint8_t, 16> block;
    while (n - i > 16)
    {
        const auto candidate = LinkTail(block, p + i, 16);
        if (candidate != 15)
        {
            return i + candidate;
        }
        i += 15;
    }
    return LinkTail(block, p, n);
}

#include "highway/FileScans.inc"
const Scanners& ScannersForTarget()
{
    static constexpr Scanners scans{ScanLines, FindBrace<true>, FindBrace<false>, LinkScan{SkipToLink}, Candidate};
    return scans;
}

size_t Words(const char* text, size_t n)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text);
    size_t count = 0;
    uint64_t previous = 0;
    while (n)
    {
        const auto length = (std::min)(n, width);
        const auto word = Bits(d, hn::Gt(hn::LoadN(d, p, length), hn::Set(d, ' ')));
        count += std::popcount(word & ~((word << 1) | previous));
        previous = word >> (width - 1);
        n -= length;
        p += length;
    }
    return count;
}

void Positions(double* out, size_t n, double advance)
{
    const hn::ScalableTag<double> d;
    auto index = hn::Iota(d, 1.);
    const auto factor = hn::Set(d, advance);
    const size_t lanes = hn::Lanes(d);
    while (n >= lanes)
    {
        hn::StoreU(hn::Mul(index, factor), d, out);
        index = hn::Add(index, hn::Set(d, static_cast<double>(lanes)));
        n -= lanes;
        out += lanes;
    }
    if (n)
    {
        hn::StoreN(hn::Mul(index, factor), d, out, n);
    }
}

void FoldingMap(uint16_t* values, size_t n)
{
    const hn::ScalableTag<uint16_t> d;
    const size_t lanes = hn::Lanes(d);
    auto value = hn::Iota(d, static_cast<uint16_t>(0x8000));
    while (n >= lanes)
    {
        hn::StoreU(hn::Or(hn::ShiftLeft<8>(value), hn::ShiftRight<8>(value)), d, values);
        value = hn::Add(value, hn::Set(d, static_cast<uint16_t>(lanes)));
        values += lanes;
        n -= lanes;
    }
    if (n)
    {
        hn::StoreN(hn::Or(hn::ShiftLeft<8>(value), hn::ShiftRight<8>(value)), d, values, n);
    }
}

bool ScanAscii(const uint8_t* p, size_t n)
{
    const Bytes d;
    const auto high = hn::Set(d, 128);
    while (n >= 4 * width)
    {
        const auto a = hn::Or(hn::LoadU(d, p), hn::LoadU(d, p + width));
        const auto b = hn::Or(hn::LoadU(d, p + 2 * width), hn::LoadU(d, p + 3 * width));
        if (!hn::AllFalse(d, hn::TestBit(hn::Or(a, b), high)))
        {
            return false;
        }
        n -= 4 * width;
        p += 4 * width;
    }
    while (n >= width)
    {
        if (!hn::AllFalse(d, hn::TestBit(hn::LoadU(d, p), high)))
        {
            return false;
        }
        n -= width;
        p += width;
    }
    return !n || hn::AllFalse(d, hn::TestBit(hn::LoadN(d, p, n), high));
}

// Wegner's three-nibble error test. Carry up to three required continuations across vectors.
HWY_INLINE bool Validate(hn::Vec<Bytes> bytes, hn::Vec<Bytes> prev, uint64_t& carry)
{
    const Bytes d;
    const auto high = Bits(d, hn::TestBit(bytes, hn::Set(d, 128)));
    if (!high)
    {
        return !carry;
    }
    const auto leads = Bits(d, hn::Gt(bytes, hn::Set(d, 0xbf)));
    const auto three = Bits(d, hn::Gt(bytes, hn::Set(d, 0xdf)));
    const auto four = Bits(d, hn::Gt(bytes, hn::Set(d, 0xef)));
    const uint64_t required = carry | (leads << 1) | (three << 2) | (four << 3);
    if ((required & (UINT64_MAX >> (64 - width))) != (high ^ leads))
    {
        return false;
    }
    // At full width the high bits have already shifted out of required.
    carry = width == 64 ? (leads >> 63) | (three >> 62) | (four >> 61) : required >> (width % 64);
    static constexpr uint8_t first[] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 6, 0x38};
    static constexpr uint8_t second[] = {0x0B, 1,    0,    0,    0x10, 0x20, 0x20, 0x20,
                                         0x20, 0x20, 0x20, 0x20, 0x20, 0x24, 0x20, 0x20};
    static constexpr uint8_t third[] = {0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29,
                                        0x2B, 0x33, 0x35, 0x35, 0x31, 0x31, 0x31, 0x31};
    const auto a = hn::TableLookupBytes(hn::LoadDup128(d, first), hn::ShiftRight<4>(prev));
    const auto b = hn::TableLookupBytes(hn::LoadDup128(d, second), hn::And(prev, hn::Set(d, 15)));
    const auto c = hn::TableLookupBytes(hn::LoadDup128(d, third), hn::ShiftRight<4>(bytes));
    return hn::AllTrue(d, hn::Eq(hn::And(hn::And(a, b), c), hn::Zero(d)));
}

bool ScanUtf8(const uint8_t* p, size_t n)
{
    const Bytes d;
    constexpr size_t block = width;
    uint64_t carry = 0;
    if (!n)
    {
        return true;
    }
    const auto start = hn::LoadN(d, p, (std::min)(n, block));
    if (!Validate(start, hn::Slide1Up(d, start), carry))
    {
        return false;
    }
    if (n <= block)
    {
        return !carry;
    }
    p += block;
    n -= block;
    while (n >= block)
    {
        if (!Validate(hn::LoadU(d, p), hn::LoadU(d, p - 1), carry))
        {
            return false;
        }
        p += block;
        n -= block;
    }
    if (n && !Validate(hn::LoadN(d, p, n), hn::LoadN(d, p - 1, n + 1), carry))
    {
        return false;
    }
    return !carry;
}

Utf8Metrics Metrics(std::string_view text, size_t column, size_t tabWidth)
{
    Utf8Metrics result{0, column};
    const Bytes d;
    if (!tabWidth)
    {
        result.characters = text.size();
        const auto* p = reinterpret_cast<const uint8_t*>(text.data());
        size_t remaining = text.size();
        while (remaining >= width)
        {
            const auto bytes = hn::LoadU(d, p);
            result.characters -= hn::CountTrue(d, hn::Eq(hn::And(bytes, hn::Set(d, 0xc0)), hn::Set(d, 0x80)));
            p += width;
            remaining -= width;
        }
        if (remaining)
        {
            const auto bytes = hn::LoadN(d, p, remaining);
            result.characters -= hn::CountTrue(d, hn::Eq(hn::And(bytes, hn::Set(d, 0xc0)), hn::Set(d, 0x80)));
        }
        return result;
    }
    while (!text.empty())
    {
        const auto count = (std::min)(text.size(), width);
        const auto bytes = hn::LoadN(d, reinterpret_cast<const uint8_t*>(text.data()), count);
        const auto leading =
            (UINT64_MAX >> (64 - count)) & Bits(d, hn::Ne(hn::And(bytes, hn::Set(d, 0xc0)), hn::Set(d, 0x80)));
        result.characters += std::popcount(leading);
        auto tabs = Bits(d, hn::Eq(bytes, hn::Set(d, '\t')));
        const auto breaks = hn::Or(hn::Eq(bytes, hn::Set(d, '\r')), hn::Eq(bytes, hn::Set(d, '\n')));
        auto columns = leading & ~(tabs | Bits(d, breaks));
        while (tabs)
        {
            const auto beforeTab = (uint64_t{1} << std::countr_zero(tabs)) - 1;
            result.column += std::popcount(columns & beforeTab);
            result.column += tabWidth - result.column % tabWidth;
            columns &= ~beforeTab;
            tabs &= tabs - 1;
        }
        result.column += std::popcount(columns);
        text.remove_prefix(count);
    }
    return result;
}

int ScanUtf16(const uint8_t* p, size_t n)
{
    const Bytes d;
    size_t even = 0, odd = 0;
    uint64_t nonLatin = 0;
    constexpr uint64_t evenBits = 0x5555555555555555ULL;
    while (n)
    {
        const size_t count = (std::min)(n, width);
        const auto bytes = hn::LoadN(d, p, count);
        const auto zeros = Bits(d, hn::Eq(bytes, hn::Zero(d))) & (UINT64_MAX >> (64 - count));
        even += std::popcount(zeros & evenBits);
        odd += std::popcount(zeros & ~evenBits);
        nonLatin |= Bits(d, hn::Gt(bytes, hn::Set(d, 7)));
        p += count;
        n -= count;
    }
    if (odd > 2 && odd > even * 4)
    {
        return 1;
    }
    if (even > 2 && even > odd * 4)
    {
        return 2;
    }
    if (!(nonLatin & ~evenBits))
    {
        return 1;
    }
    return (nonLatin & evenBits) ? 0 : 2;
}
struct IndentationScanner
{
    // line count for ambiguous lines, line indented by 1 to 8 spaces, line starts with tab.
    uint32_t indentLineCount[10]{};
    int prevIndentCount = 0;
    int prevTabWidth = 0;

    void RecordSpaces(int indentCount) noexcept
    {
        if (indentCount == 0)
        {
            return;
        }
        if (indentCount != prevIndentCount)
        {
            const int delta = abs(indentCount - prevIndentCount);
            prevIndentCount = indentCount;
            // TODO: fix other (e.g. function argument) alignment spaces.
            if (delta <= 8)
            {
                prevTabWidth = (std::min)(delta, indentCount);
            }
            else
            {
                prevTabWidth = 0;
            }
        }
        ++indentLineCount[prevTabWidth];
    }

    void RecordLine(const uint8_t* ptr, const uint8_t* end) noexcept
    {
        switch (*ptr)
        {
        case '\t':
            ++indentLineCount[9];
            break;
        case ' ':
        {
            const auto* start = ptr;
            while (ptr < end && *ptr == ' ')
            {
                ++ptr;
            }
            int spaces = static_cast<int>(ptr - start);
            if ((spaces & 1) && ptr < end && *ptr == '*')
            {
                --spaces;
            }
            RecordSpaces(spaces);
            break;
        }
        case '\r':
        case '\n':
            break;
        default:
            prevIndentCount = 0;
        }
    }
    void Scan(std::string_view text) noexcept
    {
        if (text.empty())
        {
            return;
        }
        const auto* p = reinterpret_cast<const uint8_t*>(text.data());
        const auto* end = p + text.size();
        RecordLine(p, end);
        const Bytes d;
        while (p < end - 1)
        {
            const auto count = (std::min)(static_cast<size_t>(end - 1 - p), width);
            const auto bytes = hn::LoadN(d, p, count);
            auto breaks = Bits(d, hn::Or(hn::Eq(bytes, hn::Set(d, '\r')), hn::Eq(bytes, hn::Set(d, '\n'))));
            while (breaks)
            {
                RecordLine(p + std::countr_zero(breaks) + 1, end);
                breaks &= breaks - 1;
            }
            p += count;
        }
    }
    int Result() const noexcept
    {
        return static_cast<int>(std::max_element(std::begin(indentLineCount), std::end(indentLineCount)) -
                                std::begin(indentLineCount));
    }
};
int Indent(std::string_view first, std::string_view second)
{
    constexpr size_t MaxScan = 1 * 1024 * 1024;
    first = first.substr(0, (std::min)(first.size(), MaxScan));
    second = second.substr(0, (std::min)(second.size(), MaxScan - first.size()));
    IndentationScanner scanner;
    if (second.empty())
    {
        scanner.Scan(first);
        return scanner.Result();
    }
    if (first.empty())
    {
        scanner.Scan(second);
        return scanner.Result();
    }

    if (first.back() == '\r' || first.back() == '\n')
    {
        scanner.Scan(first);
        scanner.Scan(second);
        return scanner.Result();
    }

    const size_t lastEol = first.find_last_of("\r\n");
    const size_t tailStart = lastEol == std::string_view::npos ? 0 : lastEol + 1;
    scanner.Scan(first.substr(0, tailStart));

    const std::string_view firstTail = first.substr(tailStart);
    const size_t nextEol = second.find_first_of("\r\n");
    if (firstTail.find_first_not_of(' ') == std::string_view::npos)
    {
        size_t secondSpaces = 0;
        while (secondSpaces < second.size() && second[secondSpaces] == ' ')
        {
            ++secondSpaces;
        }
        int indentCount = static_cast<int>(firstTail.size() + secondSpaces);
        if ((indentCount & 1) != 0 && secondSpaces < second.size() && second[secondSpaces] == '*')
        {
            --indentCount;
        }
        scanner.RecordSpaces(indentCount);
    }
    else
    {
        scanner.Scan(firstTail);
    }

    if (nextEol != std::string_view::npos)
    {
        scanner.Scan(second.substr(nextEol + 1));
    }
    return scanner.Result();
}

#include "highway/Pixels.inc"
} // namespace simd::HWY_NAMESPACE
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
#include "highway/Ascii.h"
namespace simd
{

HWY_EXPORT(LeadingWhitespace);
HWY_EXPORT(Lowercase);
HWY_EXPORT(Units);
HWY_EXPORT(Swap);
HWY_EXPORT(BuildIndex);
size_t IndentationBytes(std::string_view text) noexcept
{
    return HWY_DYNAMIC_DISPATCH(LeadingWhitespace)(text);
}
void FoldAscii(char* text, size_t n) noexcept
{
    HWY_DYNAMIC_DISPATCH(Lowercase)(text, n);
}
size_t CountUtf16CodeUnits(std::string_view text) noexcept
{
    return HWY_DYNAMIC_DISPATCH(Units)(text);
}
void SwapUtf16(Utf16Unit* words, size_t count) noexcept
{
    HWY_DYNAMIC_DISPATCH(Swap)(words, count);
}
void IndexLines(std::string_view text, unsigned unitWidth, bool little, std::vector<uint32_t>& ends)
{
    HWY_DYNAMIC_DISPATCH(BuildIndex)(text, unitWidth, little, ends);
}
HWY_EXPORT(Convert);
HWY_EXPORT(Blend);
HWY_EXPORT(Narrow);
void Premultiply(uint8_t* dst, const uint8_t* src, size_t count) noexcept
{
    HWY_DYNAMIC_DISPATCH(Convert)(dst, src, count);
}
void BlendBitmap(uint8_t* dst, size_t count, uint32_t bg, uint8_t alpha, bool merge) noexcept
{
    HWY_DYNAMIC_DISPATCH(Blend)(dst, count, bg, alpha, merge);
}
void NarrowTag(const Utf16Unit* text, size_t n, char* dst) noexcept
{
    HWY_DYNAMIC_DISPATCH(Narrow)(text, n, dst);
}
bool CheckContrast(uint32_t first, uint32_t second) noexcept
{
    return HWY_STATIC_DISPATCH(Contrast)(first, second);
}
HWY_EXPORT(ScannersForTarget);
HWY_EXPORT(Words);
HWY_EXPORT(Positions);
HWY_EXPORT(FoldingMap);
const Scanners& GetScanners() noexcept
{
    return HWY_DYNAMIC_DISPATCH(ScannersForTarget)();
}
size_t WordCount(const char* text, size_t n) noexcept
{
    if (n >= 16 && n < 32)
    {
        namespace hn = hwy::HWY_NAMESPACE;
        const hn::FixedTag<uint8_t, 16> d;
        const auto* p = reinterpret_cast<const uint8_t*>(text);
        const auto mask = [&](const uint8_t* bytes)
        {
            return HWY_STATIC_DISPATCH(Bits)(d, hn::Gt(hn::LoadU(d, bytes), hn::Set(d, ' ')));
        };
        // Merge the overlapping masks before counting starts across the seam.
        auto word = mask(p);
        if (n > 16)
        {
            word |= mask(p + n - 16) << (n - 16);
        }
        return std::popcount(word & ~(word << 1));
    }
    return HWY_DYNAMIC_DISPATCH(Words)(text, n);
}
void detail::LongPositions(double* positions, size_t n, double advance) noexcept
{
    HWY_DYNAMIC_DISPATCH(Positions)(positions, n, advance);
}
void InitFoldingMap(uint16_t* values, size_t n) noexcept
{
    HWY_DYNAMIC_DISPATCH(FoldingMap)(values, n);
}

HWY_EXPORT(CountBreaks);
HWY_EXPORT(ScanAscii);
HWY_EXPORT(ScanUtf8);
HWY_EXPORT(ScanUtf16);
HWY_EXPORT(Metrics);
HWY_EXPORT(Indent);

// Keep the target selection and its stack frame off the short-input path.
HWY_NOINLINE bool detail::LongAscii(const uint8_t* p, size_t n) noexcept
{
    return HWY_DYNAMIC_DISPATCH(ScanAscii)(p, n);
}
bool IsAscii(std::string_view text) noexcept
{
    return LayoutAscii(text);
}
bool IsValidUtf8(std::string_view text) noexcept
{
    return HWY_DYNAMIC_DISPATCH(ScanUtf8)(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}
bool IsValidUtf8BaselineForTest(std::string_view text) noexcept
{
    return HWY_STATIC_DISPATCH(ScanUtf8)(reinterpret_cast<const uint8_t*>(text.data()), text.size());
}
Utf8Metrics MeasureUtf8(std::string_view text, size_t column, size_t tabWidth) noexcept
{
    return HWY_DYNAMIC_DISPATCH(Metrics)(text, column, tabWidth);
}
int DetectUtf16(std::string_view text) noexcept
{
    if (text.size() < 2 || text.size() % 2)
    {
        return 0;
    }
    return HWY_DYNAMIC_DISPATCH(ScanUtf16)(reinterpret_cast<const uint8_t*>(text.data()),
                                           (std::min<size_t>)(text.size(), 4096));
}
int DetectIndentation(std::string_view first, std::string_view second) noexcept
{
    return HWY_DYNAMIC_DISPATCH(Indent)(first, second);
}
int DetectIndentation(std::string_view text) noexcept
{
    return DetectIndentation(text, {});
}
LineEndings AnalyzeLineEndings(std::string_view text, int preferred) noexcept
{
    return AnalyzeLineEndings(text, {}, preferred);
}
LineEndings AnalyzeLineEndings(std::string_view first, std::string_view second, int preferred) noexcept
{
    constexpr int SC_EOL_CRLF = 0, SC_EOL_CR = 1, SC_EOL_LF = 2;
    const int fallbackMode = preferred >= 0 && preferred <= 2 ? preferred : 0;
    LineEndings result;
    HWY_DYNAMIC_DISPATCH(CountBreaks)(reinterpret_cast<const uint8_t*>(first.data()), first.size(), result);
    if (!second.empty())
    {
        LineEndings b;
        HWY_DYNAMIC_DISPATCH(CountBreaks)(reinterpret_cast<const uint8_t*>(second.data()), second.size(), b);
        for (int i = 0; i < 3; ++i)
        {
            result.linesCount[i] += b.linesCount[i];
        }
        if (!first.empty() && first.back() == '\r' && second.front() == '\n')
        {
            --result.linesCount[SC_EOL_CR];
            --result.linesCount[SC_EOL_LF];
            ++result.linesCount[SC_EOL_CRLF];
        }
    }
    const size_t linesMax = (std::max)((std::max)(result.linesCount[SC_EOL_CRLF], result.linesCount[SC_EOL_CR]),
                                       result.linesCount[SC_EOL_LF]);
    int mode = fallbackMode;
    if (linesMax != result.linesCount[mode])
    {
        if (linesMax == result.linesCount[SC_EOL_CRLF])
        {
            mode = SC_EOL_CRLF;
        }
        else if (linesMax == result.linesCount[SC_EOL_LF])
        {
            mode = SC_EOL_LF;
        }
        else
        {
            mode = SC_EOL_CR;
        }
    }
    result.iEOLMode = mode;
    result.bInconsistent =
        ((!!result.linesCount[SC_EOL_CRLF]) + (!!result.linesCount[SC_EOL_CR]) + (!!result.linesCount[SC_EOL_LF])) > 1;
    result.totalLineCount =
        result.linesCount[SC_EOL_CRLF] + result.linesCount[SC_EOL_CR] + result.linesCount[SC_EOL_LF] + 1;
    return result;
}
} // namespace simd
#endif
