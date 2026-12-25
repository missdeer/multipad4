// Adapted from Document::BraceMatch in the bundled Scintilla fork (see its License.txt).
// Called only for non-provider views with at least one full block left.
static const bool useAvx2 = simd::HasAvx2Text();
if (useAvx2)
{
    auto scan = [=, this, &cbView]<int step>()
                    __attribute__((target("avx2,bmi,bmi2"), noinline)) mutable noexcept -> Sci::Position
    {
        const __m256i brace = _mm256_set1_epi8(static_cast<char>(chBrace));
        const __m256i seek = _mm256_set1_epi8(static_cast<char>(chSeek));
        const auto match = [&](Sci::Position index, unsigned char ch) noexcept
        {
            if ((index > endStylePos || StyleIndexAt(index) == styBrace) &&
                (ch <= safeChar || index == MovePositionOutsideChar(index, step, false)))
            {
                depth += ch == chBrace ? 1 : -1;
            }
            return depth == 0;
        };
        while (IsValidIndex(position, length))
        {
            const auto gap = static_cast<Sci::Position>(cbView.length1);
            const bool first = position < gap;
            const char* segment = first ? cbView.segment1 : cbView.segment2;
            const auto stop = step > 0 ? (first ? gap : length) : (first ? 0 : gap) - 1;
            // Finish each side of the gap independently. Never include gap bytes in a vector load.
            while ((stop - position) * step >= 64)
            {
                const auto base = step > 0 ? position : position - 63;
                const auto lo = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(segment + base));
                const auto hi = _mm256_loadu_si256(reinterpret_cast<const __m256i*>(segment + base + 32));
                const auto low = _mm256_or_si256(_mm256_cmpeq_epi8(lo, brace), _mm256_cmpeq_epi8(lo, seek));
                const auto high = _mm256_or_si256(_mm256_cmpeq_epi8(hi, brace), _mm256_cmpeq_epi8(hi, seek));
                uint64_t mask = static_cast<uint32_t>(_mm256_movemask_epi8(low)) |
                                (static_cast<uint64_t>(static_cast<uint32_t>(_mm256_movemask_epi8(high))) << 32);
                while (mask)
                {
                    const unsigned bit = step > 0 ? np2::ctz(mask) : 63 - np2::clz(mask);
                    const auto index = base + bit;
                    if (match(index, segment[index]))
                    {
                        return index;
                    }
                    mask &= ~(uint64_t{1} << bit);
                }
                position += step > 0 ? 64 : -64;
            }
            for (; position != stop; position += step)
            {
                const unsigned char ch = segment[position];
                if ((ch == chBrace || ch == chSeek) && match(position, ch))
                {
                    return position;
                }
            }
        }
        return -1;
    };
    return direction > 0 ? scan.operator()<1>() : scan.operator()<-1>();
}
