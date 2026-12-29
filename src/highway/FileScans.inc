size_t LeadingWhitespace(std::string_view text)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text.data());
    size_t offset = 0;
    while (text.size() - offset >= width)
    {
        const auto bytes = hn::LoadU(d, p + offset);
        const auto match = hn::Or(hn::Eq(bytes, hn::Set(d, ' ')), hn::Eq(bytes, hn::Set(d, '\t')));
        const auto index = hn::FindFirstTrue(d, hn::Not(match));
        if (index >= 0)
        {
            return offset + static_cast<size_t>(index);
        }
        offset += width;
    }
    while (offset < text.size() && (p[offset] == ' ' || p[offset] == '\t'))
    {
        ++offset;
    }
    return offset;
}

void Lowercase(char* text, size_t n)
{
    const Bytes d;
    auto* p = reinterpret_cast<uint8_t*>(text);
    while (n)
    {
        const auto length = (std::min)(n, width);
        const auto bytes = hn::LoadN(d, p, length);
        const auto upper = hn::Lt(hn::Sub(bytes, hn::Set(d, 'A')), hn::Set(d, 26));
        hn::StoreN(hn::Or(bytes, hn::IfThenElseZero(upper, hn::Set(d, 32))), d, p, length);
        p += length;
        n -= length;
    }
}

size_t Candidate(std::string_view text, uint8_t first, bool includeNonAscii)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text.data());
    const uint8_t mask = first >= 'a' && first <= 'z' ? 32 : 0;
    const auto fold = hn::Set(d, mask);
    size_t offset = 0;
    while (text.size() - offset >= width)
    {
        const auto bytes = hn::LoadU(d, p + offset);
        auto match = hn::Eq(hn::Or(bytes, fold), hn::Set(d, first));
        if (includeNonAscii)
        {
            match = hn::Or(match, hn::Gt(bytes, hn::Set(d, 127)));
        }
        const auto index = hn::FindFirstTrue(d, match);
        if (index >= 0)
        {
            return offset + static_cast<size_t>(index);
        }
        offset += width;
    }
    while (offset < text.size() && ((p[offset] | mask) != first && (!includeNonAscii || p[offset] < 128)))
    {
        ++offset;
    }
    return offset;
}

size_t Units(std::string_view text)
{
    const Bytes d;
    const auto* p = reinterpret_cast<const uint8_t*>(text.data());
    size_t units = text.size();
    for (size_t offset = 0; offset < text.size(); offset += width)
    {
        const auto length = (std::min)(text.size() - offset, width);
        const auto bytes = hn::LoadN(d, p + offset, length);
        units -= hn::CountTrue(d, hn::Eq(hn::And(bytes, hn::Set(d, 0xc0)), hn::Set(d, 0x80)));
        units += hn::CountTrue(d, hn::Gt(bytes, hn::Set(d, 0xef)));
    }
    return units;
}

void Swap(Utf16Unit* words, size_t count)
{
    const Bytes d;
    const hn::Repartition<uint16_t, Bytes> pairs;
    auto* p = reinterpret_cast<uint8_t*>(words);
    while (count >= width / 2)
    {
        const auto v = hn::BitCast(pairs, hn::LoadU(d, p));
        hn::StoreU(hn::BitCast(d, hn::Or(hn::ShiftLeft<8>(v), hn::ShiftRight<8>(v))), d, p);
        p += width;
        count -= width / 2;
    }
    if (count)
    {
        const auto n = count;
        const auto v = hn::BitCast(pairs, hn::LoadN(d, p, n * 2));
        hn::StoreN(hn::BitCast(d, hn::Or(hn::ShiftLeft<8>(v), hn::ShiftRight<8>(v))), d, p, n * 2);
    }
}

template <typename T> void Index(std::string_view text, bool little, std::vector<uint32_t>& ends)
{
    const Bytes d;
    const hn::Repartition<T, Bytes> units;
    const auto* p = reinterpret_cast<const uint8_t*>(text.data());
    const int shift = sizeof(T) == 1 || little ? 0 : 8;
    const auto cr = hn::Set(units, static_cast<T>('\r' << shift));
    const auto lf = hn::Set(units, static_cast<T>('\n' << shift));
    bool lastCR = false;
    for (size_t offset = 0; offset < text.size(); offset += width)
    {
        const auto n = (std::min)(text.size() - offset, width);
        const auto v = hn::BitCast(units, hn::LoadN(d, p + offset, n));
        const auto returns = Bits(units, hn::Eq(v, cr));
        const auto feeds = Bits(units, hn::Eq(v, lf));
        if (lastCR && (feeds & 1))
        {
            ends.pop_back();
        }
        auto breaks = feeds | (returns & ~(feeds >> 1));
        while (breaks)
        {
            const auto bit = static_cast<size_t>(std::countr_zero(breaks));
            ends.push_back(static_cast<uint32_t>(offset + (bit + 1) * sizeof(T)));
            breaks &= breaks - 1;
        }
        lastCR = (returns >> (width / sizeof(T) - 1)) != 0;
    }
}
void BuildIndex(std::string_view text, unsigned unitWidth, bool little, std::vector<uint32_t>& ends)
{
    if (unitWidth == 1)
    {
        Index<uint8_t>(text, little, ends);
    }
    else
    {
        Index<uint16_t>(text, little, ends);
    }
}
