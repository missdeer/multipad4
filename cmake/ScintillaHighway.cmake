# Only AVX builds use SIMD for rectangles and text metrics. Keep the faster scalar baseline.
string(PREPEND text "#include \"highway/Fixed.h\"\n")
if(name STREQUAL "ViewStyle.cxx")
  scintilla_range("#if NP2_USE_SSE2\n\t\tstatic_assert(positions.size()" "const XYPOSITION variance ="
    "const auto [minWidth, maxWidth] = simd::fixed::Widths(positions);\n\t\t")
elseif(name STREQUAL "ScintillaWin.cxx")
  scintilla_range("constexpr uint32_t offset = NP2_align_down(minIndex" "if (mask != 0) [[unlikely]]" [=[
constexpr uint32_t offset = NP2_align_down(minIndex, 16);
    constexpr uint32_t count = NP2_align_up(maxIndex - offset, 16) / 16;
    const auto *charClass = dbcsCharClass->GetClassifyMap() + offset;
    for (size_t index = 0; index < count; index++) {
        uint32_t mask = simd::fixed::WordMask(charClass + index * 16, static_cast<uint8_t>(CharacterClass::word));
        ]=])
  string(REPLACE "foldingMap[offset + index*sizeof(__m128i)]" "foldingMap[offset + index*16]" text "${text}")
elseif(name STREQUAL "EditView.cxx")
  scintilla_range("#if NP2_USE_AVX2\ninline ColourRGBA MixAlpha" "int WidthStyledText(" [=[
inline ColourRGBA MixAlpha(ColourRGBA colour, ColourRGBA other) noexcept {
    return ColourRGBA(simd::fixed::Mix(other.AsInteger(), colour.AsInteger(), other.GetAlpha()));
}
inline ColourRGBA AlphaBlend(ColourRGBA fore, ColourRGBA back, unsigned int alpha) noexcept {
    return ColourRGBA(simd::fixed::Mix(fore.AsInteger(), back.AsInteger(), static_cast<uint16_t>(alpha)));
}
]=])
elseif(name STREQUAL "PlatWin.h")
  if(NOT MULTIPAD4_SIMD STREQUAL "SSE4.2")
    scintilla_range("#if NP2_USE_AVX2\nstatic_assert(sizeof(PRectangle)" "constexpr POINT POINTFromPoint(" [=[
inline PRectangle PRectangleFromRectEx(RECT rc) noexcept {
    return simd::fixed::Coordinates<PRectangle, double, int32_t>(rc);
}
inline RECT RectFromPRectangleEx(PRectangle prc) noexcept {
    return simd::fixed::Coordinates<RECT, int32_t, double>(prc);
}
]=])
  endif()
  scintilla_range("#if NP2_USE_SSE2\nstatic_assert(sizeof(Point)" "extern HINSTANCE hinstPlatformRes;" [=[
inline POINT POINTFromPointEx(Point point) noexcept {
    return simd::fixed::Coordinates<POINT, int32_t, double>(point);
}
inline Point PointFromPOINTEx(POINT point) noexcept {
    return simd::fixed::Coordinates<Point, double, int32_t>(point);
}
]=])
elseif(name STREQUAL "SurfaceD2D.cxx")
  if(NOT MULTIPAD4_SIMD STREQUAL "SSE4.2")
    scintilla_range("#if NP2_USE_AVX2\nstatic_assert(sizeof(PRectangle)" "constexpr D2D1_POINT_2F DPointFromPoint(" [=[
inline D2D1_RECT_F RectangleFromPRectangleEx(PRectangle prc) noexcept {
    return simd::fixed::Coordinates<D2D1_RECT_F, float, double>(prc);
}
]=])
  endif()
  scintilla_range("#if NP2_USE_SSE2\nstatic_assert(sizeof(Point)" "constexpr unsigned int SupportsD2D" [=[
inline D2D1_POINT_2F DPointFromPointEx(Point point) noexcept {
    return simd::fixed::Coordinates<D2D1_POINT_2F, float, double>(point);
}
]=])
  scintilla_range("#if NP2_USE_SSE2\nstatic_assert(sizeof(D2D_COLOR_F)" "constexpr D2D1_RECT_F RectangleInset" [=[
inline D2D_COLOR_F ColorFromColourAlpha(ColourRGBA colour) noexcept {
    return std::bit_cast<D2D_COLOR_F>(simd::fixed::Normalized(colour.AsInteger()));
}
]=])
elseif(name STREQUAL "SurfaceGDI.cxx")
  scintilla_range("#if NP2_USE_AVX2\ninline __m128i RGBQuadMultiplied" "// DIBSection is bitmap" "")
  # The existing GDI gradient won all 11 paired batches on both baseline compilers (docs/performance/HIGHWAY.md).
  if(NOT (MSVC AND CMAKE_CXX_COMPILER_ID MATCHES "^(Clang|IntelLLVM)$" AND MULTIPAD4_SIMD STREQUAL "SSE4.2"))
    scintilla_range("#if NP2_USE_AVX2\ninline DWORD Proportional" "DWORD GradientValue(" [=[
inline DWORD Proportional(ColourRGBA a, ColourRGBA b, XYPOSITION t) noexcept {
    return simd::fixed::Gradient(a.AsInteger(), b.AsInteger(), static_cast<float>(t));
}
]=])
  endif()
  scintilla_range("constexpr DWORD valEmpty = 0;\n#if NP2_USE_AVX2" "// Draw a framed rectangle" [=[
constexpr DWORD valEmpty = 0;
            const uint32_t rgba[] = {fillStroke.fill.colour.AsInteger(), fillStroke.stroke.colour.AsInteger()};
            uint32_t bgra[2];
            simd::Premultiply(reinterpret_cast<uint8_t*>(bgra), reinterpret_cast<const uint8_t*>(rgba), 2);
            const DWORD valFill = bgra[0], valOutline = bgra[1];
            ]=])
  if(NOT MULTIPAD4_SIMD STREQUAL "SSE4.2")
    scintilla_range("#if NP2_USE_AVX2\n\tconst __m128i i32x4 = _mm_load_si128" "\n}\n" [=[
    const std::array<int32_t,4> values{tm.tmAscent, tm.tmDescent, tm.tmInternalLeading, tm.tmHeight};
    return simd::fixed::Coordinates<FontMetrics, double, int32_t>(values);]=])
  endif()
  string(PREPEND text "#include \"highway/Storage.h\"\n")
endif()
