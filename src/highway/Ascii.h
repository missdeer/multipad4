#pragma once
#include "hwy/highway.h"
#include <cstdint>
#include <string_view>

namespace simd
{
namespace detail
{
namespace hn = hwy::HWY_NAMESPACE;
bool LongAscii(const uint8_t* p, size_t n) noexcept;
void LongPositions(double* out, size_t n, double advance) noexcept;

// The caller has checked the first vector. Overlapping ends cover the remaining bytes up to 128.
HWY_INLINE bool AsciiTail(const uint8_t* p, size_t n) noexcept
{
    const hn::FixedTag<uint8_t, 16> d;
    auto combined = hn::LoadU(d, p + n - 16);
    if (n > 32)
    {
        combined = hn::Or(combined, hn::Or(hn::LoadU(d, p + 16), hn::LoadU(d, p + n - 32)));
    }
    if (n > 64)
    {
        const auto left = hn::Or(hn::LoadU(d, p + 32), hn::LoadU(d, p + 48));
        const auto right = hn::Or(hn::LoadU(d, p + n - 64), hn::LoadU(d, p + n - 48));
        combined = hn::Or(combined, hn::Or(left, right));
    }
    return hn::AllFalse(d, hn::TestBit(combined, hn::Set(d, 128)));
}
} // namespace detail

// Keep short layout runs inline in PositionCache. Two overlapping ends cover 129 to 256 bytes.
HWY_INLINE bool LayoutAscii(std::string_view text) noexcept
{
    const auto* p = reinterpret_cast<const uint8_t*>(text.data());
    const size_t n = text.size();
    if (n < 16)
    {
        for (size_t i = 0; i < n; ++i)
        {
            if (p[i] >= 128)
            {
                return false;
            }
        }
        return true;
    }
    namespace hn = hwy::HWY_NAMESPACE;
    const hn::FixedTag<uint8_t, 16> d;
    const auto high = hn::Set(d, 128);
    if (!hn::AllFalse(d, hn::TestBit(hn::LoadU(d, p), high)))
    {
        return false;
    }
    if (n <= 128)
    {
        return n == 16 || detail::AsciiTail(p, n);
    }
    if (n <= 256)
    {
        const auto* suffix = p + n - 128;
        return detail::AsciiTail(p, 128) && hn::AllFalse(d, hn::TestBit(hn::LoadU(d, suffix), high)) &&
               detail::AsciiTail(suffix, 128);
    }
    // Preserve alignment for the dispatched scan.
    return detail::LongAscii(p, n);
}

HWY_INLINE void MeasurePositions(double* out, size_t n, double advance) noexcept
{
    if (n > 32)
    {
        return detail::LongPositions(out, n, advance);
    }
    namespace hn = hwy::HWY_NAMESPACE;
    const hn::FixedTag<double, 2> d;
    auto index = hn::Iota(d, 1.);
    const auto factor = hn::Set(d, advance);
    for (; n >= 2; n -= 2, out += 2)
    {
        hn::StoreU(hn::Mul(index, factor), d, out);
        index = hn::Add(index, hn::Set(d, 2.));
    }
    if (n)
    {
        *out = hn::GetLane(index) * advance;
    }
}
} // namespace simd
