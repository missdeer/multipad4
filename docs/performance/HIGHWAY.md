# Production Highway migration ([#315](https://github.com/missdeer/multipad4/issues/315))

[Earlier inventory](ISA_CHANNELS.md) · [Storage assumptions](ISA_STORAGE.md) · [Upgrade gates](ISA_UPGRADE.md)

Highway 1.4.0 now builds once as a static dependency. The generated Scintilla
core and the file layer share the same scans. `simd_tests` can still compare
the old [single-vector ASCII prototype](ISA_HIGHWAY_ASCII.md) with the
production entry point. The old report describes the prototype only.

## Compatibility

The Windows CPU floor remains x64 SSE4.2. See [macOS](../MACOS.md) for the Apple Silicon and Intel paths. Highway selects targets using CPU and OS
state. `HWY_DISABLE_PCLMUL_AES` applies to Highway and its consumers. The
fixed-size point, colour, width and mask helpers use the binary's static
target. Longer loops dispatch outside the scan. The brace matcher and URL
scanner acquire a table of function pointers once per search. Scintilla
continues to own styles, DBCS boundaries, line partitions and undo state.
The new scanner never reads a gap as text. In reverse, an unstyled suffix
is scanned separately so a styled prefix does not cause repeated callbacks.

The [complete license](../../config/Highway.License.txt) is included with
the existing configuration files. Older updaters reject unexpected files
in the root. The test binary notice is still generated in the build tree.
The pinned archive SHA-256 is checked by [CMake](../../cmake/Highway.cmake).
Highway itself requires no additional runtime DLL.

## Apple Silicon measurements

On an Apple M4, both implementations used AppleClang 21, arm64, C++20,
`-O3 -DNDEBUG` and deployment target 13.0. The baseline was the scalar
`macOS/PosixFile.cpp` index and the scalar counting loop from the lexer
`WordList.cxx` at `1772598`. The timed input was the first 65,536 bytes of
the repeated ASCII line
`alpha beta gamma delta keyword_0123456789 Apple ARM64 vector text test line`
followed by CRLF. The index reused its output capacity on each call.

| Operation | Scalar median | New median |
| --- | ---: | ---: |
| UTF-8 line offsets, Highway | 33.65 µs | 5.62 µs |
| Keyword starts, NEON | 10.43 µs | 1.57 µs |

Each median covers 15 batches of 500 calls after two warm-up batches,
alternating the order of the two implementations and checking agreement
on offsets and counts. These times cover only the two scans.

## Reproduction

Use Windows x64, the same compiler and Release flags on both sides,
SSE4.2 and IPO off. Use separate build directories for each compiler.
The standalone target requires the complete reference revision in Git history.
It extracts the old files and fragments into its private build directory,
including the separately compiled AVX2 validator. It never downloads old
binaries. For clang-cl use the commands below from a VS developer shell.
For ICX use the initialized oneAPI environment, `oneapi` in place of
`clang-cl` in the folder name and `icx` as the C and C++ compiler.

```powershell
$src = "tools/isa-benchmark/highway"
$b = "cmake-clang-cl-build"
$flags = @("-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=clang-cl", "-DCMAKE_CXX_COMPILER=clang-cl")
cmake -S $src -B "$src/$b" @flags
cmake --build "$src/$b"
& "$src/$b/compare.exe"
cmake -S . -B $b @flags -DBUILD_TESTING=ON "-DCMAKE_PROJECT_MultiPad4_INCLUDE=$PWD/$src/ReadProbe.cmake"
cmake --build $b --target multipad4-tests layout brace-original
Copy-Item "$b/multipad4-tests.exe" "$b/reader.exe"
cmake -S . -B $b -U CMAKE_PROJECT_MultiPad4_INCLUDE
cmake --build $b
```

Use disposable directories for probes. Restore the normal configuration
before testing or packaging. Save `literal_search_tests.exe` built from
`ea5d10f46c7b13ddb8a2124242654d8d7ab52096` with the same toolchain and
settings in `tmp/before-clang-cl` and `tmp/before-oneapi`. Keep any required
runtime DLLs alongside the executables. Run
`python tools/isa-benchmark/highway/Measure.py tmp/results tmp` once on
an idle machine. The output directory must be new.

## Hosted AMD and dedicated AVX-512 comparison

The optional `highway` input on Windows Build requests only the clang-cl
and Intel oneAPI SSE4.2 and AVX512 builds. From a branch containing this
workflow run the following command, substituting its name for `BRANCH`.

```powershell
gh workflow run msvc-build.yml --ref BRANCH -f highway=true
```

The four build jobs package the editor separately from its probes. Both
baseline jobs also build the former storage fixture at `ea5d10f`, the
same-process kernel comparison and an editor that can switch one public
entry point. [Prepare.py](../../tools/isa-benchmark/highway/Prepare.py)
checks compiler identity, version and Release flags. The second build of
the reader happens after the unmodified binaries have been saved.

[Hosted.py](../../tools/isa-benchmark/highway/Hosted.py) runs all four
archives on **one** AMD host. The workflow fails on missing CPU or OS
state. Only a successful native job counts. It verifies the exact package
members, starts each packaged editor with a restricted PATH, checks nine
plugins and edits and saves a Unicode-path file with CRLF. The dedicated
executables must pass SIMD, literal and line-index checks and report an
AVX-512 target. An SSE4.2 binary that dispatches to a wide target is still
a baseline build.

Download `highway-measurements` with
`gh run download RUN_ID -n highway-measurements -D tmp/amd`. The raw CSV,
compiler settings, image hashes and target logs identify the run.
[Summary.py](../../tools/isa-benchmark/highway/Summary.py) regenerates
`summary.csv` and `channel-summary.csv`. The first compares individual
operations using 11 paired scan and layout batches, 24 paired storage rounds and
30 observations per editor stage. The second compares the four complete
builds using six rotated startup and storage rounds and 30 observations
per file type and loader. Preserve the distinction when interpreting
differences. On a hosted machine, review paired wins and p95 alongside
medians. Do not call a direction change or noisy result a stable exception.
The [additional process controls](#process-order-controls) use adjacent
pairs and report a separate summary by execution order.
See [the tracking record](https://github.com/missdeer/multipad4/issues/315)
for the dated run, results and remaining hardware checks.

## Follow-up to the native AMD results

[PR #318](https://github.com/missdeer/multipad4/pull/318) supplied the
[first paired EPYC 9V74 measurements](https://github.com/missdeer/multipad4/issues/315#issuecomment-8069082696).
Both SSE4.2 binaries and both dedicated AVX-512 binaries selected
`AVX3_ZEN4`. The 32-byte UTF-8 loop lost all eleven mixed 1 MiB pairs
on each compiler. The ICX reverse scan lost all 24 contiguous and gap
pairs, even though its chunked traversal improved. The original width
fixture allowed the compiler to discard the maximum. Keep those results
separate from the following changes.

- UTF-8 now compares unsigned bytes against three leader thresholds
  independently and uses the full target width. For a 64-byte block
  the outgoing continuation mask comes directly from the high bits of
  the three masks. The strict Windows oracle checks complete, malformed
  and truncated sequences at all three splits across 64 and 128 bytes.
- The brace scanner can skip a vector with two pairs if the first
  candidate opens and the last closes in scan order. Both possible
  sequences preserve every positive incoming depth. Both directions
  are checked against a scalar walk for all six orders. Style and DBCS
  candidate checks still bypass this shortcut.
- ViewStyle reuses the last position in each vector. The `widths` probe
  uses the same 99 positions and relative width tolerance as the layout
  decision, with synthetic uniform advances. The timing excludes GDI.
  Its size field of 16 selects the fixed-operation batch.
- Short ASCII strings use overlapping pairs at each end, with dynamic
  dispatch in a separate long-input function. The guard-page suite now
  also moves a high byte through every position at lengths 16–129.

### Intel AVX2 follow-up, December 26, 2026

Run the standalone comparison above after CTest, with process affinity
mask 16 (logical CPU 4). Windows 11 Pro 10.0.26300 on Core i9-12900HK,
clang-cl 24.0.0 and IntelLLVM 2026.2.0 selected AVX2 with the SSE4.2
floor, Release `/O2 /Ob2 /DNDEBUG`, IPO off. The [raw rows](highway/avx2-followup.csv)
retain the dispatch, width, ASCII and UTF-8 cases for 16, 31, 64, 127,
128, 129, 1048576 and 16777216 where available. Each comparator checks
the old `ea5d10f` result before timing. The single cold calls took 9.1
and 11.2 µs respectively. Warm entries show median / p95 in ns, original
→ Highway, then Highway wins out of 11 alternating pairs.

| Operation | clang-cl | ICX |
| --- | ---: | ---: |
| 1 MiB mixed UTF-8 | 87700 / 105525 → 68175 / 115300, 10 | 87875 / 91525 → 69725 / 70950, 11 |
| 16 MiB mixed UTF-8 | 1401800 / 1506900 → 1155650 / 1666100, 9 | 1640650 / 1780500 → 1386950 / 1614800, 10 |
| 1 MiB plain UTF-8 | 22600 / 25850 → 17800 / 23875, 10 | 19900 / 23550 → 17325 / 19500, 11 |
| 128 ASCII bytes | 3.06 / 3.17 → 2.23 / 2.23, 11 | 3.25 / 3.26 → 1.90 / 746.41, 10 |
| 16 ASCII bytes in layout | 0.94 / 0.94 → 1.60 / 1.72, 0 | 1.11 / 1.12 → 0.99 / 2.23, 10 |
| Width variance | 35.99 / 660.18 → 35.89 / 44.89, 4 | 49.56 / 53.56 → 49.59 / 54.46, 4 |

Mixed 1 MiB throughput was 11.14 → 14.32 GiB/s and 11.11 → 14.01 GiB/s.
The p95 is the maximum. Large outliers and the remaining clang-cl
16-byte inline helper advantage limit the inference for short inputs.
Keep Highway for the comparable width medians. The two compilers disagree
on the 16-byte layout case. No editor-wide gain is assumed.

The two `compare.exe` SHA-256 values in table order are
`d5c9722b16a928d9d4e5b64d279038c1c004f34cb4461145a0673c3b4827fb94`
and `5cff509be94f4d4b3efbc4308647bb1c872c66f03ffeb21c4c626d96e22bc9da`.

## Short text and font layout follow-up

[PR #319](https://github.com/missdeer/multipad4/pull/319) left two
[performance questions](https://github.com/missdeer/multipad4/issues/315#issuecomment-8091793197)
open. The generated PositionCache now inlines the same static Highway
check as the public ASCII entry. The first 16 bytes can reject immediately.
Two overlapping 128-byte ends cover lengths 129–256. Longer calls start
the dispatched scan at the original pointer. ViewStyle processes two
pairs of consecutive advances per iteration with independent extrema.
The 99th position is in the final pair. Keep the Clang loop pragma to
avoid further unrolling. Neither change depends on padding or a new ISA.

### Reproducing the layout probes

Use the Release configuration above. The opt-in build now also produces
`layout.exe`. Run it alongside `compare.exe` and retain stdout as
`COMPILER-layout.csv`. [Layout.cpp](../../tools/isa-benchmark/highway/Layout.cpp)
uses an actual UTF-8 Scintilla control with 11 pt Consolas. Only this
disposable executable links the two instrumented Scintilla objects.
[ReadProbe.cmake](../../tools/isa-benchmark/highway/ReadProbe.cmake)
changes their ASCII, position filling and width calls. Each paired
experiment selects one old fragment from `ea5d10f` or its production
replacement. All other operations are identical.

- `widths,99` uses ViewStyle's actual font positions, compares both
  extrema and times its relative tolerance test over 32,768 iterations.
  The separate `compare.exe` row `widths,16` still uses synthetic advances.
- `position` measures 1,024 synchronous coordinate queries. Scintilla
  still keeps two slots with `SC_CACHE_NONE`. A blank caret line and
  two alternating non-caret lines force fresh layouts. The probe checks
  the final x coordinate and counts calls with the requested length.
- `refresh` changes just the width calculation, with 32 style resets
  and coordinate queries per batch. Each batch must actually measure
  fonts. Both sides include the same instrumentation and Win32 costs.
- `fill` measures the same coordinate queries with only position filling
  switched. The probe checks that 7, 16 or 31 characters reach the fill
  function on every query. `widths_call` repeats the 99-position comparison
  with inlining disabled at both call boundaries.
- All probes use eleven alternating pairs. The scan fixture also checks
  immediate rejection and positive inputs around both cutoffs. The
  guard-page suite covers 0–512 bytes on both sides of a readable page
  for all available targets. Every byte is individually marked high in
  positive strings of lengths 1–257. All 99 positions are tested as
  the unique minimum advance.

### Storage and text controls

Run the same `--storage-isa-benchmark` for both packages. For brace rows
the old side now uses a private `brace-original.exe`, built with the
current fixture and storage, changing only the generated Document
object. [Extract.cmake](../../tools/isa-benchmark/highway/Extract.cmake)
extracts the original matching body and AVX2 fragment from `ea5d10f`,
including the nonzero mask guard from its build adaptation.
The old side retains that revision's CPU/OS check. Each of the 24
alternating pairs checks the match in both directions eight times on
the same 1 MiB payload plus delimiters, after preparing each layout.
The insert and edit rows still use the complete historical fixture.
Style, nesting, CP932 and unmatched input are covered by
[CheckBraceLayouts](../../tests/ChunkedBufferTests.h). The historical
ICX difference is discussed in the [segmented control](#icx-segmented-control).

The same standalone run checks `words`, `link`, `units` and
`position_fill` before measurement. [LiteralSearchTests.cpp](../../tests/LiteralSearchTests.cpp)
exercises WordList with a terminating NUL at a guard page, non-ASCII
prefixes and short keys. [SimdTests.cpp](../../tests/SimdTests.cpp)
checks unsigned word boundaries, URL candidates and output positions
against scalar results on both edges of a guarded page.

### Code size

For each compiler, sum the `.text` rows of `llvm-size -A` on the
production Scintilla objects. Compare with copies using the same flags,
`Fixed.h` from `d2e38b3` and its original PositionCache include and call.
With the SSE4.2 floor, Release and IPO off, PositionCache grew from
22,962 to 23,301 bytes on clang-cl and 22,009 to 22,402 on ICX.
ViewStyle grew from 21,341 to 21,433 and 24,130 to 24,238 respectively.
Without the loop pragma clang-cl emitted 24,241 bytes for ViewStyle.
These are object sections before linker folding. Disassembly of these
production objects contained no AVX, AES or PCLMUL. Neither compiler's
multi-target text object contained AES or PCLMUL.

### Intel results for the layout and storage controls

Core i9-12900HK, Windows 11, logical CPU 4, clang-cl 24.0.0 and
IntelLLVM 2026.2.0. Each pair uses the same Release compiler, SSE4.2
floor, /O2 /Ob2 /DNDEBUG and no IPO. Both selected AVX2. See the [binary hashes](highway/layout-images.csv).
The first
128-byte mixed UTF-8 calls were 18.8 and 11.4 µs (one observation each).
The [scan and layout batches](highway/layout-avx2.csv) include all
eleven observations, median, nearest-rank p95 (maximum), wins and
GiB/s for full byte scans. hwy=0 denotes the original helper. The
layout rows count 99 positions for widths or bytes for coordinate
queries. The table gives original → Highway medians in ns, then
Highway wins in eleven pairs.

| Operation | clang-cl | ICX |
| --- | ---: | ---: |
| 16-byte PositionCache ASCII | 0.772 → 0.656, 11 | 0.967 → 0.803, 11 |
| 129-byte PositionCache ASCII | 3.629 → 2.347, 10 | 3.835 → 2.153, 10 |
| 257-byte PositionCache ASCII | 6.434 → 5.748, 10 | 6.961 → 5.527, 11 |
| Real font width range | 33.466 → 22.165, 11 | 33.881 → 22.665, 10 |
| Synthetic font width range | 34.113 → 22.531, 10 | 34.061 → 22.876, 11 |
| 16-byte layout | 5860 → 5751, 7 | 5938 → 5882, 5 |
| 129-byte layout | 5448 → 5404, 7 | 5382 → 5269, 7 |
| 129-byte style refresh and layout | 37919 → 38125, 5 | 39453 → 39803, 5 |
| 16-byte URL scan | 6.232 → 2.170, 11 | 6.683 → 3.326, 11 |
| 1 MiB URL scan | 57125 → 31100, 11 | 50150 → 26300, 11 |
| 1 MiB WordList sizing | 553525 → 43175, 11 | 165825 → 42150, 11 |
| 1,048,576 output positions | 343075 → 315700, 11 | 357775 → 318150, 8 |

The URL probe resolves the scanner before timing, as Scintilla does
before its repeated skips. The last vector now checks both adjacent
bytes via mask shifts and leaves the final byte for the caller. A
shorter 16-byte vector handles fragments that cannot fill a wide one.
At 7 bytes both builds still spend more time in the scalar tail and
indirect call. Position filling through 32 characters uses the static
Highway target. The old inlined fill still wins at 7 bytes on both
compilers and 16 and 31 on ICX. ICX also favours the old 16-byte
WordList helper by 0.48 ns. Keep the shared Highway code. These short
cases and noisy coordinate and refresh times do not establish a
whole-layout gain or a compiler-wide exception. The 16-byte layout
p95 reached 16.97 µs on clang-cl. The old real-width p95 reached
333.81 ns, from a single outlying batch.

[Brace samples](highway/brace-avx2.csv) are in µs. The table shows
median / p95 → median / p95, followed by wins out of 24 pairs.

| Storage and direction | clang-cl | ICX |
| --- | ---: | ---: |
| Contiguous forward | 106.35 / 124.94 → 85.85 / 114.44, 22 | 112.69 / 148.39 → 87.38 / 128.30, 22 |
| Contiguous reverse | 128.55 / 188.96 → 78.46 / 90.88, 23 | 125.99 / 137.44 → 75.56 / 85.30, 24 |
| Gap forward | 102.54 / 108.09 → 81.97 / 92.36, 23 | 107.30 / 133.43 → 84.70 / 96.15, 23 |
| Gap reverse | 128.79 / 154.09 → 75.74 / 83.04, 24 | 128.03 / 162.32 → 74.44 / 79.65, 24 |
| Chunked forward | 112.42 / 121.75 → 77.12 / 83.54, 24 | 112.82 / 130.31 → 80.11 / 87.05, 23 |
| Chunked reverse | 595.47 / 698.44 → 70.08 / 84.59, 24 | 495.72 / 553.35 → 67.39 / 80.21, 24 |

The isolated comparison supports retaining Highway for each storage
layout on this host. It does not establish the cause of the earlier
ICX fluctuation. No new hand-written exception or release change follows.

## Short scans and independent calls

The generated ScintillaBase keeps the scalar search for fewer than 16
bytes at its call site. The last byte still belongs to the cross-segment
check. Longer searches use the previously selected scanner. PositionCache
now inlines the existing short-range policy through 32 output positions.
It uses pairs of Highway doubles with a scalar final store for odd lengths.
WordList sizes 16–31 bytes using one or two static Highway byte vectors.
The overlapping masks are merged before counting word starts. Each load
stays within the supplied string. No caller needs padding.

Use the [comparison build](#reproduction) for both compilers. For the
previous production build repeat those steps at `caf8506`. Run
`compare.exe` in AB then BA order per compiler. Inside each process,
`hwy=0` selects the original fragment from `ea5d10f`, `hwy=1` the
production implementation under test. The new `*_call` rows at 7, 16 and
31 use a separate non-inlined call on each side. They measure sensitivity
to the call boundary. The compiler may still inline code inside that call.
The input pointer or character width is read through a volatile object.
Every pair checks outputs, including all positions, before timing.

### Intel short scan results

Windows 11, Core i9-12900HK, logical CPU 4. Both the previous and current
builds used SSE4.2, Release `/O2 /Ob2 /DNDEBUG`, IPO off and selected AVX2.
The [raw batches](highway/short-avx2.csv) give nanoseconds per call, p95
and full-scan GiB/s. Each process contributed 11 alternating pairs and
one first mixed UTF-8 dispatch. The two observations for that dispatch in
the new build were 16.5 and 11.7 µs with clang-cl, 16.9 and 10.7 µs
with ICX. For hot calls, p95 is the 21st of the 22 batches in sorted order.

Each cell below shows the median in ns for the previous Highway build
(`caf8506`), then original → Highway within the current executable.
Only the latter pair isolates the kernel. Adding the independent calls
also changed code layout between executables.

| Operation | clang-cl 24.0.0 | ICX 2026.2.0 |
| --- | ---: | ---: |
| 7-byte URL | 6.773, 6.468 → 6.728 | 7.857, 2.847 → 2.847 |
| 16-byte WordList | 5.899, 10.284 → 1.624 | 3.864, 3.384 → 1.532 |
| 31-byte WordList | 7.190, 18.512 → 2.148 | 5.014, 9.055 → 2.090 |
| 7 positions | 3.152, 2.509 → 2.362 | 3.571, 2.693 → 3.023 |
| 16 positions | 3.725, 4.010 → 4.013 | 3.900, 3.209 → 3.477 |
| 31 positions | 6.015, 6.406 → 6.128 | 6.433, 5.849 → 5.995 |

The 16- and 31-byte word counts beat the original in all 22 pairs per
compiler. The shorter 7-byte count still uses the dispatched loop. The
original **scalar** count led on clang-cl there, with the opposite result
on ICX. The 7-byte URL scan is scalar on both sides. Across an independent
call the original → current medians were 3.244 → 3.156 and 2.982 → 2.943 ns.
The additional call also changed the direction of the ICX fill results.
Highway won 21, 20 and 17 of 22 pairs at lengths 7, 16 and 31, respectively.
The old inline fill won every ICX pair at 7 and 16. The direct differences
were 0.330 and 0.268 ns. Use the full layout control to judge these small
differences before choosing a compiler exception.

### Process order controls

The [hosted run](#hosted-amd-and-dedicated-avx-512-comparison) adds
three comparisons per compiler. Every pair consists of adjacent processes.
Even rounds run A then B, odd rounds run B then A.

| Case | A | B | Process pairs |
| --- | --- | --- | ---: |
| startup | SSE4.2 package | AVX512 package | 20 |
| package | SSE4.2 editor test | AVX512 editor test | 16 |
| ascii | Original ASCII scan | Highway ASCII scan | 16 |

Startup times start at process creation and stop when the editor contains
the expected text and the plugin log exists. The poll interval is 10 ms.
Every run verifies nine plugins, edits and saves the file, checks its bytes
and exits. Extraction is outside the timer. The package comparison reads
32 MiB of mixed UTF-8 through redraw. Only the pure ASCII comparison
switches a single entry point in the same SSE4.2 reader on 32 MiB of ASCII.
Each reader runs five timed trials after warming up and alternates its
internal reference loader with the optimized loader.

`COMPILER-startup.csv` and `COMPILER-controls.csv` record the actual
slot and all observations. `control-summary.csv` uses the median of
the five optimized trials per process for total, validation, EOL and
insertion times. It reports medians, nearest-rank p95, median paired
delta (B minus A) and B wins across processes, overall and by order.
With 16 pairs p95 is the maximum. A difference confined to one order or
to unrelated stages cannot establish an exception for the switched scan.

### Matched Intel and AMD results

[PR #325](https://github.com/missdeer/multipad4/pull/325) follows
[PR #321](https://github.com/missdeer/multipad4/pull/321). The
[native run](https://github.com/missdeer/multipad4/actions/runs/51954459169/job/160639695579)
used code revision `1a9540e` on Windows Server 2022, AMD EPYC 9V74.
All four builds selected AVX3_ZEN4. Two EPYC 7763 allocations lacked
AVX512F and a Xeon 8573C was rejected before timing. The
[archive](https://github.com/missdeer/multipad4/actions/runs/51954459169/artifacts/17915876088)
contains the raw CSVs, host checks, package logs, compiler settings and
hashes. Its SHA-256 is
`b10d31e4e87d3d2aa4d3a7fd4549bbf857a9ca2a6afcbaaaf189fa6125cec4e5`.

Both compilers used x64 Release `/O2 /Ob2 /DNDEBUG` without IPO. All
24 SSE4.2 EXEs matched by SHA-256 on the Windows 11 Core i9-12900HK
replay, pinned to logical CPU 4, AVX2. With clang-cl 20.1.8 and ICX
2026.2.0, respectively, first dispatch took 12.7 and 15.9 µs on Intel,
43.2 and 38.7 µs on AMD (one observation each). This clang-cl version
differs from the local build above. The
[paired batches](highway/short-layout.csv) include the call controls,
layout results and p95. Here are original → production medians in ns.

| Operation | Intel clang-cl | Intel ICX | AMD clang-cl | AMD ICX |
| --- | ---: | ---: | ---: | ---: |
| URL, 7 bytes | 2.701 → 2.698 | 2.701 → 2.701 | 4.334 → 2.844 | 4.602 → 2.841 |
| Words, 16 bytes | 8.185 → 1.468 | 3.046 → 1.376 | 10.837 → 1.895 | 3.488 → 2.454 |
| Fill, 7 positions | 2.136 → 2.512 | 2.405 → 2.695 | 2.301 → 2.979 | 2.591 → 2.979 |
| Fill, 16 positions | 3.427 → 2.936 | 2.866 → 3.104 | 3.790 → 3.113 | 3.250 → 3.522 |
| Fill, 31 positions | 5.554 → 4.852 | 5.014 → 5.130 | 6.262 → 5.817 | 5.844 → 5.954 |
| Real widths | 32.825 → 20.737 | 32.681 → 21.143 | 29.282 → 26.758 | 29.779 → 26.529 |
| Real widths, separate call | 33.270 → 21.082 | 32.935 → 21.219 | 29.730 → 26.392 | 30.008 → 27.069 |

Keep the inline URL tail and Highway word count. Real widths favoured
Highway in all 11 pairs on both hosts and compilers with either call
boundary. No change to font classification or tolerance is needed.
The old 7-position loop won all direct batches here. Its advantage was
0.29–0.68 ns. The extra call reversed the ICX median on both machines,
and clang-cl 24 on Intel favoured the new inline fill. In complete
layouts the new 7-position fill won 3, 6, 6 and 4 of 11 pairs in table
order. At 16 and 31 it won 5–8 pairs. The 7-position AMD clang-cl layout
was 4901 → 4879 ns, ICX 4743 → 4770 ns. The old loop has no consistent
layout advantage. Keep Highway for all three sizes. There is no claim
of a whole-layout speedup. Across 27 production groups, 26 use Highway
and the single scoped GDI gradient exception remains.

### Editor decision

[Process medians](highway/process-controls.csv) retain each pair, stage
and order. To reproduce the Intel sanity check call `Measure.reads`
with the same SSE4.2 folder as both `after` and `dedicated`. The mixed
case then runs **identical** images (`mixed_AA`). The ASCII case still
switches only the reader's ASCII entry. On Intel the paired ASCII delta
changed sign with order for both compilers. The identical-image mixed
controls had paired median differences of +2.045 and −2.294 ms.

The following independent AMD controls show A → B medians in ms,
then B wins. Only the ASCII rows switch a single kernel.

| Case | clang-cl | ICX |
| --- | ---: | ---: |
| Startup | 179.729 → 194.163, 6/20 | 196.932 → 180.679, 13/20 |
| 32 MiB mixed to redraw | 45.750 → 45.572, 7/16 | 45.632 → 45.759, 7/16 |
| 32 MiB ASCII to redraw | 41.772 → 41.889, 5/16 | 41.893 → 41.812, 8/16 |

The [prior AMD ICX regressions](https://github.com/missdeer/multipad4/issues/315#issuecomment-8093548726)
did not persist across hosts and process order. ICX startup favoured
the dedicated build in both orders. For mixed redraw the paired median
difference was +0.442 ms in AB and −0.071 ms in BA. Insertion alone
was +0.087 and −0.209 ms. For ASCII the total was +0.054 and −0.386 ms.
Across all ASCII pairs the ICX median changes were +0.001 ms validation,
−0.009 ms EOL and +0.089 ms insertion. These stage medians are not
additive. There is no reproducible 2 ms penalty attributable to the scan.

The six rotated package rounds measured contiguous 1 MiB paste, forward
and reverse match, and single-byte edit pairs in µs. For SSE4.2 → AVX512
clang-cl gave 1512 → 1578, 42.63 → 42.48, 41.17 → 40.29 and
0.585 → 0.581. ICX gave 1146 → 1226, 45.53 → 45.68, 45.37 → 45.35
and 0.532 → 0.565. The dedicated clang-cl startup direction reversed
between rotated (168.89 → 156.45 ms) and adjacent pairs. The tests
support keeping the current channel selection. They do not identify a
single cause of past timing fluctuations or a universally faster package.

## Original local observations

Windows 11, Core i9-12900HK, clang-cl 24.0.0git and IntelLLVM 2026.2.0,
CMake 3.31.2 and Ninja, Release `/O2 /Ob2 /DNDEBUG`, IPO off. The two
compilers selected AVX2. A scan sample is an average per call in one batch.
The tail is the nearest-rank 95th percentile across batches. With eleven
batches this is the maximum. Throughput divides the bytes processed by
the median time. Early rejects are latency only. The first call includes
Highway target detection and a 128-byte mixed UTF-8 validation.

The [reader samples](highway/reads.csv) isolate one public function by
process. The probe alternates the original and production choices over
six rounds on each 32 MiB corpus. Each process checks the bytes delivered,
document length and line count, then supplies five measurements after
warm-up. Total includes document creation through synchronous redraw.
It excludes physical display latency. A function may be skipped by a
given file path. In particular an ASCII or indentation setting that has
no effect on the chosen loader must not be interpreted as a speedup.

## Production inventory

**27 active groups**. 26 use Highway, one has a scoped performance
exception and zero lack a local implementation decision. The merge API
has no current editor caller and is outside the count. The native host
and live release checks remain open.

Every row below belongs to [the production migration](https://github.com/missdeer/multipad4/pull/317).
Names in backticks identify operations in the raw CSV. A row counts one scan,
including any shared users of the same loop. The candidate binaries
and the hardware deployment checks are separate from this count.

| Kernel and production callers | Evidence and contract |
| --- | --- |
| AnalyzeLineEndings in FileCommands, EditorDocument, FastFileView | `eol`, read probe. CR/LF/CRLF, preferred-mode ties, mixed endings, every split. |
| IsValidUtf8 in FileIO, EditAdvanced, FileReplace | `utf8`, `plain`, `baseline_to_dispatch`, read probe. Independent strict Windows check, invalid leaders, surrogates, overlong and truncated sequences. |
| IsAscii in FileIO, FileSearch, LazySearch, EditAdvanced and PositionCache | `ascii`, `reject`, `position_ascii`. All high bytes, protected and unaligned tails. |
| MeasureUtf8 in StatusStatistics and EditAdvanced | `metrics`, `chars`. Scalar lead counts, CR, LF, tab stops and segments. |
| DetectUtf16 in FileIO | `utf16`, read probe. Parity, Latin high-byte range, both byte orders, odd sizes. |
| DetectIndentation in StyleManager | `indent`, read probe. First MiB, spaces, tabs, CR and split comments. |
| IndentationBytes in EditIndent | `indent_prefix`. Count only spaces and tabs before the first other byte across segments. |
| CountUtf16CodeUnits in FileIO | `units`. Ignore continuations and count supplementary code points twice. |
| SwapUtf16 in FileIO | `swap`. UTF-16BE chunk writes, byte-order round trip, odd lane counts. |
| ASCII folding in FileSearch and LazySearch | `fold`. Only A–Z are modified. |
| Candidate in FileReplace | `candidate`. Preserve non-ASCII candidates and recheck cancellation at each 1 MiB boundary. |
| Mapped byte and UTF-16 line indexes in LazyDocument | `index`, `index_wide`. Independently check CRLF across vectors and both byte orders. |
| CellBuffer line partitioning | `insert`, `edit_pair`. Both partition widths, dense breaks, CRLF lookahead, LS/PS/NEL, insert, undo and redo. |
| Document::BraceMatch | `brace_forward`, `brace_reverse`. Actual layouts, every gap around vector boundaries, nesting, styled text, CP932, no match. |
| WordList sizing | `words`. Unsigned bytes above space, private NUL, no extra padding, bounded sorted groups. |
| URL candidate search in ScintillaBase | `link`. The caller checks both suffix bytes across segments and keeps email and style policy. |
| PositionCache monospace positions | `position_fill`. Empty text, unaligned or short keys and output canary. |
| ViewStyle monospace width range | `widths`. Successive differences, odd-length arrays and first width. |
| ScintillaWin CaseFolderDBCS | `dbcs_map`. All 32,768 swapped map entries and 16-bit classification masks (see the supplemental `dbcs_mask` rows). |
| XPM BGRA premultiplication and GDI fill/stroke | `xpm`. Rounded RGB, alpha preservation, guarded input, unaligned output, 0–33 pixels. |
| BitmapAlphaBlend in UpstreamUI | `blend`. 1–17 pixel widths, heights 1–3, truncation and alpha preservation. |
| BitmapMergeAlpha in SimdGraphics | `merge`. Same DIB oracle with per-pixel alpha. Retained API, no editor call found. |
| VerifyContrast in StyleManager | `contrast`. Original asymmetric weights and boundary cases. |
| NarrowAsciiTag in EditAdvanced | `narrow`. Signed saturation and tails around 16-byte boundaries. |
| EditView MixAlpha and AlphaBlend | `mix`. The two callers share a four-channel rounded blend. |
| D2D color conversion | `normalize`. All byte values compared with the previous vector result. |
| GDI gradient | `gradient`. Channel order, float interpolation, premultiplication and truncation. |
| PlatWin, D2D and GDI coordinates and font metrics | `point`, `rect`. Paired conversions via bit-cast arrays, negative fractions and float conversion. |

### Scope of evidence

- The first editor probe used the production text scans before later changes
  to drawing, brace skipping, DBCS initialization and UTF-16BE output. Both
  choices in every read pair used that same binary. The later storage run
  uses the reviewed storage kernels before the GDI gradient, baseline rectangle and final ASCII decisions.
  Setup is outside each storage timer. Insertion
  is a checked 1 MiB document paste with undo enabled and excludes the OS
  clipboard. A short edit is a 512-iteration single-byte insert/delete pair.
- The previous validator used a separate AVX2 object from 128 bytes and
  aligned 16 MiB chunks. The Highway implementation keeps a continuation
  mask and looks back by one byte only after the first block. One `size_t`
  scan covers the full input. The 127/128/129 cases and the truncated and
  complete four-byte character crossing 16 MiB are tested without a separate
  threshold.
- UTF-16 detection still examines at most 4096 bytes. It masks the actual
  tail before counting zeros and checks all high bytes. A short second
  16-byte block could previously hide its non-Latin high byte behind a
  valid first block. The file test opens the 18-byte sample through both
  complete and chunked APIs.
- Static colour and coordinate helpers run at the configured floor. ICX may
  round scalar division differently. The independent normalized-channel
  check allows float precision, and the comparison also checks all 256
  values against the prior vector helper exactly. No previously disabled
  AVX-512 experiment was turned on.

### Paired results

The [clang-cl](highway/clang-cl.csv) and [ICX](highway/oneapi.csv)
processes pinned to logical CPU 4 alternated both implementations for
eleven batches per corpus. See [medians, p95 and effective throughput](highway/summary.csv)
and [binary identities](highway/kernel-images.csv). The first mixed 128-byte
calls took 25.4 and 48.7 µs respectively. These are single cold observations.
The table gives warm median µs per operation, original → Highway. Rows
explicitly marked in ns are small fixed-size calls.

| Sample | clang-cl | ICX |
| --- | ---: | ---: |
| 1 MiB EOL | 151.08 → 70.45 | 138.68 → 71.73 |
| 1 MiB mixed UTF-8 | 233.13 → 193.10 | 237.05 → 185.50 |
| 127 / 128 / 129 mixed bytes, ns | 87.98 / 80.30 / 80.79 → 30.63 / 30.78 / 31.14 | 86.96 / 76.97 / 80.07 → 31.32 / 28.94 / 34.50 |
| 31 ASCII bytes, ns | 22.92 → 15.76 | 25.20 → 11.47 |
| 1 MiB ASCII | 32.00 → 22.98 | 31.95 → 22.75 |
| 16 MiB ASCII | 926.65 → 803.15 | 967.50 → 901.65 |
| 1 MiB indentation | 1120.12 → 665.45 | 990.53 → 836.03 |
| 4096 byte UTF-16 sample | 0.85 → 0.53 | 0.80 → 0.53 |
| Contiguous insert | 3743.50 → 3730.55 | 3666.00 → 3611.15 |
| Gap insert | 4082.50 → 3883.65 | 3905.20 → 3767.05 |
| Chunked insert | 3868.95 → 3869.45 | 3793.25 → 3739.25 |
| Contiguous brace forward / reverse | 267.54 / 333.30 → 220.49 / 195.26 | 282.14 / 326.36 → 222.13 / 197.49 |
| Gap brace forward / reverse | 265.67 / 334.11 → 218.90 / 196.09 | 278.18 / 323.62 → 219.61 / 197.44 |
| Chunked brace forward / reverse | 291.09 / 1295.96 → 216.88 / 184.09 | 291.60 / 1410.44 → 213.38 / 187.33 |

The earlier [ASCII experiment](ISA_HIGHWAY_ASCII.md) processed a single
vector at a time. The new loop checks four at once. It can lose on early
rejection and exact short lengths even while gaining on 31 bytes and long
ASCII runs. For example the 16-byte PositionCache test on clang-cl rose
from 2.15 to 12.90 ns. For short inputs the harness uses identical bytes,
but the extracted inline helper has less call overhead. Do not infer a
layout speedup from the long-string results.

For nominal lengths up to 1 MiB the comparison uses between 2 and 32,768
repetitions based on 4 MiB divided by length, except early rejection
(32,768) and the fixed DBCS map (512). At 16 MiB it uses two. Sizes are
input bytes for ordinary string scans, code units for narrowing, swapping
and wide indexing, output elements for position filling and pixel counts
for images. Fixed arithmetic rows use the size column as a batch selector.
Every mutable span starts each timed batch in its original state. The
untimed first calls compare the complete mutated buffers. Repeated merge
calls in a batch operate on opaque pixels after the first call. Tiny
operations may reflect optimizer decisions about which output lanes are
used. `baseline_to_dispatch` compares the prior forced baseline validator
with the normal dynamically selected Highway validator.

**Performance exception.** On SSE4.2 clang-cl and ICX only, retain
`SurfaceGDI::Proportional` from the fork. The SSE2 gradient beat the
Highway candidate in every paired batch with median / p95 in ns of
5.56 / 5.82 versus 6.26 / 6.53 on clang-cl and 5.56 / 5.79 versus
6.35 / 6.88 on ICX. This is a fixed four-channel expression on a single
host. The generated code for all other compiler and floor combinations
uses Highway. The candidate remains testable on both baseline compilers.

### Final ASCII decision

Use Highway for both the editor and PositionCache. The first
[implementation](highway/coverage.csv) paid for dispatch on very short
strings. A static 16-byte prefix and bounded, overlapping loads through
128 bytes eliminated that cost for early rejection. Passing the
[remaining range](highway/prefix.csv) to the bulk loop then shifted full
vectors away from their previous alignment. The [final comparison](highway/final-ascii.csv)
starts the long dynamic scan at the original pointer. The repeated
prefix is intentional. For the intermediate comparison, replace its
last two arguments with `p + 16, text.size() - 16`. For the original
comparison, call the dynamic scan without the prefix check.

All three passes ran eleven alternating batches on CPU 4. The final
mixed corpus rejects in 4.30 ns at the median for every measured length
on both compilers. Both now win against the original handwritten public
entry on every measured reject median. The 1 MiB positive case reached
22.98 µs on clang-cl and 22.58 µs on ICX, versus 32.05 and 32.13 µs.
The respective 16 MiB medians are 685.8 versus 928.0 µs and 841.1
versus 955.1 µs. Use the [final median, p95 and throughput table](highway/final-summary.csv)
for ASCII in preference to the initial scan summary.

A few exact lengths still favour the old helper. At 16 bytes the old
clang-cl layout helper took 2.15 ns versus 4.30 ns, but at 31 bytes
the result reversed to 18.62 versus 4.66 ns. For the public clang-cl
entry at 128 bytes a positive scan went from 7.88 to 10.03 ns and a
rejection went from 5.37 to 4.30 ns. At 129 bytes both results favour
Highway. No single length cutoff preserves those isolated wins.
The shared implementation avoids padding and extra intrinsics for
these cases.

The supplemental probes also consume both point coordinates, all four
rectangle fields and the complete DBCS classification mask. The DBCS
mask medians match at 0.72 ns. Rectangle expansion took 3.10 versus
6.48 ns on clang-cl and 1.35 versus 5.91 ns on ICX. Keep the existing
scalar rectangle and text metric code at the SSE4.2 floor. Only the
dedicated builds had handwritten AVX rectangle and metric conversions,
which now use Highway. The point and colour conversions retain fixed
Highway vectors at baseline.

### ICX segmented control

The [24 rotations of the ICX control](highway/icx-controls.csv) use
logical CPU 4. Rebuild three copies of the generated test `Document.cxx`
with the same `literal_search_tests` objects and libraries. Restore the
original `Document::BraceMatch` body from `ea5d10f`, including the
`if (mask)` guard on the SSE shift. Use the original fork with that
guard for `before`, add only the two includes from the old
`ScintillaInstrumentation.cmake` for `headers`, then include the old
`ScintillaBraceAvx2.inc` for `dispatch`. Start with before, dispatch,
headers, rotate left once every two rounds, reverse on odd rounds. Run
`--storage-isa-benchmark` and keep the two chunked operations.

The former dispatch was after both provider returns. These builds
therefore execute the same source-level provider path. Forward medians
were 291.68, 291.46 and 293.65 µs respectively. Reverse medians were
1295.67, 1224.61 and 1312.75 µs. The previous 6% ICX increase did not
recur and the reverse difference changed sign. This rules out a
consistent extra execution of the AVX2 path. It does not identify a
unique cause in the earlier run. The new reverse search traverses
each provider span once and handles nested depth inside unstyled spans.
It avoids the former extra provider lookup at each candidate.

### Editor and release checks

In the mixed-file pairs, median EOL stage times moved from 2.306 to
1.800 ms on clang-cl and from 2.248 to 1.720 ms on ICX. Total times
were 76.112 → 74.309 ms and 76.225 → 74.977 ms. For ASCII the same
change moved total time from 69.107 to 71.005 ms and from 72.739 to
73.199 ms. UTF-8 validation on the mixed corpus went from 2.910 to
2.688 ms and from 2.918 to 2.644 ms. These observations cannot
establish an overall editor speedup.

The separate [channel and dedicated samples](highway/channels.csv)
and [summary](highway/channel-summary.csv) used the
[existing six-round protocol](ISA_CHANNELS.md#measuring). The four
[images](highway/images.csv) predate the final depth widening, small
loop adjustments and gradient decision. Both ISA builds used the same
code for this run. Check startup, insert, edit, forward and reverse
brace timings individually. For example, ICX contiguous paste was
3.282 ms for the channel versus 3.483 ms dedicated, while the forward
brace operation was 236.51 versus 213.23 µs. The dedicated images can
change unrelated code generation. This does not justify an ISA-wide
release choice.

The MSVC wrappers and full suite ran, plus targeted clang-cl and ICX
tests and standalone SIMD checks with MINGW64 and UCRT64 GCC/Clang and
CLANG64. Disassembly with `llvm-objdump --demangle --disassemble` of
`Text.cpp.obj` and `hwy/targets.cc.obj` showed no AES or PCLMUL and
no AVX outside the target-specific symbols. MSVC emits a runtime test
before LZCNT with a BSR fallback. Forcing supported SSE targets in the
guard-page tests does not establish native operation without AVX2.

On the desktop used for the final checks, the two Windows candidates passed the 26-archive checks and Unicode
open, edit, save and restart with all nine plugins on a restricted PATH. The locked-plugin rehearsal
then repeated with Base64 disabled, verifying the other eight plugins.
[Upgrade and rollback log](highway/upgrade.txt) follows the
[existing exercise](ISA_UPGRADE.md). Live latest was v0.6 with 24
legacy ZIPs. Both v0.6 originals were downloaded via `gh`. The second
hop used simulated metadata and a versioned local fixture.

## Outstanding checks

The [v0.8 channel change](ISA_UPGRADE.md) leaves two environment checks
open. Track their evidence separately from the kernel review and online updates.

- **[Native fallback](https://github.com/missdeer/multipad4/issues/322).** Exercise startup, Unicode open, edit, save and
  restart on machines without AVX2 and without AES/PCLMUL. Record CPU
  and OS capabilities, selected target, both compilers and byte checks.
  Forced targets and disassembly only check parts of this contract.
- **[Clean Windows deployment](https://github.com/missdeer/multipad4/issues/323).** Run the [package checks](ISA_CHANNELS.md#release-and-diagnostics)
  for both channels on a system without developer tools. Record runtime
  prerequisites, license layout and all nine plugins. A restricted PATH
  on a development or hosted build machine cannot establish this.
- **[Live update](https://github.com/missdeer/multipad4/issues/324).** Follow the [upgrade and rollback procedure](ISA_UPGRADE.md)
  on consecutive stable releases. Keep both channel assets and all 24
  aliases available for clients that skip releases.
