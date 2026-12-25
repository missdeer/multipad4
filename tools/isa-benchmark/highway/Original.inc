#include <atomic>
#include "VectorISA.h"
#include "GraphicUtils.h"
#include "Geometry.h"
#include "highway/Fixed.h"

// Expose only the measured loops to this target. Old fragments come from the same revision as before.lib.
namespace before
{
using namespace Scintilla::Internal;
using D2D_COLOR_F = std::array<float, 4>;
#include "before/Unit.inc"
#include "before/Units.inc"
#include "before/Fold.inc"
#include "before/Mix.inc"
#include "before/Gradient.inc"
#include "before/Normalized.inc"
#include "before/Point.inc"
#include "before/Rectangle.inc"
#include "before/Ascii.inc"
void Swap(wchar_t* wideBuf, int wideLen)
{
#include "before/Swap.inc"
}
void Index(std::string_view bytes, unsigned width, bool little, std::vector<uint32_t>& out)
{
    struct
    {
        std::vector<uint32_t>& ends;
    } block{out};
#include "before/Index.inc"
}
size_t Indent(std::string_view segment)
{
    const auto space = _mm_set1_epi8(' '), tab = _mm_set1_epi8('\t');
    constexpr auto IsASpaceOrTab = [](char c)
    {
        return c == ' ' || c == '\t';
    };
#include "before/Indent.inc"
    return spaces;
}
size_t Candidate(std::string_view view)
{
    constexpr bool asciiF0 = true, asciiLetterF0 = true, nonAsciiCanStartF0 = false;
    const auto bit32 = _mm_set1_epi8(32), vF0 = _mm_set1_epi8('z');
    size_t pos = 0;
    constexpr size_t CancelChunk = 1024 * 1024;
    size_t nextCancel = CancelChunk;
    const std::atomic<bool> cancel{};
#include "before/Candidate.inc"
    while (pos < view.size() && (view[pos] | 32) != 'z')
    {
        ++pos;
    }
    return pos;
}
size_t Words(const char* wordlist, size_t slen)
{
    using range_t = unsigned;
#include "before/Words.inc"
    return words;
}
void Positions(double* positions, size_t length, double characterWidth)
{
#include "before/Positions.inc"
}
size_t Link(const char* ptr, size_t maxPos)
{
    const auto colon = _mm_set1_epi8(':'), slash = _mm_set1_epi8('/'), www = _mm_set1_epi8('w');
    size_t startPos = 0;
    constexpr size_t segmentStart = 0;
#include "before/Link.inc"
    return startPos;
}
void FoldingMap(uint16_t (&foldingMap)[32768])
{
#include "before/Map.inc"
}
std::pair<double, double> Widths(const std::array<double, 99>& positions)
{
#include "before/Widths.inc"
    return {minWidth, maxWidth};
}
void Xpm(uint8_t* pixelsBGRA, const uint8_t* pixelsRGBA, size_t count)
{
    constexpr size_t bytesPerPixel = 4;
#include "before/Xpm.inc"
}
} // namespace before
