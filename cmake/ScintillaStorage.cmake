# Adapt only the generated Scintilla copies. Fail on upstream changes to the safety-critical anchors.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
file(READ "${source}" text)
function(scintilla_replace original replacement)
  string(FIND "${text}" "${original}" match)
  if(match EQUAL -1)
    message(FATAL_ERROR "Review ${name} storage adaptation for ${original}")
  endif()
  string(REPLACE "${original}" "${replacement}" text "${text}")
  set(text "${text}" PARENT_SCOPE)
endfunction()

if(name STREQUAL "WordList.h")
  # Both scalar and vector tokenization accept all bytes above space.
  scintilla_replace("ranges[0x7f - MinIndexChar]" "ranges[256 - MinIndexChar]")
elseif(name STREQUAL "WordList.cxx")
  # Adding -33 also flags 0xA1..0xFF as separators and can underallocate the word pointers.
  scintilla_replace("_mm256_set1_epi8(-(' ' + 1))" "_mm256_set1_epi8(' ')")
  scintilla_replace("_mm256_add_epi8(chunk, space)" "mm256_cmple_epu8(chunk, space)")
  # A difference equal to the marker is a prefix match only at the end of the query.
  scintilla_replace("diff == 0 || diff == static_cast<unsigned char>(marker)" "(!*a || *a == marker) && !*b")
elseif(name STREQUAL "CellBuffer.cxx")
  # Keep the existing per-ISA loops and Unicode tail, but let the caller own and commit each batch.
  string(FIND "${text}" "// set EditDetectEOLMode()" first)
  string(FIND "${text}" "if (nPositions != 0)" last)
  if(first LESS 0 OR last LESS_EQUAL first)
    message(FATAL_ERROR "Review CellBuffer line scanner boundaries")
  endif()
  math(EXPR length "${last} - ${first}")
  string(SUBSTRING "${text}" ${first} ${length} original)
  # Stop before consuming a scalar line break when the output batch is full.
  string(REGEX REPLACE "if \\(nPositions == PositionBlockSize\\) \\{[^}]+\\}" "" scan "${original}")
  string(REPLACE "// skip to line end" "if (nPositions == PositionBlockSize) return nPositions;" scan "${scan}")
  string(REGEX REPLACE "plv->InsertLines\\([^;]+;[ \t\n]+lineInsert \\+= nPositions;[ \t\n]+nPositions = 0;"
    "return nPositions;" scan "${scan}")
  if(scan MATCHES "plv->|lineInsert|atLineStart")
    message(FATAL_ERROR "Unexpected document access in CellBuffer scanner")
  endif()
  # end is the last readable byte, reserved for CRLF lookahead.
  string(REGEX REPLACE "ptr \\+ ([24]?\\*?sizeof\\(__m[0-9]+i\\)) <= end" "end - ptr >= ptrdiff_t(\\1)" scan "${scan}")
  set(scanner [=[
const auto scanLineStarts = [s, end, position, utf8LineEnds = utf8LineEnds, &chBeforePrev, &chPrev, &positions]
		(const char *&ptr) noexcept {
		size_t nPositions = 0;
		@scan@
		return nPositions;
	};
	while (ptr < end) {
		const size_t count = scanLineStarts(ptr);
		if (count) {
			plv->InsertLines(lineInsert, positions, count, atLineStart);
			lineInsert += count;
		}
	}
]=])
  string(CONFIGURE "${scanner}" scanner @ONLY)
  string(FIND "${text}" "const uint8_t ch = *end;" tail)
  if(tail LESS last)
    message(FATAL_ERROR "Review CellBuffer line scanner tail")
  endif()
  math(EXPR length "${tail} - ${first}")
  string(SUBSTRING "${text}" ${first} ${length} original)
  scintilla_replace("size_t nPositions = 0;" "")
  scintilla_replace("${original}" "${scanner}")
  scintilla_replace("position + ptr - s" "position + (ptr - s)")
elseif(name STREQUAL "XPM.cxx")
  # Convert full AVX2 groups, then reuse the SSE2 one-pixel loop for the remainder.
  foreach(type __m128i uint32_t)
    scintilla_replace("count /= (sizeof(${type}) / bytesPerPixel);\n\t${type} *pbgra = reinterpret_cast<${type} *>(pixelsBGRA);\n\tconst ${type} *prgba = reinterpret_cast<const ${type} *>(pixelsRGBA);" "")
  endforeach()
  scintilla_replace("for (size_t i = 0; i < count; i++, pbgra++) {\n\t\t__m256i i16x16Color = unpack_color_epi16_avx2_ptr128(prgba++);"
    "for (; count >= 4; count -= 4, pixelsRGBA += 16, pixelsBGRA += 16) {\n\t\t__m256i i16x16Color = _mm256_cvtepu8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(pixelsRGBA)));")
  scintilla_replace("_mm_storeu_si128(pbgra," "_mm_storeu_si128(reinterpret_cast<__m128i *>(pixelsBGRA),")
  scintilla_replace("// end of NP2_USE_AVX2\n#elif NP2_USE_SSE2" "// end of NP2_USE_AVX2\n#endif\n#if NP2_USE_SSE2")
  scintilla_replace("for (size_t i = 0; i < count; i++, pbgra++) {\n\t\tconst uint32_t rgba = bswap32(*prgba++);"
    "for (; count; --count, pixelsRGBA += 4, pixelsBGRA += 4) {\n\t\tuint32_t pixel;\n\t\tmemcpy(&pixel, pixelsRGBA, sizeof(pixel));\n\t\tconst uint32_t rgba = bswap32(pixel);")
  scintilla_replace("*pbgra = (color | (rgba << 24));" "pixel = color | (rgba << 24);\n\t\tmemcpy(pixelsBGRA, &pixel, sizeof(pixel));")
elseif(name STREQUAL "PlatWin.h" OR name STREQUAL "SurfaceD2D.cxx")
  # By-value rectangles and Win32 structures do not promise 16/32-byte alignment.
  scintilla_replace("_mm256_load_pd(" "_mm256_loadu_pd(")
  if(name STREQUAL "PlatWin.h")
    scintilla_replace("_mm_load_si128(" "_mm_loadu_si128(")
  endif()
elseif(name STREQUAL "SurfaceGDI.cxx")
  scintilla_replace("_mm_load_si128(" "_mm_loadu_si128(")
  scintilla_replace("*(reinterpret_cast<const __m128i *>(&fillStroke))" "_mm_loadu_si128(reinterpret_cast<const __m128i *>(&fillStroke))")
endif()
