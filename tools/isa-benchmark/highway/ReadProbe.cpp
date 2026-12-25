// Measurement only. One process changes exactly one public entry point.
#include "SimdText.h"
#define simd before
#include "before/SimdText.h"
#undef simd
#include <windows.h>
#include <algorithm>

namespace simd
{
bool HighwayAscii(std::string_view) noexcept;
bool HighwayUtf8(std::string_view) noexcept;
int HighwayUtf16(std::string_view) noexcept;
int HighwayIndentation(std::string_view, std::string_view) noexcept;
LineEndings HighwayEol(std::string_view, std::string_view, int) noexcept;

static bool Original(std::wstring_view name) noexcept
{
    wchar_t kernel[32]{};
    const auto n = GetEnvironmentVariableW(L"MULTIPAD4_ORIGINAL_SCAN", kernel, 32);
    return n < 32 && name == std::wstring_view(kernel, n);
}
bool IsAscii(std::string_view text) noexcept
{
    static const bool original = Original(L"ascii");
    return original ? before::IsAscii(text) : HighwayAscii(text);
}
bool IsValidUtf8(std::string_view text) noexcept
{
    static const bool original = Original(L"utf8");
    return original ? before::IsValidUtf8(text) : HighwayUtf8(text);
}
int DetectUtf16(std::string_view text) noexcept
{
    static const bool original = Original(L"utf16");
    return original ? before::DetectUtf16(text) : HighwayUtf16(text);
}
int DetectIndentation(std::string_view first, std::string_view second) noexcept
{
    static const bool original = Original(L"indent");
    return original ? before::DetectIndentation(first, second) : HighwayIndentation(first, second);
}
int DetectIndentation(std::string_view text) noexcept
{
    return DetectIndentation(text, {});
}
LineEndings AnalyzeLineEndings(std::string_view first, std::string_view second, int preferred) noexcept
{
    static const bool original = Original(L"eol");
    if (!original)
    {
        return HighwayEol(first, second, preferred);
    }
    const auto old = before::AnalyzeLineEndings(first, second, preferred);
    LineEndings result;
    std::copy_n(old.linesCount, 3, result.linesCount);
    result.iEOLMode = old.iEOLMode;
    result.bInconsistent = old.bInconsistent;
    result.totalLineCount = old.totalLineCount;
    return result;
}
LineEndings AnalyzeLineEndings(std::string_view text, int preferred) noexcept
{
    return AnalyzeLineEndings(text, {}, preferred);
}
} // namespace simd
