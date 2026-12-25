include(FetchContent)

# Highway 1.4.0, pinned to the upstream commit and archive bytes.
FetchContent_Declare(highway
  URL https://codeload.github.com/google/highway/legacy.tar.gz/2607d3b5b0113992fe84d3848859eae13b3b52c1
  URL_HASH SHA256=4fa8749ccaf7d47c4a9e0ff635d0347eecf432901c92a131f64e30ff5094c2e9
  SYSTEM)
block()
  # Honor local options even when upstream uses option() or set(... CACHE).
  set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
  set(CMAKE_POLICY_DEFAULT_CMP0126 NEW)
  set(HWY_FORCE_STATIC_LIBS ON)
  set(HWY_ENABLE_CONTRIB OFF)
  set(HWY_ENABLE_EXAMPLES OFF)
  set(HWY_ENABLE_TESTS OFF)
  set(HWY_ENABLE_INSTALL OFF)
  FetchContent_MakeAvailable(highway)
  set_property(DIRECTORY "${highway_SOURCE_DIR}" PROPERTY EXCLUDE_FROM_ALL YES)
  # MultiPad4's SSE4.2 baseline does not require AES or carry-less multiply.
  target_compile_definitions(hwy PUBLIC HWY_DISABLE_PCLMUL_AES)
  configure_file("${highway_SOURCE_DIR}/LICENSE" Highway.License.txt COPYONLY)
endblock()
