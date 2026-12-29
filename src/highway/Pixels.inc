// Adapted from Notepad4 Helpers.cpp and Scintilla XPM.cxx. See THIRD_PARTY.md.
enum class Pixels
{
    Blend,
    Merge,
    Premultiply
};

template <Pixels mode> void Transform(uint8_t* dst, const uint8_t* src, size_t pixels, uint32_t bg, uint8_t opacity)
{
    const hn::ScalableTag<uint16_t> wide;
    const hn::Rebind<uint8_t, decltype(wide)> bytes;
    const hn::Repartition<uint32_t, decltype(wide)> pairs;
    const auto full = hn::Set(wide, 255);
    const auto isAlpha = hn::Eq(hn::And(hn::Iota(wide, 0), hn::Set(wide, 3)), hn::Set(wide, 3));
    const auto back =
        hn::PromoteTo(wide, hn::BitCast(bytes, hn::Set(hn::Repartition<uint32_t, decltype(bytes)>(), bg)));
    const auto convert = [&](auto raw)
    {
        const auto channels = hn::PromoteTo(wide, raw);
        auto alpha = hn::Set(wide, static_cast<uint16_t>(opacity));
        if constexpr (mode != Pixels::Blend)
        {
            // Duplicate the high byte of each RGBA pixel into four 16-bit lanes.
            const auto high = hn::DupOdd(hn::BitCast(pairs, channels));
            alpha = hn::BitCast(wide, hn::Or(hn::ShiftRight<16>(high), hn::And(high, hn::Set(pairs, 0xffff0000u))));
        }
        auto product = hn::Mul(channels, alpha);
        if constexpr (mode == Pixels::Premultiply)
        {
            // Round XPM bytes to nearest. The toolbar operations truncate instead.
            product = hn::MulHigh(hn::Add(product, hn::Set(wide, 128)), hn::Set(wide, 257));
            product = hn::IfThenElse(isAlpha, channels, product);
            const auto rgba = hn::DemoteTo(bytes, product);
            const hn::Repartition<uint32_t, decltype(bytes)> pixel;
            const auto packed = hn::BitCast(pixel, rgba);
            const auto rb = hn::And(packed, hn::Set(pixel, 0x00ff00ffu));
            const auto swapped = hn::Or(hn::And(packed, hn::Set(pixel, 0xff00ff00u)), hn::RotateRight<16>(rb));
            return hn::BitCast(bytes, swapped);
        }
        else
        {
            product = hn::Add(product, hn::Mul(back, hn::Sub(full, alpha)));
            product = hn::ShiftRight<7>(hn::MulHigh(product, hn::Set(wide, 0x8081)));
            product = hn::IfThenElse(isAlpha, mode == Pixels::Merge ? full : channels, product);
            return hn::DemoteTo(bytes, product);
        }
    };
    const size_t step = hn::Lanes(wide) / 4;
    while (pixels >= step)
    {
        hn::StoreU(convert(hn::LoadU(bytes, src)), bytes, dst);
        pixels -= step;
        src += step * 4;
        dst += step * 4;
    }
    if (pixels)
    {
        hn::StoreN(convert(hn::LoadN(bytes, src, pixels * 4)), bytes, dst, pixels * 4);
    }
}

void Convert(uint8_t* dst, const uint8_t* src, size_t count)
{
    Transform<Pixels::Premultiply>(dst, src, count, 0, 0);
}
void Blend(uint8_t* pixels, size_t count, uint32_t bg, uint8_t opacity, bool merge)
{
    if (merge)
    {
        Transform<Pixels::Merge>(pixels, pixels, count, bg, opacity);
    }
    else
    {
        Transform<Pixels::Blend>(pixels, pixels, count, bg, opacity);
    }
}

void Narrow(const Utf16Unit* text, size_t n, char* dst)
{
    const hn::ScalableTag<int16_t> d;
    const hn::Repartition<uint8_t, decltype(d)> source;
    const hn::Rebind<uint8_t, decltype(d)> bytes;
    const auto lanes = hn::Lanes(d);
    while (n >= lanes)
    {
        const auto in = hn::LoadU(source, reinterpret_cast<const uint8_t*>(text));
        hn::StoreU(hn::DemoteTo(bytes, hn::BitCast(d, in)), bytes, reinterpret_cast<uint8_t*>(dst));
        n -= lanes;
        text += lanes;
        dst += lanes;
    }
    if (n)
    {
        const auto step = n;
        const auto in = hn::LoadN(source, reinterpret_cast<const uint8_t*>(text), step * 2);
        hn::StoreN(hn::DemoteTo(bytes, hn::BitCast(d, in)), bytes, reinterpret_cast<uint8_t*>(dst), step);
    }
}

bool Contrast(uint32_t first, uint32_t second)
{
    const hn::FixedTag<int32_t, 4> d;
    const hn::Rebind<uint8_t, decltype(d)> bytes;
    const auto a = hn::PromoteTo(d, hn::LoadU(bytes, reinterpret_cast<const uint8_t*>(&first)));
    const auto b = hn::PromoteTo(d, hn::LoadU(bytes, reinterpret_cast<const uint8_t*>(&second)));
    if (hn::ReduceSum(d, hn::Abs(hn::Sub(a, b))) >= 400)
    {
        return true;
    }
    static constexpr int32_t foreground[] = {3, 5, 1, 0};
    static constexpr int32_t background[] = {3, 6, 1, 0};
    const auto weighted = hn::Sub(hn::Mul(a, hn::LoadU(d, foreground)), hn::Mul(b, hn::LoadU(d, background)));
    return std::abs(hn::ReduceSum(d, weighted)) >= 400;
}