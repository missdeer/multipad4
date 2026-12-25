# Highway ASCII experiment (#310)

> Historical baseline. See [the production Highway migration](HIGHWAY.md) for the current paths and measurements.

Keep the current `simd::IsAscii` in the editor. This experiment compares it
with one dynamically dispatched scan in `simd_tests`. The release matrix,
package contents and updater remain unchanged. The existing UTF-8 dispatch
and EOL decisions are documented in [the ISA assessment](ISA_ASSESSMENT.md).

## Reproduction

Use a Windows x64 developer shell for the compiler under test. For clang-cl
use `clang-cl` for C and C++, and `llvm-rc` for resources. For Intel oneAPI
initialize its compiler environment and use `icx` for C and C++.
Use a separate build directory per toolchain.

```powershell
cmake -S . -B out/ascii -G Ninja -DCMAKE_C_COMPILER=cl -DCMAKE_CXX_COMPILER=cl -DCMAKE_RC_COMPILER=rc -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON -DMULTIPAD4_SIMD=SSE4.2 -DMULTIPAD4_TEST_HIGHWAY=ON
cmake --build out/ascii --target simd_tests
ctest --test-dir out/ascii --verbose --no-tests=error -R '^simd_boundaries$'
.\out\ascii\simd_tests.exe --benchmark-ascii > samples.csv
```

The option defaults to off. Only the comparison fetches [Highway 1.4.0](../../cmake/Highway.cmake)
and links its static library. For an offline build, extract the same verified
archive and pass `-DFETCHCONTENT_SOURCE_DIR_HIGHWAY=<absolute path>`.
Keep the generated `Highway.License.txt` with the test executable if sharing it.
The SSE4.2 CI jobs run the correctness check in a separate build from packaging.

## What the check exercises

The first empty scan triggers dispatch before querying capabilities. The
test records the generated and CPU/OS masks and checks the selected target
against the first supported implementation in Highway's priority order.
Only the intersection of generated and supported targets is forced. For each,
the test checks the dispatched target and compares the answer with
`std::all_of` and the existing scan. The same suite covers null empty input,
both guard-page edges, every length through 512, arbitrary bytes, a final
high bit, mixed newline data and truncated UTF-8.

The kernel only loads complete unaligned vectors and handles the remaining
bytes individually. The existing `CheckUTF7` wrapper still handles its own
padding contract. Both Highway and its consumer define `HWY_DISABLE_PCLMUL_AES`
so the SSE4 target requires neither optional extension. CPU and OS state
checks are Highway's, including XCR0 for AVX2 and AVX-512. MSVC's upstream
AVX3 exclusion is intact.

## Local observations

Source base `b7e500047364a92f434f474c4fddd315b6c65c6c` with this experiment.
Windows 11 Pro 10.0.26300, Intel Core i9-12900HK. The local wrappers used
`MULTIPAD4_BUILD_CONFIGURATION=Release`, SSE4.2, IPO off, the verified local
archive and the comparison option above. All three logged CPU/OS support
for AVX2, SSE4, SSSE3, SSE2, EMU128 and SCALAR.

| Compiler | Generated and exercised | Generated but unavailable | Selected |
| --- | --- | --- | --- |
| MSVC 19.44.35228 | AVX2, SSE4, SSSE3, SSE2 | None | AVX2 |
| clang-cl 24.0.0git | AVX2, SSE4 | AVX3, AVX3_DL, AVX3_ZEN4, AVX3_SPR, AVX10_2 | AVX2 |
| ICX 2026.2.0 | AVX2, SSE4 | AVX3, AVX3_DL, AVX3_ZEN4, AVX3_SPR, AVX10_2 | AVX2 |

For each compiler, `llvm-objdump --demangle --disassemble` showed AVX
instructions only in the target-specific `N_AVX*` symbols of the new
`HighwayAscii.cpp` object. No AVX, AES or PCLMUL instructions were found in
the `SimdTests.cpp` or `hwy/targets.cc` objects. The generated build graph
does not link Highway into any editor, plugin or registry helper target.

## Paired results

Each executable called both implementations on the same resident input in
alternating order over nine samples. CSV `highway=0` is the existing
`simd::IsAscii` and `1` the dynamic candidate. Corpus IDs 0, 1 and 2 select
the [shared ASCII, mixed UTF-8 and random recipes](../../tools/isa-benchmark/Corpus.h).
Each sample averages 8,192 calls, or eight for ASCII scans of 1 MiB or more.
Every result sum must match the scalar answer. The initial experiment used
only eight calls even for large inputs rejected in the first bytes. Some of
those samples fell below clock resolution. The linked rerun corrects this.

Warm ASCII scans in nanoseconds per call, median / maximum of nine averages.
The maximum describes variation between batches, not individual-call latency.

| Compiler | Bytes | Existing | Highway |
| --- | ---: | ---: | ---: |
| MSVC | 31 | 16.04 / 16.05 | 31.69 / 32.62 |
| MSVC | 4,096 | 117.42 / 124.60 | 213.97 / 309.79 |
| MSVC | 1,048,576 | 32,037.5 / 33,550 | 56,562.5 / 58,800 |
| MSVC | 16,777,216 | 863,500 / 953,500 | 1,286,680 / 1,519,090 |
| clang-cl | 31 | 13.84 / 14.04 | 32.06 / 33.03 |
| clang-cl | 4,096 | 89.01 / 109.20 | 122.35 / 123.79 |
| clang-cl | 1,048,576 | 26,675 / 26,837.5 | 29,612.5 / 60,275 |
| clang-cl | 16,777,216 | 785,875 / 1,021,550 | 898,938 / 1,110,140 |
| ICX | 31 | 15.65 / 24.99 | 15.94 / 15.95 |
| ICX | 4,096 | 96.59 / 115.99 | 127.41 / 174.22 |
| ICX | 1,048,576 | 33,962.5 / 45,887.5 | 33,900 / 36,162.5 |
| ICX | 16,777,216 | 879,338 / 1,130,760 | 880,325 / 987,925 |

The prototype regressed several sizes, including 1 MiB on MSVC and
clang-cl. ICX's 1 and 16 MiB results were close. The prototype handles one
vector per iteration and uses a scalar tail. These measurements compare
whole implementations and cannot isolate dispatch cost.

| Samples | First empty dispatch (ns, single observation) | Test EXE bytes | Observed process peak working set (bytes) | Incremental build (s) | EXE SHA-256 |
| --- | ---: | ---: | ---: | ---: | --- |
| [MSVC](isa-highway-ascii/msvc.csv) | 8,200 | 73,216 | 22,499,328 | 9.78 | `f855debf8d83db1adad30abd8e80d82d5114dff1402d2d96d7304a350f9dff36` |
| [clang-cl](isa-highway-ascii/clang-cl.csv) | 14,400 | 87,040 | 22,503,424 | 14.73 | `32c5b63bbfe7745921ca9064c3f7cbb609fec8c5e406929231ac583257757b7d` |
| [ICX](isa-highway-ascii/oneapi.csv) | 10,200 | 124,928 | 22,552,576 | 14.50 | `0c20649dcedd936ea538c1d48ce9bfb0818767d8ed80f916d94b02ead5195c38` |

The process peak includes both implementations and corpus creation.
Build times include the local wrapper and recompiling both test sources.
No ZIP was created for this test-only target.

These are kernel checks on one CPU. Forcing a lower supported target does
not exercise boot on a machine lacking AVX2, AES or PCLMUL. Native baseline,
AVX-512 and AMD checks, end-to-end comparisons and upgrade rehearsals remain
open. No release channel decision follows from this experiment.
