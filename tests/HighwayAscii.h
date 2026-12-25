#pragma once
#include <string_view>

namespace simd
{
void CheckHighwayAscii(std::string_view text, bool expected);
void BenchmarkHighwayAscii();
} // namespace simd
