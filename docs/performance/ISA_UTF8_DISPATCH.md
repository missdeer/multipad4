# UTF-8 runtime dispatch experiment (#181)

This change reuses the existing notepad4/Zach Wegner AVX2 UTF-8 validator in a
separate translation unit. The default application remains SSE4.2. A cached
CPUID and Windows enabled-XSTATE check selects AVX2 for chunks of at least 128
bytes; shorter inputs and unsupported machines retain the original validator.
The public API and the 16 MiB, code-point-aligned chunking contract are unchanged.
FileIO strict decoding and FileReplace UTF-8 eligibility checks are consumers.
The new kernel preserves its upstream license, tail buffer, and guarded loads.

## Candidate assessment

| Candidate | Evidence and decision |
| --- | --- |
| UTF-8 validation | Existing disabled-by-default AVX2 implementation was selected by the whole-program ISA macro. Extract and dispatch it without raising the application's CPU baseline. Compare both paths against strict Windows decoding, including invalid input and inaccessible pages. |
| UTF-8/UTF-16 conversion and byte swap | Keep existing FileIO conversion and fidelity contracts. No matched end-to-end evidence justifies replacing those paths in this patch. |
| MeasureUtf8 | Already uses 16-byte SIMD classification/popcount, with sequential tab-column semantics. Keep it; wider vectors need a separate benchmark including tabs and split buffers. |
| Forward/reverse/ASCII-folded search | FileSearch and LazySearch already use STL find/rfind on prepared views. Do not assume these are scalar. Generated-code and whole-search comparison remains outstanding. |
| Newline scan | Existing SimdText vector implementations and guard-page/EOL tests remain in use. No additional dispatch added without a matched end-to-end gain. |
| Base64/Hex | Capacity improvement is independently tracked in #209. No new SIMD dependency or kernel added here. |
| HTML escaping | WebTools uses a length-changing entity mapper. Allocation and expansion costs need measurement before introducing a SIMD path. |
| Style interleaving and bitmap alpha | Preserve existing renderer and SimdGraphics SSE implementations and alpha rounding. No measured UI bottleneck warrants another kernel in this patch. |
| AVX-512 | Unavailable on the i9-12900HK test machine (XCR0=7). No AVX-512 runtime or performance result is claimed. |

The wider #181 acceptance remains open: other candidate measurements, AVX-512
hardware validation, and end-to-end UI latency/peak-memory comparisons are not
completed by this focused kernel change.

## Reproduction and verification

Baseline source: `ad74e90`, whose UTF-8 implementation matches the original
`8572965` snapshot for these paths. Candidate: the source files in this commit.
Windows x64, Intel Core i9-12900HK, MSVC 19.44.35228 (tool directory
14.44.35207), C++20, RelWithDebInfo `/O2 /Ob1 /DNDEBUG /MD /Zi`.
The rest of the probe uses `/arch:SSE4.2`; only SimdUtf8Avx2 uses `/arch:AVX2`.

The paired probe links the unchanged baseline test hook and production dispatch
in the same executable. It constructs deterministic all-ASCII and mixed Chinese
UTF-8 buffers (six UTF-8 bytes every eight bytes), then alternates the two paths
in opposite orders over nine samples. Each iteration verifies successful
validation. Repetitions are 8192 through 4096 bytes, 32 at 1 MiB and four at
16 MiB. Inputs stay resident; these are warm in-memory kernel measurements,
not disk-cold or whole-plugin/application measurements. The process working-set
high-water mark includes both paths and is not a per-path memory comparison.

Required checks: wrapper configure/build; complete CTest; clang-format on changed
ranges and new files; repository-configured clang-tidy; four separate C++ Core
Guidelines chapter passes, plus Enum/A/NR coverage. No source findings remained.
The simd_boundaries test checks direct AVX2, forced baseline, and dispatch against
strict Windows decoding, including short/unaligned/guard-page/invalid sequences,
16 MiB chunk crossing, and simulated missing CPUID/OS state bits.

## Paired results

Raw samples: [paired.csv](isa-utf8/paired.csv), with `variant=0` the forced
baseline and `variant=1` production dispatch. Measurements were taken after
compilation and other test suites stopped. Median nanoseconds per validation:

| Bytes | Corpus | Baseline | Dispatch |
| --- | --- | ---: | ---: |
| 64 | ASCII | 16.63 | 16.99 |
| 64 | Mixed | 29.63 | 29.38 |
| 128 | ASCII | 20.04 | 19.26 |
| 128 | Mixed | 39.62 | 33.83 |
| 4096 | ASCII | 195.46 | 111.16 |
| 4096 | Mixed | 543.16 | 267.85 |
| 1048576 | ASCII | 42821.9 | 21475.0 |
| 1048576 | Mixed | 145838.0 | 77921.9 |
| 16777216 | ASCII | 716525.0 | 405175.0 |
| 16777216 | Mixed | 2280920.0 | 1277020.0 |

The process peak working set was 21,852,160 bytes across both paths
([memory.txt](isa-utf8/memory.txt)); no per-path memory improvement is claimed.
The matched warm kernels support retaining dispatch at 128 bytes. They do not
establish application open latency or UI-tail improvements.

Final local validation: wrapper configure/build succeeded; all 63 enabled CTest
tests passed across the full run and isolated retries. The initial full run
passed 61 tests and timed out on editor_integration/editor_without_plugins.
A private-desktop retry failed an INI worker exit-code assertion (line 260,
RuntimeFeatureTests.h); the child did not preserve its specific failure reason.
With other suites stopped, both unchanged tests passed on the native desktop
(49.21 and 41.75 seconds). These intermittent GUI/INI stress failures are
disclosed; their exact cause was not established. SIMD boundaries and file I/O
passed in the complete run. No drag/IME/multi-monitor manual checks were needed
for this nonvisual change; UI latency and AVX-512 hardware tests remain unrun.

The first CI matrix exposed a missing explicit `<cstdint>` include before the
upstream vector header on MinGW GCC/Clang. Adding that include preserves the
measured runtime code; format, tidy, four review passes, wrapper incremental
build and simd/file-I/O tests were repeated for the correction.
