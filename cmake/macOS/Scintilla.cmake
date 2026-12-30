# Generate a C-compatible API for Objective-C and Swift from the same message definitions.
set(sci_api "${PROJECT_BINARY_DIR}/framework-compat/CocoaAPI")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${SCI_ROOT}/include/Scintilla.h")
file(READ "${SCI_ROOT}/include/Scintilla.h" text)
scintilla_range("extern \"C\" {" "// Define uptr_t" "#include <stdint.h>\n#include <stddef.h>\n")
string(REPLACE "#include \"Sci_Position.h\"" [=[
#ifdef __cplusplus
#include "Sci_Position.h"
#else
typedef ptrdiff_t Sci_Position;
typedef size_t Sci_PositionU;
typedef struct SCNotification SCNotification;
typedef struct Sci_NotifyHeader Sci_NotifyHeader;
#endif
]=] text "${text}")
file(CONFIGURE OUTPUT "${sci_api}/Scintilla.h" CONTENT "${text}" @ONLY)

# Applied after the common Highway and editor adaptations, to generated files only.
function(mac_adapt_core)
  if(name MATCHES "^PositionCache[.](h|cxx)$")
    # mmap and array allocation can fail. Let the editor's exception boundary handle errors.
    foreach(signature "LineLayout(Sci::Line lineNumber_, int maxLineLength_)" "Resize(int maxLineLength_)"
                      "Reset(Sci::Line lineNumber_, int maxLineLength_)" "AddLineStart(Sci::Position start)")
      scintilla_replace("${signature} noexcept" "${signature}")
    endforeach()
  endif()
  if(name STREQUAL "ParallelSupport.h")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ParallelSupport.h")
    file(READ "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ParallelSupport.h" text)
  elseif(name STREQUAL "MarginView.cxx")
    scintilla_replace("sprintf(number, " "snprintf(number, sizeof(number), ")
  elseif(name STREQUAL "ViewStyle.cxx")
    # Cocoa uses Technology::Default but Core Text draws fractional advances.
    # Rounding each cell shifts the next style run by the accumulated error.
    scintilla_range("if (technology == Technology::Default" "measurements.aveCharWidth = aveCharWidth;" "")
  elseif(name STREQUAL "EditModel.h")
    scintilla_replace("void *idleTaskTimer;" "mutable IdleDeadline idleTaskTimer;")
  elseif(name STREQUAL "EditModel.cxx")
    scintilla_range("#if _WIN32_WINNT" "SetIdleTaskTime(IdleLineWrapTime);" "hardwareConcurrency = std::max(1u, std::thread::hardware_concurrency());\n\t")
    scintilla_replace("CloseHandle(idleTaskTimer);" "")
    scintilla_range("LARGE_INTEGER dueTime;" "\n}" "idleTaskTimer = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);")
  elseif(name STREQUAL "EditView.cxx" OR name STREQUAL "Editor.cxx")
    if(name STREQUAL "EditView.cxx")
      scintilla_range("#if USE_STD_ASYNC_FUTURE" "return threadCount;" "ParallelLayout(this, threadCount);\n\t\t\t")
      scintilla_replace("void * const idleTaskTimer" "const auto idleTaskTimer")
    else()
      scintilla_range("#if USE_STD_ASYNC_FUTURE" "const uint32_t wrappedBytes =" "ParallelLayout(this, threadCount);\n\t\t")
      scintilla_replace("snapshot->Start(static_cast<HWND>(wMain.GetID()));" "snapshot->Start();")
      # The Cocoa surface measures in points, including on Retina displays.
      scintilla_replace("static_cast<int>(GetDpiForWindow(static_cast<HWND>(wMain.GetID())))" "CocoaPointsPerInch")
    endif()
  elseif(name STREQUAL "BackgroundWrap.h")
    scintilla_replace("#include <objbase.h>" "")
    scintilla_range("void Start(HWND source)" "ViewStyle workerStyles(styles);" [=[
void Start() {
        thread = std::thread([this] {
            try {
                {
                    ]=])
    scintilla_replace("surface->Init(window);" "surface->Init(nullptr);")
    scintilla_range("if (window) DestroyWindow(window);" "done.store(" "")
  elseif(name STREQUAL "PositionCache.h")
    scintilla_replace("std::unique_ptr<int[], HeapPointerFreer>" "std::unique_ptr<int[]>")
    scintilla_range("bool virtualStorage;" "\n\t};" [=[
size_t mappedBytes = 0;
        void operator()(char *ptr) const noexcept {
            if (mappedBytes) munmap(ptr, mappedBytes);
            else free(ptr);
        }]=])
  elseif(name STREQUAL "PositionCache.cxx")
    scintilla_replace("maxLineLength = length;" "")
    scintilla_replace("chars.swap(chars_);" "chars.swap(chars_);\n\t\tmaxLineLength = length;")
    scintilla_range("char *storage = virtualStorage" "chars.swap(chars_);" [=[
char *storage = static_cast<char *>(virtualStorage
            ? mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0)
            : calloc(1, bytes));
        if (!storage || storage == MAP_FAILED) throw std::bad_alloc();
        std::unique_ptr<char[], StorageFreer> chars_(storage, StorageFreer{virtualStorage ? bytes : 0});
        ]=])
    scintilla_replace("HeapPointerFreer::make_unique<int[]>" "std::make_unique<int[]>")
  elseif(name STREQUAL "Document.cxx")
    scintilla_replace("#include <windows.h>" "#include \"CocoaEncoding.h\"")
    # Boost.Regex on Darwin consumes a single 32-bit wchar_t for a non-BMP scalar.
    scintilla_range("const unsigned len = UTF16FromUTF32Character(" "charInfo.lenBytes = charExtracted.widthBytes;"
      "charInfo.buffer[0] = charExtracted.character;\n\t\tcharInfo.lenCharacters = 1;\n\t\t")
    scintilla_replace("::MultiByteToWideChar(dbcsCodePage, 0, charBytes, widthCharBytes, charInfo.buffer, 2)" "DecodeLegacyCharacter(dbcsCodePage, charBytes, widthCharBytes, charInfo.buffer)")
    scintilla_range("const int len = ::MultiByteToWideChar(codePage" "\n}" "return codePage == CpUtf8 ? WStringFromUTF8({pattern, patternLen}) : DecodeLegacyText(codePage, pattern, patternLen);")
    # The bundled Boost subset provides Windows traits only. Match RegionSearch.cpp.
    scintilla_replace("#include <boost/regex.hpp>" "#include <regex>\n#include <boost/regex.hpp>\nusing CocoaRegex = boost::basic_regex<wchar_t, std::regex_traits<wchar_t>>;")
    scintilla_replace("boost::regex_iterator<Iterator>" "boost::regex_iterator<Iterator, wchar_t, std::regex_traits<wchar_t>>")
    scintilla_replace("boost::wregex" "CocoaRegex")
  elseif(name STREQUAL "ScintillaBase.cxx")
    scintilla_replace("if (displayPopupMenu)" "if (displayPopupMenu != PopUp::Never)")
  elseif(name STREQUAL "ScintillaBase.h")
    scintilla_replace("#define SCI_EnablePopupMenu\t0" "#define SCI_EnablePopupMenu\t1")
  endif()
  set(text "${text}" PARENT_SCOPE)
endfunction()
