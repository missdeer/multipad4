#pragma once
#include <windows.h>
#include <intrin.h>
#include <string_view>

namespace simd
{
constexpr bool SupportsAvx2Utf8(unsigned leaf1, unsigned leaf7, ULONGLONG state) noexcept
{
    constexpr unsigned avxState = (1u << 26) | (1u << 27) | (1u << 28) | (1u << 12);
    constexpr unsigned avx2Features = (1u << 3) | (1u << 5) | (1u << 8);
    return (leaf1 & avxState) == avxState && (leaf7 & avx2Features) == avx2Features && (state & 6) == 6;
}
inline bool HasAvx2Text() noexcept
{
    int info[4]{};
    __cpuid(info, 0);
    if (info[0] < 7)
    {
        return false;
    }
    __cpuid(info, 1);
    const auto leaf1 = static_cast<unsigned>(info[2]);
    __cpuidex(info, 7, 0);
    return SupportsAvx2Utf8(leaf1, static_cast<unsigned>(info[1]), GetEnabledXStateFeatures());
}
bool IsValidUtf8Avx2(const char* data, DWORD length) noexcept;
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
bool IsValidUtf8BaselineForTest(std::string_view text) noexcept;
#endif
} // namespace simd
