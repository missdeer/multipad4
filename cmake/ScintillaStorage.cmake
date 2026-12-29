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
  string(PREPEND text "#include \"highway/Storage.h\"\n")
  scintilla_range("range_t words = 0;" "char **keywords =" [=[
const size_t words = simd::WordCount(wordlist, slen);
    char * const end = wordlist + slen;
    char *s;
    ]=])
  scintilla_replace("while (static_cast<unsigned char>(*words[i]) == indexChar)"
    "while (i < len && static_cast<unsigned char>(*words[i]) == indexChar)")
  scintilla_replace("lenS + 1 + 32*NP2_USE_AVX2" "lenS + 1")
  scintilla_replace("diff == 0 || diff == static_cast<unsigned char>(marker)" "(!*a || *a == marker) && !*b")
  if(APPLE)
    scintilla_replace("simd::WordCount(wordlist, slen)" "CountKeywordStarts(wordlist, slen)")
    scintilla_range("char *p = list;" "\n\t}\n\n\trange_t len = 0;" "simd::FoldAscii(list, lenS);")
  endif()
elseif(name STREQUAL "CellBuffer.cxx")
  string(PREPEND text "#include \"highway/Storage.h\"\n")
  scintilla_range("// set EditDetectEOLMode()" "// Unicode line endings is not enabled" [=[
if (utf8LineEnds == LineEndType::Default && ptr < end) {
        const auto scan = simd::GetScanners().lines;
        static_assert(PositionBlockSize >= 64);
        while (ptr < end) {
            const size_t count = scan(ptr, end, s, position, positions, PositionBlockSize);
            if (count) {
                plv->InsertLines(lineInsert, positions, count, atLineStart);
                lineInsert += count;
            }
        }
    }
    if (ptr < end) {
        ]=])
  scintilla_replace("position + ptr - s" "position + (ptr - s)")
elseif(name STREQUAL "ScintillaWin.cxx")
  string(PREPEND text "#include \"highway/Storage.h\"\n")
  scintilla_range("// map each character to itself" "constexpr uint32_t minIndex = DBCSIndex"
    "simd::InitFoldingMap(foldingMap, std::size(foldingMap));\n\t")
elseif(name STREQUAL "XPM.cxx")
  string(PREPEND text "#include \"highway/Storage.h\"\n")
  scintilla_range("static_assert(UCHAR_MAX == 255);" "\n}\n\n/// Remove all images."
    "simd::Premultiply(pixelsBGRA, pixelsRGBA, count);")
endif()
