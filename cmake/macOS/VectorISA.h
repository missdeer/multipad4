#pragma once
#include "highway/Storage.h"
#include <bit>
#if defined(__aarch64__)
#include <algorithm>
#include <arm_neon.h>
#endif

// WordList treats space and all C0 controls as separators. Never read past
// the supplied length, even for a final word without trailing whitespace.
inline size_t CountKeywordStarts(const char* text, size_t length) noexcept
{
#if defined(__aarch64__)
    const auto* p = reinterpret_cast<const uint8_t*>(text);
    auto previous = vdupq_n_u8(0);
    size_t starts = 0;
    while (length >= 16)
    {
        // Each lane gains at most one per vector. Reduce before byte counters wrap.
        auto counts = vdupq_n_u8(0);
        const size_t vectors = std::min<size_t>(length / 16, UINT8_MAX);
        for (size_t i = 0; i < vectors; ++i)
        {
            const auto word = vcgtq_u8(vld1q_u8(p), vdupq_n_u8(' '));
            const auto before = vextq_u8(previous, word, 15);
            counts = vsubq_u8(counts, vbicq_u8(word, before));
            previous = word;
            p += 16;
        }
        starts += vaddlvq_u8(counts);
        length -= 16 * vectors;
    }
    bool inWord = vgetq_lane_u8(previous, 15) != 0;
    for (size_t i = 0; i < length; ++i)
    {
        const bool word = p[i] > ' ';
        starts += word && !inWord;
        inWord = word;
    }
    return starts;
#else
    return simd::WordCount(text, length);
#endif
}

#define NP2_USE_SSE2 0
#define NP2_USE_AVX2 0
#define NP2_align_up(value, alignment) __builtin_align_up(value, alignment)
inline uint32_t bswap32(uint32_t x) noexcept
{
    return __builtin_bswap32(x);
}
inline uint32_t rotl8(uint32_t x) noexcept
{
    return std::rotl(x, 8);
}
inline uint32_t rotr8(uint32_t x) noexcept
{
    return std::rotr(x, 8);
}
namespace np2
{
inline unsigned bsr(size_t x) noexcept
{
    return std::bit_width(x) - 1;
}
} // namespace np2
// The editor stores 32-bit element masks and larger tables of 32-bit words.
inline bool bittest(const uint32_t* bits, unsigned bit) noexcept
{
    return (*bits & (1u << bit)) != 0;
}
inline bool bittestandset(uint32_t* bits, unsigned bit) noexcept
{
    const bool old = bittest(bits, bit);
    *bits |= 1u << bit;
    return old;
}
inline bool bittestandreset(uint32_t* bits, unsigned bit) noexcept
{
    const bool old = bittest(bits, bit);
    *bits &= ~(1u << bit);
    return old;
}
inline bool BitTestEx(const uint32_t* words, unsigned bit) noexcept
{
    return bittest(words + bit / 32, bit % 32);
}
