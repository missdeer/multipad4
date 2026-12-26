#pragma once
#include <cstdint>
#include "VectorISA.h"
#include "highway/Ascii.h"
#include "highway/Fixed.h"

namespace layout
{
#include "before/Ascii.inc"

using Positions = std::array<double, 99>;

inline std::pair<double, double> OriginalWidths(const Positions& positions)
{
    using XYPOSITION = double;
#include "before/Widths.inc"
    return {minWidth, maxWidth};
}

// Probe only. Confirm that the requested segment actually reached PositionCache.
struct Probe
{
    bool oldAscii = false;
    bool oldWidths = false;
    bool oldFill = false;
    size_t length = 0;
    size_t runs = 0;
    size_t fills = 0;
    size_t fonts = 0;
    Positions measured{};
};
inline thread_local Probe probe;

inline bool Ascii(std::string_view text) noexcept
{
    probe.runs += text.size() == probe.length;
    return probe.oldAscii ? AllGraphicASCII(text) : simd::LayoutAscii(text);
}

inline void Fill(double* positions, size_t length, double characterWidth)
{
    probe.fills += length == probe.length;
    if (!probe.oldFill || !length)
    {
        return simd::MeasurePositions(positions, length, characterWidth);
    }
    using XYPOSITION = double;
#include "before/Positions.inc"
}

inline std::pair<double, double> Widths(const Positions& positions)
{
    ++probe.fonts;
    probe.measured = positions;
    return probe.oldWidths ? OriginalWidths(positions) : simd::fixed::Widths(positions);
}
} // namespace layout
