#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <type_traits>
#include <vector>
namespace simd
{
// Windows callers pass wchar_t buffers. Darwin wchar_t holds 32 bits.
using Utf16Unit = std::conditional_t<sizeof(wchar_t) == 2, wchar_t, char16_t>;
static_assert(sizeof(Utf16Unit) == 2);
// Reserve the last readable byte for CRLF lookahead. Capacity must cover a full 64-byte block.
using LineScan = size_t (*)(const char*& cursor, const char* lastReadable, const char* begin, ptrdiff_t position,
                            ptrdiff_t* out, size_t capacity);
using BraceScan = size_t (*)(const char*, size_t, uint8_t, uint8_t, ptrdiff_t*);
class LinkScan
{
    using Scan = size_t(const char*, size_t);
    Scan* scan;

  public:
    explicit constexpr LinkScan(Scan& vectorScan) noexcept : scan(&vectorScan)
    {
    }
    size_t operator()(const char* text, size_t n) const noexcept
    {
        if (n >= 16)
        {
            return scan(text, n);
        }
        // Keep scalar tails inline and leave the last byte for cross-segment lookahead.
        size_t i = 0;
        while (i + 1 < n && !(text[i] == ':' && text[i + 1] == '/') && !(text[i] == 'w' && text[i + 1] == 'w'))
        {
            ++i;
        }
        return i;
    }
};
using FindCandidate = size_t (*)(std::string_view, uint8_t, bool);
struct Scanners
{
    LineScan lines;
    BraceScan forward;
    BraceScan reverse;
    LinkScan link;
    FindCandidate replacement;
};
const Scanners& GetScanners() noexcept;
size_t WordCount(const char* text, size_t n) noexcept;
void InitFoldingMap(uint16_t* values, size_t n) noexcept;
void Premultiply(uint8_t* dst, const uint8_t* src, size_t count) noexcept;
void BlendBitmap(uint8_t* dst, size_t count, uint32_t bg, uint8_t alpha, bool merge) noexcept;
void NarrowTag(const Utf16Unit* text, size_t n, char* dst) noexcept;
bool CheckContrast(uint32_t first, uint32_t second) noexcept;
size_t IndentationBytes(std::string_view text) noexcept;
void FoldAscii(char* text, size_t n) noexcept;
size_t CountUtf16CodeUnits(std::string_view text) noexcept;
void SwapUtf16(Utf16Unit* words, size_t count) noexcept;
void IndexLines(std::string_view text, unsigned unitWidth, bool little, std::vector<uint32_t>& ends);
} // namespace simd
