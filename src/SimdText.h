#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>
namespace simd
{
struct LineEndings
{
    size_t linesCount[3]{}; // Scintilla: CRLF, CR, LF
    int iEOLMode = 0;
    bool bInconsistent = false;
    size_t totalLineCount = 1;
};
LineEndings AnalyzeLineEndings(std::string_view text, int preferred = 0) noexcept;
LineEndings AnalyzeLineEndings(std::string_view first, std::string_view second, int preferred = 0) noexcept;
bool IsValidUtf8(std::string_view text) noexcept;
bool IsAscii(std::string_view text) noexcept;
struct DecodedUtf8Char
{
    wchar_t units[2]{};
    unsigned unitCount = 0;
    unsigned byteCount = 0;
};
inline bool DecodeUtf8Char(std::string_view bytes, DecodedUtf8Char& out) noexcept
{
    if (bytes.empty())
    {
        return false;
    }
    const auto b0 = static_cast<unsigned char>(bytes[0]);
    if (b0 < 0x80)
    {
        out.units[0] = static_cast<wchar_t>(b0);
        out.unitCount = 1;
        out.byteCount = 1;
        return true;
    }
    if (b0 < 0xC2 || b0 > 0xF4)
    {
        return false;
    }
    if (b0 < 0xE0)
    {
        if (bytes.size() < 2)
        {
            return false;
        }
        const auto b1 = static_cast<unsigned char>(bytes[1]);
        if ((b1 & 0xC0) != 0x80)
        {
            return false;
        }
        out.units[0] = static_cast<wchar_t>(((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu));
        out.unitCount = 1;
        out.byteCount = 2;
        return true;
    }
    if (b0 < 0xF0)
    {
        if (bytes.size() < 3)
        {
            return false;
        }
        const auto b1 = static_cast<unsigned char>(bytes[1]);
        const auto b2 = static_cast<unsigned char>(bytes[2]);
        if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
        {
            return false;
        }
        if ((b0 == 0xE0 && b1 < 0xA0) || (b0 == 0xED && b1 > 0x9F))
        {
            return false;
        }
        out.units[0] = static_cast<wchar_t>(((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu));
        out.unitCount = 1;
        out.byteCount = 3;
        return true;
    }
    if (bytes.size() < 4)
    {
        return false;
    }
    const auto b1 = static_cast<unsigned char>(bytes[1]);
    const auto b2 = static_cast<unsigned char>(bytes[2]);
    const auto b3 = static_cast<unsigned char>(bytes[3]);
    if ((b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80 || (b3 & 0xC0) != 0x80)
    {
        return false;
    }
    if ((b0 == 0xF0 && b1 < 0x90) || (b0 == 0xF4 && b1 > 0x8F))
    {
        return false;
    }
    uint32_t cp = (static_cast<uint32_t>(b0 & 0x07u) << 18) | (static_cast<uint32_t>(b1 & 0x3Fu) << 12) |
                  (static_cast<uint32_t>(b2 & 0x3Fu) << 6) | static_cast<uint32_t>(b3 & 0x3Fu);
    cp -= 0x10000u;
    out.units[0] = static_cast<wchar_t>(0xD800u | (cp >> 10));
    out.units[1] = static_cast<wchar_t>(0xDC00u | (cp & 0x3FFu));
    out.unitCount = 2;
    out.byteCount = 4;
    return true;
}
const std::array<bool, 128>& AsciiWordTable() noexcept;
inline bool IsAsciiWordChar(unsigned char c) noexcept
{
    return c < 128 && AsciiWordTable()[c];
}
bool IsWordCodeUnit(wchar_t c) noexcept;
struct Utf8Metrics
{
    size_t characters;
    size_t column;
};
Utf8Metrics MeasureUtf8(std::string_view text, size_t column = 0, size_t tabWidth = 0) noexcept;
// Returns 0 (unknown), 1 (little endian), or 2 (big endian).
int DetectUtf16(std::string_view text) noexcept;
// 0: no recommendation; 1..8: spaces; 9: tabs.
int DetectIndentation(std::string_view text) noexcept;
int DetectIndentation(std::string_view first, std::string_view second) noexcept;
} // namespace simd
