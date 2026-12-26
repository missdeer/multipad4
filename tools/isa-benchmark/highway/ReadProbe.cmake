# Opt-in comparison for local experiments in a disposable build tree.
function(enable_read_probe)
  set(probe "${CMAKE_CURRENT_FUNCTION_LIST_DIR}")
  get_filename_component(name "${CMAKE_BINARY_DIR}" NAME)
  set(comparison "${probe}/${name}")
  if(NOT EXISTS "${comparison}/before.lib")
    message(FATAL_ERROR "Build the comparison for ${name} first")
  endif()
  set_source_files_properties(src/highway/Text.cpp PROPERTIES COMPILE_DEFINITIONS
    "IsAscii=HighwayAscii;IsValidUtf8=HighwayUtf8;AnalyzeLineEndings=HighwayEol;DetectIndentation=HighwayIndentation;DetectUtf16=HighwayUtf16")
  target_sources(multipad_simd PRIVATE "${probe}/ReadProbe.cpp")
  target_include_directories(multipad_simd PRIVATE "${comparison}")
  target_link_libraries(multipad_simd PRIVATE "${comparison}/before.lib")

  # Link private copies into the probe only. The production library stays untouched.
  set(core "${CMAKE_BINARY_DIR}/framework-compat/notepad4_scintilla/ScintillaCore")
  foreach(file ViewStyle PositionCache)
    file(READ "${core}/${file}.cxx" body)
    string(REPLACE "simd::fixed::Widths(positions)" "layout::Widths(positions)" body "${body}")
    string(REPLACE "simd::LayoutAscii(sv)" "layout::Ascii(sv)" body "${body}")
    string(REPLACE "simd::MeasurePositions(" "layout::Fill(" body "${body}")
    file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/${file}.cxx" CONTENT "#include \"Layout.h\"\n${body}" @ONLY)
  endforeach()
  add_executable(layout "${probe}/Layout.cpp" src/ScintillaHost.cpp
    "${CMAKE_BINARY_DIR}/ViewStyle.cxx" "${CMAKE_BINARY_DIR}/PositionCache.cxx")
  target_include_directories(layout PRIVATE "${probe}" "${comparison}"
    "$<TARGET_PROPERTY:notepad4_scintilla,INCLUDE_DIRECTORIES>")
  target_compile_definitions(layout PRIVATE "$<TARGET_PROPERTY:notepad4_scintilla,COMPILE_DEFINITIONS>")
  target_link_libraries(layout PRIVATE notepad4_scintilla multipad_simd hwy comctl32)

  # Override just Document.o for the original brace scan, keeping the current storage and test fixture.
  file(READ "${CMAKE_BINARY_DIR}/framework-compat/notepad4_scintilla_tests/ScintillaCore/Document.cxx" document)
  set(current "Sci::Position depth = 1;\n#include \"ScintillaBrace.inc\"")
  string(FIND "${document}" "${current}" index)
  if(index LESS 0)
    message(FATAL_ERROR "Missing brace probe anchor")
  endif()
  string(REPLACE "${current}" "#include \"before/Brace.inc\"" document "${document}")
  file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/Document.cxx"
    CONTENT "#include \"before/SimdUtf8.h\"\n#include <immintrin.h>\n${document}" @ONLY)
  add_executable(brace-original tests/LiteralSearchTests.cpp src/ScintillaHost.cpp "${CMAKE_BINARY_DIR}/Document.cxx")
  target_include_directories(brace-original PRIVATE "${comparison}" "$<TARGET_PROPERTY:notepad4_scintilla_tests,INCLUDE_DIRECTORIES>")
  target_compile_definitions(brace-original PRIVATE "$<TARGET_PROPERTY:notepad4_scintilla_tests,COMPILE_DEFINITIONS>")
  target_link_libraries(brace-original PRIVATE notepad4_scintilla_tests comctl32 psapi)
endfunction()
cmake_language(DEFER CALL enable_read_probe)
