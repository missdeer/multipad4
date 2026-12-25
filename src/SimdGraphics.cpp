// Adapted from Notepad4 Helpers.cpp / Edit.cpp.
// See 3rdparty/notepad4/License.txt and THIRD_PARTY.md.
#include "SimdGraphics.h"
#include "highway/Storage.h"

namespace simd
{
static bool Blend(HBITMAP bitmap, COLORREF background, BYTE alpha, bool merge) noexcept
{
    BITMAP bmp{};
    if (!GetObjectW(bitmap, sizeof(bmp), &bmp) || bmp.bmBitsPixel != 32 || !bmp.bmBits || bmp.bmWidth <= 0 ||
        bmp.bmHeight <= 0)
    {
        return false;
    }
    const uint32_t bg = RGB(GetBValue(background), GetGValue(background), GetRValue(background));
    BlendBitmap(static_cast<uint8_t*>(bmp.bmBits), static_cast<size_t>(bmp.bmHeight) * bmp.bmWidth, bg, alpha, merge);
    return true;
}
bool BitmapMergeAlpha(HBITMAP bitmap, COLORREF background) noexcept
{
    return Blend(bitmap, background, 0, true);
}
bool BitmapAlphaBlend(HBITMAP bitmap, COLORREF background, BYTE alpha) noexcept
{
    return Blend(bitmap, background, alpha, false);
}
bool VerifyContrast(COLORREF first, COLORREF second) noexcept
{
    return CheckContrast(first, second);
}
std::string NarrowAsciiTag(std::wstring_view text)
{
    std::string output(text.size(), '\0');
    NarrowTag(text.data(), text.size(), output.data());
    return output;
}
} // namespace simd