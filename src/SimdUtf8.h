#pragma once
#include <windows.h>
#include <string_view>

namespace simd {
constexpr bool SupportsAvx2Utf8(unsigned leaf1, unsigned leaf7, ULONGLONG state) noexcept {
    constexpr unsigned avxState = (1u << 26) | (1u << 27) | (1u << 28) | (1u << 12);
    constexpr unsigned avx2Features = (1u << 3) | (1u << 5) | (1u << 8);
    return (leaf1 & avxState) == avxState && (leaf7 & avx2Features) == avx2Features && (state & 6) == 6;
}
bool HasAvx2Utf8() noexcept;
bool IsValidUtf8Avx2(const char* data, DWORD length) noexcept;
#ifdef MULTIPAD4_SEARCH_TEST_HOOKS
bool IsValidUtf8BaselineForTest(std::string_view text) noexcept;
#endif
} // namespace simd
