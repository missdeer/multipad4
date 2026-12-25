#pragma once
#include <string_view>
namespace simd
{
bool IsValidUtf8BaselineForTest(std::string_view text) noexcept;
} // namespace simd
