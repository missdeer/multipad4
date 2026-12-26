#pragma once
// Scintilla's fixed-size register operations have no data-dependent target choice.
#include "hwy/highway.h"
#include <array>
#include <bit>
#include <cstdint>
#include <utility>
#include <type_traits>

namespace simd::fixed
{
namespace hn = hwy::HWY_NAMESPACE;

template <typename Out, typename To, typename From, typename In> inline Out Coordinates(In input) noexcept
{
    constexpr size_t size = sizeof(In) / sizeof(From);
    static_assert(size == 2 || size == 4);
    const hn::FixedTag<From, 2> from;
    const hn::FixedTag<To, 2> to;
    const auto src = std::bit_cast<std::array<From, size>>(input);
    std::array<To, size> dst{};
    for (size_t i = 0; i < size; i += 2)
    {
        const auto pair = hn::LoadU(from, src.data() + i);
        if constexpr (std::is_same_v<To, double>)
        {
            hn::StoreU(hn::PromoteTo(to, pair), to, dst.data() + i);
        }
        else if constexpr (std::is_same_v<To, int32_t>)
        {
            hn::StoreU(hn::DemoteInRangeTo(to, pair), to, dst.data() + i);
        }
        else
        {
            hn::StoreU(hn::DemoteTo(to, pair), to, dst.data() + i);
        }
    }
    return std::bit_cast<Out>(dst);
}

using Bytes4 = hn::FixedTag<uint8_t, 4>;
using Lanes4 = hn::FixedTag<uint16_t, 4>;
using Floats4 = hn::FixedTag<float, 4>;

inline auto Bytes(uint32_t colour) noexcept
{
    return hn::LoadU(Bytes4{}, reinterpret_cast<const uint8_t*>(&colour));
}

inline uint32_t Mix(uint32_t fore, uint32_t back, uint16_t alpha) noexcept
{
    const Lanes4 d;
    const auto a = hn::Mul(hn::PromoteTo(d, Bytes(fore)), hn::Set(d, alpha));
    const auto b = hn::Mul(hn::PromoteTo(d, Bytes(back)), hn::Set(d, 255 - alpha));
    const auto rounded = hn::MulHigh(hn::Add(hn::Add(a, b), hn::Set(d, 128)), hn::Set(d, 257));
    return hn::GetLane(hn::BitCast(hn::FixedTag<uint32_t, 1>(), hn::DemoteTo(Bytes4{}, rounded)));
}

inline auto FloatChannels(uint32_t colour) noexcept
{
    return hn::ConvertTo(Floats4{}, hn::PromoteTo(hn::FixedTag<int32_t, 4>(), Bytes(colour)));
}

inline std::array<float, 4> Normalized(uint32_t colour) noexcept
{
    const Floats4 d;
    std::array<float, 4> values{};
    hn::StoreU(hn::Div(FloatChannels(colour), hn::Set(d, 255.f)), d, values.data());
    return values;
}

inline uint32_t Gradient(uint32_t first, uint32_t second, float t) noexcept
{
    const Floats4 d;
    const auto a = FloatChannels(first), b = FloatChannels(second);
    const auto rgb = hn::Add(a, hn::Mul(hn::Sub(b, a), hn::Set(d, t)));
    const auto alpha = hn::ExtractLane(rgb, 3);
    const auto premultiplied = hn::Div(hn::Mul(rgb, hn::Set(d, alpha)), hn::Set(d, 255.f));
    const auto rgba = hn::InsertLane(premultiplied, 3, alpha);
    const auto packed = hn::DemoteTo(Bytes4{}, hn::ConvertTo(hn::FixedTag<int32_t, 4>(), rgba));
    const auto value = hn::GetLane(hn::BitCast(hn::FixedTag<uint32_t, 1>(), packed));
    return (value & 0xff00ff00u) | std::rotl(value & 0x00ff00ffu, 16);
}

template <size_t N> inline std::pair<double, double> Widths(const std::array<double, N>& positions) noexcept
{
    static_assert(N % 2 == 1);
    const hn::FixedTag<double, 2> d;
    auto lo = hn::Set(d, positions[0]);
    auto hi = lo;
    auto previous = lo;
    auto lo2 = lo;
    auto hi2 = hi;
    // Independent reductions keep the next pair off the min/max dependency chain.
    size_t i = 1;
#if defined(__clang__)
#pragma clang loop unroll(disable)
#endif
    for (; i + 3 < N; i += 4)
    {
        const auto a = hn::LoadU(d, positions.data() + i);
        const auto b = hn::LoadU(d, positions.data() + i + 2);
        const auto first = hn::Sub(a, hn::CombineShiftRightLanes<1>(d, a, previous));
        const auto second = hn::Sub(b, hn::CombineShiftRightLanes<1>(d, b, a));
        previous = b;
        lo = hn::Min(lo, first);
        hi = hn::Max(hi, first);
        lo2 = hn::Min(lo2, second);
        hi2 = hn::Max(hi2, second);
    }
    if (i < N)
    {
        const auto current = hn::LoadU(d, positions.data() + i);
        const auto width = hn::Sub(current, hn::CombineShiftRightLanes<1>(d, current, previous));
        lo = hn::Min(lo, width);
        hi = hn::Max(hi, width);
    }
    lo = hn::Min(lo, lo2);
    hi = hn::Max(hi, hi2);
    return {hn::ReduceMin(d, lo), hn::ReduceMax(d, hi)};
}

inline uint32_t WordMask(const uint8_t* p, uint8_t word) noexcept
{
    const hn::FixedTag<uint8_t, 16> d;
    uint64_t bits = 0;
    hn::StoreMaskBits(d, hn::Eq(hn::LoadU(d, p), hn::Set(d, word)), reinterpret_cast<uint8_t*>(&bits));
    return static_cast<uint32_t>(bits);
}
} // namespace simd::fixed
