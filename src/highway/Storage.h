#pragma once
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>
namespace simd
{
// Reserve the last readable byte for CRLF lookahead. Capacity must cover a full 64-byte block.
using LineScan = size_t (*)(const char*& cursor, const char* lastReadable, const char* begin, ptrdiff_t position,
                            ptrdiff_t* out, size_t capacity);
using BraceScan = size_t (*)(const char*, size_t, uint8_t, uint8_t, ptrdiff_t*);
using LinkScan = size_t (*)(const char*, size_t);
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
void MeasurePositions(double* positions, size_t n, double width) noexcept;
void InitFoldingMap(uint16_t* values, size_t n) noexcept;
void Premultiply(uint8_t* dst, const uint8_t* src, size_t count) noexcept;
void BlendBitmap(uint8_t* dst, size_t count, uint32_t bg, uint8_t alpha, bool merge) noexcept;
void NarrowTag(const wchar_t* text, size_t n, char* dst) noexcept;
bool CheckContrast(uint32_t first, uint32_t second) noexcept;
size_t IndentationBytes(std::string_view text) noexcept;
void FoldAscii(char* text, size_t n) noexcept;
size_t CountUtf16CodeUnits(std::string_view text) noexcept;
void SwapUtf16(wchar_t* words, size_t count) noexcept;
void IndexLines(std::string_view text, unsigned unitWidth, bool little, std::vector<uint32_t>& ends);
} // namespace simd
