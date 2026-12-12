// Adapted from notepad4 Edit.cpp / EditEncoding.cpp (see THIRD_PARTY.md).
// This file contains code from Notepad4; see 3rdparty/notepad4/License.txt.
// https://github.com/zwegner/faster-utf8-validator
// faster-utf8-validator
// Copyright (c) 2019 Zach Wegner
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#include "SimdUtf8.h"
#include <cstdint>
#include "SimdISA.h"

namespace simd
{
#if defined(__GNUC__) || defined(__clang__)
__attribute__((__always_inline__)) static inline
#else
static __forceinline
#endif
    bool z_validate_vec_avx2(__m256i bytes, __m256i shifted_bytes, uint32_t* last_cont) noexcept
{
    // Error lookup tables for the first, second, and third nibbles
    // Simple macro to make a vector lookup table for use with vpshufb. Since
    // AVX2 is two 16-byte halves, we duplicate the input values.
#define V_TABLE_16(...) _mm256_setr_epi8(__VA_ARGS__, __VA_ARGS__)
    const __m256i error_1 =
        V_TABLE_16(0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x06, 0x38);
    const __m256i error_2 =
        V_TABLE_16(0x0B, 0x01, 0x00, 0x00, 0x10, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x24, 0x20, 0x20);
    const __m256i error_3 =
        V_TABLE_16(0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x2B, 0x33, 0x35, 0x35, 0x31, 0x31, 0x31, 0x31);
#undef V_TABLE_16

    // Quick skip for ascii-only input. If there are no bytes with the high bit
    // set, we don't need to do any more work. We return either valid or
    // invalid based on whether we expected any continuation bytes here.
    const uint32_t high = _mm256_movemask_epi8(bytes);
    if (!high)
    {
        return *last_cont == 0;
    }

    // Which bytes are required to be continuation bytes
    uint64_t req = *last_cont;

    // Compute the continuation byte mask by finding bytes that start with
    // 11x, 111x, and 1111. For each of these prefixes, we get a bitmask
    // and shift it forward by 1, 2, or 3. This loop should be unrolled by
    // the compiler, and the (n == 1) branch inside eliminated.
    uint32_t set = high;
    // set &= _mm256_movemask_epi8(_mm256_slli_epi16(bytes, 1));
    set &= _mm256_movemask_epi8(_mm256_add_epi16(bytes, bytes));
    // A bitmask of the actual continuation bytes in the input
    // Mark continuation bytes: those that have the high bit set but
    // not the next one
    const uint32_t cont = high ^ set;

    // We add the shifted mask here instead of ORing it, which would
    // be the more natural operation, so that this line can be done
    // with one lea. While adding could give a different result due
    // to carries, this will only happen for invalid UTF-8 sequences,
    // and in a way that won't cause it to pass validation. Reasoning:
    // Any bits for required continuation bytes come after the bits
    // for their leader bytes, and are all contiguous. For a carry to
    // happen, two of these bit sequences would have to overlap. If
    // this is the case, there is a leader byte before the second set
    // of required continuation bytes (and thus before the bit that
    // will be cleared by a carry). This leader byte will not be
    // in the continuation mask, despite being required. QEDish.
    req += static_cast<uint64_t>(set) << 1;
    set &= _mm256_movemask_epi8(_mm256_slli_epi16(bytes, 2));
    req += static_cast<uint64_t>(set) << 2;
    set &= _mm256_movemask_epi8(_mm256_slli_epi16(bytes, 3));
    req += static_cast<uint64_t>(set) << 3;

    // Check that continuation bytes match. We must cast req from uint64_t
    // (which holds the carry mask in the upper half) to uint32_t, which
    // zeroes out the upper bits
    if (cont != static_cast<uint32_t>(req))
    {
        return false;
    }

    // Look up error masks for three consecutive nibbles.
    const __m256i nibbles = _mm256_set1_epi8(0x0F);
    const __m256i e_1 = _mm256_shuffle_epi8(error_1, _mm256_and_si256(_mm256_srli_epi16(shifted_bytes, 4), nibbles));
    const __m256i e_2 = _mm256_shuffle_epi8(error_2, _mm256_and_si256(shifted_bytes, nibbles));
    const __m256i e_3 = _mm256_shuffle_epi8(error_3, _mm256_and_si256(_mm256_srli_epi16(bytes, 4), nibbles));

    // Check if any bits are set in all three error masks
    if (!_mm256_testz_si256(_mm256_and_si256(e_1, e_2), e_3))
    {
        return false;
    }

    // Save continuation bits and input bytes for the next round
    *last_cont = req >> sizeof(__m256i);
    return true;
}

bool IsValidUtf8Avx2(const char* data, DWORD length) noexcept
{
    // Keep continuation bits from the previous iteration that carry over to
    // each input chunk vector
    uint32_t last_cont = 0;

    uint32_t offset = 0;
    // Deal with the input up until the last section of bytes
    if (length >= sizeof(__m256i))
    {
        // We need a vector of the input byte stream shifted forward one byte.
        // Since we don't want to read the memory before the data pointer
        // (which might not even be mapped), for the first chunk of input just
        // use vector instructions.
        __m256i shifted_bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data));
        //__m256i shl_16 = _mm256_permute2x128_si256(shifted_bytes, _mm256_setzero_si256(), 0x03);
        __m256i shl_16 = _mm256_permute2x128_si256(shifted_bytes, shifted_bytes, 10);
        shifted_bytes = _mm256_alignr_epi8(shifted_bytes, shl_16, 15);

        // Loop over input in sizeof(__m256i)-byte chunks, as long as we can safely read
        // that far into memory
        for (; offset + sizeof(__m256i) < length; offset += sizeof(__m256i))
        {
            const __m256i bytes = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + offset));
            if (!z_validate_vec_avx2(bytes, shifted_bytes, &last_cont))
            {
                return false;
            }
            // Only load the shifted vector when another full iteration follows.
            if (offset + 2 * sizeof(__m256i) < length)
            {
                shifted_bytes =
                    _mm256_loadu_si256(reinterpret_cast<const __m256i*>(data + offset + sizeof(__m256i) - 1));
            }
        }
    }

    // Deal with any bytes remaining. Rather than making a separate scalar path,
    // just fill in a buffer, reading bytes only up to length, and load from that.
    if (offset < length)
    {
        uint8_t buffer[sizeof(__m256i) + 1];
        _mm256_storeu_si256(reinterpret_cast<__m256i*>(buffer), _mm256_setzero_si256());
        buffer[sizeof(__m256i)] = 0;

        if (offset != 0)
        {
            buffer[0] = data[offset - 1];
        }
        __movsb(buffer + 1, reinterpret_cast<const uint8_t*>(data + offset), length - offset);

        const __m256i shifted_bytes = _mm256_loadu_si256(reinterpret_cast<__m256i*>(buffer));
        const __m256i bytes = _mm256_loadu_si256(reinterpret_cast<__m256i*>(buffer + 1));
        if (!z_validate_vec_avx2(bytes, shifted_bytes, &last_cont))
        {
            return false;
        }
    }

    // The input is valid if we don't have any more expected continuation bytes
    return last_cont == 0;
}

} // namespace simd
