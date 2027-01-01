include(CTest)
include(FetchContent)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_Swift_LANGUAGE_VERSION 5)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(cmake/Highway.cmake)
add_library(multipad_simd STATIC src/highway/Text.cpp)
target_include_directories(multipad_simd PUBLIC src)
target_link_libraries(multipad_simd PRIVATE hwy)

# Use the same instrumented core and lexer sources on both platforms.
set(SCI_ROOT "${PROJECT_SOURCE_DIR}/3rdparty/notepad4-scintilla/scintilla")
set(SCI_VARIANT mac_lexers)
file(GLOB SCI_SOURCES CONFIGURE_DEPENDS "${SCI_ROOT}/lexers/*.cxx")
include(cmake/ScintillaInstrumentation.cmake)
list(REMOVE_ITEM SCI_SOURCES ${SCI_CORE_SOURCES})
add_library(mac_lexers STATIC plugins/WebTools/EditCodeFormat.cpp ${SCI_SOURCES} "${SCI_ROOT}/win32/LaTeXInput.cxx")
set_source_files_properties("${SCI_ROOT}/win32/LaTeXInput.cxx" PROPERTIES COMPILE_OPTIONS "-include;stddef.h")
target_include_directories(mac_lexers PRIVATE cmake/macOS "${SCI_LEXLIB_DIR}" "${SCI_ROOT}/include")
target_link_libraries(mac_lexers PRIVATE multipad_simd)

add_library(cocoa_editor STATIC ${SCI_CORE_SOURCES}
  src/macOS/Cocoa/InfoBar.mm src/macOS/Cocoa/MetalLayer.mm src/macOS/Cocoa/PlatCocoa.mm src/macOS/Cocoa/ScintillaCocoa.mm src/macOS/Cocoa/ScintillaView.mm
  src/macOS/FileScans.mm src/macOS/WebFormat.mm src/macOS/LaTeX.cpp src/macOS/Store.mm src/macOS/PosixFile.cpp src/macOS/RegionSearch.cpp
  src/macOS/RecentFiles.mm
  src/LazyDocument.cpp src/ScintillaHost.cpp)
target_include_directories(cocoa_editor PRIVATE cmake/macOS "${SCI_INSTRUMENTED_DIR}" "${SCI_LEXLIB_DIR}" src/macOS
  PUBLIC "${sci_api}" "${SCI_ROOT}/include" src/macOS/Cocoa)
set_source_files_properties("${SCI_INSTRUMENTED_DIR}/Document.cxx" PROPERTIES COMPILE_DEFINITIONS BOOST_REGEX_STANDALONE)
target_compile_options(cocoa_editor PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
target_link_libraries(cocoa_editor PUBLIC mac_lexers "-framework Cocoa" "-framework Metal" "-framework QuartzCore" "-framework CoreText"
  PRIVATE multipad_simd hwy)

set(mac_icon "${PROJECT_BINARY_DIR}/MultiPad4.icns")
add_custom_command(OUTPUT "${mac_icon}"
  COMMAND /usr/bin/sips -s format icns "${PROJECT_SOURCE_DIR}/res/MultiPad4.ico" --out "${mac_icon}"
  DEPENDS res/MultiPad4.ico VERBATIM)
configure_file("${SCI_ROOT}/../Notepad4-License.txt" "${PROJECT_BINARY_DIR}/Lexer-Notepad4-License.txt" COPYONLY)
configure_file("${SCI_ROOT}/License.txt" "${PROJECT_BINARY_DIR}/Lexer-License.txt" COPYONLY)
# Generate the catalogue from the same aliases as the Windows file layer.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${PROJECT_SOURCE_DIR}/src/FileEncodingAliases.inc")
file(STRINGS "${PROJECT_SOURCE_DIR}/src/FileEncodingAliases.inc" alias_lines)
set(codec_list "")
foreach(line IN LISTS alias_lines)
  if(line MATCHES "0x10000 [+] ([0-9]+|CP_UTF7)[)], \"([^\"]+)\"")
    set(number "${CMAKE_MATCH_1}")
    set(aliases "${CMAKE_MATCH_2}")
    if(number STREQUAL "CP_UTF7")
      set(number 65000)
    endif()
    string(APPEND codec_list "${number},${aliases}\n")
  endif()
endforeach()
file(CONFIGURE OUTPUT "${PROJECT_BINARY_DIR}/Codecs.csv" CONTENT "@codec_list@" @ONLY)
file(GLOB cocoa_images CONFIGURE_DEPENDS "src/macOS/Cocoa/res/*.png")
set(mac_resources ${cocoa_images} "${PROJECT_BINARY_DIR}/Codecs.csv" config/Hanja.txt config/Unicode-License.txt config/CodePages.bin config/ICU-Data-License.txt config/languages/default.xml config/NOTEPAD4-LICENSE.txt
  "${PROJECT_BINARY_DIR}/Lexer-Notepad4-License.txt" "${PROJECT_BINARY_DIR}/Lexer-License.txt"
  config/NOTEPADPLUSPLUS-LICENSE.txt plugins/LSPClient/servers.example.json
  "${PROJECT_BINARY_DIR}/Highway.License.txt" LICENSE THIRD_PARTY.md src/macOS/Cocoa/License.txt "${mac_icon}")
file(GLOB themes CONFIGURE_DEPENDS "config/themes/*.xml")
set_source_files_properties(${mac_resources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${themes} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/themes)
file(GLOB mac_sources CONFIGURE_DEPENDS "src/macOS/*.swift")
function(mac_app target entry)
  add_executable(${target} MACOSX_BUNDLE src/macOS/Bridge.m ${entry} ${mac_sources} ${mac_resources} ${themes})
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:Swift>:-parse-as-library;-import-objc-header;${PROJECT_SOURCE_DIR}/src/macOS/Bridge.h>")
  # Ninja's Swift link driver otherwise defaults to the host OS version.
  if(CMAKE_GENERATOR MATCHES "Ninja" AND CMAKE_OSX_DEPLOYMENT_TARGET)
    set(cpu "${CMAKE_SYSTEM_PROCESSOR}")
    if(CMAKE_OSX_ARCHITECTURES)
      set(cpu "${CMAKE_OSX_ARCHITECTURES}")
    endif()
    target_compile_options(${target} PRIVATE
      "$<$<COMPILE_LANGUAGE:Swift>:-target;${cpu}-apple-macosx${CMAKE_OSX_DEPLOYMENT_TARGET}>")
  endif()
  target_link_libraries(${target} PRIVATE cocoa_editor "-liconv")
  set_target_properties(${target} PROPERTIES LINKER_LANGUAGE Swift
    MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/src/macOS/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.missdeer.${target}")
endfunction()
mac_app(multipad4 src/macOS/Main/Start.swift)
set_target_properties(multipad4 PROPERTIES OUTPUT_NAME MultiPad4)
if(BUILD_TESTING)
  add_executable(simd_tests tests/macOS/SimdTests.cpp)
  target_include_directories(simd_tests PRIVATE cmake/macOS "${SCI_LEXLIB_DIR}")
  target_link_libraries(simd_tests PRIVATE mac_lexers multipad_simd hwy)
  add_test(NAME simd_boundaries COMMAND simd_tests)
  add_executable(metal_tests MACOSX_BUNDLE tests/macOS/MetalTests.mm ${cocoa_images})
  target_compile_options(metal_tests PRIVATE -fobjc-arc)
  target_link_libraries(metal_tests PRIVATE cocoa_editor)
  add_test(NAME macos_metal COMMAND metal_tests)
  set_tests_properties(macos_metal PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
  mac_app(multipad4-tests tests/macOS/Tests.swift)
  add_test(NAME fileio_roundtrip COMMAND multipad4-tests files)
  add_test(NAME editor_integration COMMAND multipad4-tests editor)
  add_test(NAME macos_print COMMAND multipad4-tests print)
  add_test(NAME macos_windows COMMAND multipad4-tests windows)
  add_test(NAME macos_tools COMMAND multipad4-tests tools)
  add_test(NAME macos_large_file COMMAND multipad4-tests large)
  set_tests_properties(macos_windows PROPERTIES TIMEOUT 45)
  set_tests_properties(macos_large_file PROPERTIES TIMEOUT 30)
endif()

# Swift's Ninja driver places dependency files alongside the executable.
install(DIRECTORY "$<TARGET_BUNDLE_DIR:multipad4>" DESTINATION .
  USE_SOURCE_PERMISSIONS PATTERN "*.d" EXCLUDE)
install(CODE "
  set(resources \"\${CMAKE_INSTALL_PREFIX}/MultiPad4.app/Contents/Resources\")
  include(\"${PROJECT_SOURCE_DIR}/cmake/macOS/CheckResources.cmake\")
")
