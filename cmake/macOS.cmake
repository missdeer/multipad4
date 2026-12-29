include(CTest)
include(FetchContent)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_OBJCXX_STANDARD 20)
set(CMAKE_Swift_LANGUAGE_VERSION 5)

# The notepad4 fork has no Cocoa view. Use upstream for the view and editor
# core, but keep the same lexer implementations and language data as Windows.
FetchContent_Declare(scintilla
  URL https://www.scintilla.org/scintilla557.tgz
  URL_HASH SHA256=b37e1a239ff8c77cebd72db6ce25264b35cbecbbffad60f9ce7e838f5195a21e)
FetchContent_MakeAvailable(scintilla)
set(sci "${scintilla_SOURCE_DIR}")
set(np "${PROJECT_SOURCE_DIR}/3rdparty/notepad4-scintilla/scintilla")
file(GLOB core "${sci}/src/*.cxx" "${sci}/cocoa/*.mm")
add_library(cocoa_editor STATIC ${core})
target_include_directories(cocoa_editor PUBLIC "${sci}/include" "${sci}/cocoa" PRIVATE "${sci}/src")
target_compile_options(cocoa_editor PRIVATE "$<$<COMPILE_LANGUAGE:OBJCXX>:-fobjc-arc>")
target_link_libraries(cocoa_editor PUBLIC "-framework Cocoa" "-framework QuartzCore" "-framework CoreText")

file(GLOB lexers CONFIGURE_DEPENDS "${np}/lexers/*.cxx" "${np}/lexlib/*.cxx")
add_library(mac_lexers STATIC plugins/WebTools/EditCodeFormat.cpp ${lexers} "${np}/win32/LaTeXInput.cxx")
set_source_files_properties("${np}/win32/LaTeXInput.cxx" PROPERTIES COMPILE_OPTIONS "-include;stddef.h")
# Isolate the fork's incompatible ILexer5 and IDocument interfaces.
target_compile_definitions(mac_lexers PRIVATE Scintilla=NPScintilla)
# WordList uses only NP2_USE_AVX2 from the MSVC intrinsics header.
configure_file(cmake/macOS/VectorISA.h "${PROJECT_BINARY_DIR}/portable/VectorISA.h" COPYONLY)
target_include_directories(mac_lexers PRIVATE "${PROJECT_BINARY_DIR}/portable" "${np}/include" "${np}/lexlib")

target_sources(cocoa_editor PRIVATE macOS/WebFormat.mm macOS/LexerBridge.cpp macOS/Store.mm macOS/PosixFile.cpp macOS/RegionSearch.cpp src/LazyDocument.cpp)
set_source_files_properties(macOS/RegionSearch.cpp PROPERTIES INCLUDE_DIRECTORIES "${np}/include")
target_include_directories(cocoa_editor PRIVATE src macOS "${PROJECT_BINARY_DIR}/portable" "${np}/..")
target_link_libraries(cocoa_editor PUBLIC mac_lexers)

set(mac_icon "${PROJECT_BINARY_DIR}/MultiPad4.icns")
add_custom_command(OUTPUT "${mac_icon}"
  COMMAND /usr/bin/sips -s format icns "${PROJECT_SOURCE_DIR}/res/MultiPad4.ico" --out "${mac_icon}"
  DEPENDS res/MultiPad4.ico VERBATIM)
configure_file("${np}/../Notepad4-License.txt" "${PROJECT_BINARY_DIR}/Lexer-Notepad4-License.txt" COPYONLY)
configure_file("${np}/License.txt" "${PROJECT_BINARY_DIR}/Lexer-License.txt" COPYONLY)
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
set(mac_resources "${PROJECT_BINARY_DIR}/Codecs.csv" config/Hanja.txt config/Unicode-License.txt config/CodePages.bin config/ICU-Data-License.txt config/languages/default.xml config/NOTEPAD4-LICENSE.txt
  "${PROJECT_BINARY_DIR}/Lexer-Notepad4-License.txt" "${PROJECT_BINARY_DIR}/Lexer-License.txt"
  config/NOTEPADPLUSPLUS-LICENSE.txt plugins/LSPClient/servers.example.json
  LICENSE THIRD_PARTY.md "${sci}/License.txt" "${mac_icon}")
file(GLOB themes CONFIGURE_DEPENDS "config/themes/*.xml")
set_source_files_properties(${mac_resources} PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(${themes} PROPERTIES MACOSX_PACKAGE_LOCATION Resources/themes)
file(GLOB mac_sources CONFIGURE_DEPENDS "macOS/*.swift")
function(mac_app target entry)
  add_executable(${target} MACOSX_BUNDLE macOS/Bridge.m ${entry} ${mac_sources} ${mac_resources} ${themes})
  target_compile_options(${target} PRIVATE "$<$<COMPILE_LANGUAGE:Swift>:-parse-as-library;-import-objc-header;${PROJECT_SOURCE_DIR}/macOS/Bridge.h>")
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
    MACOSX_BUNDLE_INFO_PLIST "${PROJECT_SOURCE_DIR}/macOS/Info.plist.in"
    MACOSX_BUNDLE_GUI_IDENTIFIER "io.github.missdeer.${target}")
endfunction()
mac_app(multipad4 macOS/Main/Start.swift)
set_target_properties(multipad4 PROPERTIES OUTPUT_NAME MultiPad4)
if(BUILD_TESTING)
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
