# x64 release candidates and ISA comparison (#310)

> Historical baseline. See [the production Highway migration](HIGHWAY.md) for the current paths and measurements.

## Decision

Keep the tag workflow on the existing 24 dedicated builds. Do not change
the SSE4.2 floor, choose an update channel by CPU vendor or advertise an
Intel speed advantage. Retain [production UTF-8 dispatch](ISA_UTF8_DISPATCH.md)
and the existing ASCII and EOL scanners. Dispatch long non-chunked brace
matches in both channel builds after the [follow-up comparison](#brace-dispatch).
The [Highway experiment](ISA_HIGHWAY_ASCII.md)
still links only into the test host. A faster dedicated scan does not
establish a faster general editor. The [Scintilla audit](ISA_STORAGE.md)
lists storage and inline assumptions, fixes and layout tests separately.

## Application inventory

The source paths below are relative to `src/`. The reference editor is
`3rdparty/notepad4/src`. This inventory supplements the
[previous paired trials and assembly](ISA_ASSESSMENT.md).

| Operation | Current paths and contract | Decision and coverage |
| --- | --- | --- |
| `SimdText.cpp` ASCII | `CheckUTF7` uses SSE, AVX2 or AVX-512 blocks. `IsAscii` sends complete multiples of 64, then copies the remainder to a zero-filled 64-byte array. | Keep the existing implementation. The Highway comparison regressed on some compilers. The protected-page scalar oracle runs against each generated, supported target. |
| EOL | SSE, AVX2 and AVX-512 count CR, LF and CRLF. Lookahead and line counts must survive a split pair, mixed endings and ties. | Retain baseline. Prior EOL-only changes varied in sign at first paint. The current end-to-end comparison changes the ISA of the entire application, so isolate the EOL stage before attributing any difference. |
| UTF-8 | The separately compiled AVX2 object needs AVX/FMA, XSAVE/OSXSAVE, BMI1/2 and active XMM/YMM state. Eligible chunks are 128 bytes through 16 MiB, with the next chunk beginning at a code point. | Keep this guard. The strict Windows oracle covers incomplete sequences, invalid bytes, empty ranges, seams and fallback. Direct AVX2 tests first check host support. |
| UTF-16 | Count zero bytes by parity, then run the per-ISA Latin heuristic on at most 4 KiB with 64 bytes of private padding. | Keep the heuristic. Sub-microsecond opportunity in earlier trials. Test both endiannesses and inaccessible tails. |
| Indentation | Up to 1 MiB, scalar line traversal, SIMD voting for spaces and tabs. AVX2 builds enlarge the private vote array. | Keep layout tied to its implementation. Earlier AVX2 results did not justify dispatch. Protected tails, split positions, spaces, CR and tabs are covered. |
| `SimdGraphics.cpp` | Bitmap blending handles four pixels with AVX2 or two with SSE4 plus leftovers. The disabled AVX-512 path assumes complete groups of eight. Merge, tag narrowing and contrast retain narrower code. | Leave disabled branches off. Compare 1–17 pixel widths at three heights and varied alpha against per-channel arithmetic. Prior toolbar results do not establish an end-user benefit. |
| Lexers and plugins | No direct `NP2_USE_AVX2` or `NP2_USE_AVX512` branches in the lexer catalogue or plugin sources. Vector helpers and compiler flags still matter. | Keep whole-program flags at baseline, keep the lexer word-table allocation with its scanner and verify all nine DLLs in the installed package. |

## Release and diagnostics

- A normal build leaves `MULTIPAD4_RELEASE_TOOLCHAIN` empty. Manual
  Windows Build dispatch with `specialized=true` adds AVX2 and AVX512.
  The diagnostic job logs generated, CPU/OS-available and skipped targets.
  The dedicated checks run only when the host advertises the required state.
- For a candidate build, use Release and `MULTIPAD4_SIMD=SSE4.2`.
  Set `MULTIPAD4_RELEASE_TOOLCHAIN=x64` for clang-cl or `x64-intel` for ICX.
  CMake rejects mismatched toolchains and higher baselines. Include
  `libmmd.dll` and `svml_dispmd.dll` from that ICX installation.
  Retain the Windows VC++ x64 runtime prerequisite.
- The candidate validation job downloads exactly two named artifacts.
  Cross-check the embedded channel, members, configuration, SHA-256
  sidecars and 24 aliases. The archive list excludes test fixtures.
  Start each extracted app in its own portable folder with only Windows
  directories on PATH. Confirm all nine plugins, edit a Unicode-path file,
  save it without changing its line ending and close. This limits lookup
  paths but the hosted runner still has development tools installed.
- Follow the [migration, rollback and retirement procedure](ISA_UPGRADE.md).
  Leave the repository variable `MULTIPAD4_RELEASE_MODE` unset pending
  native baseline and cross-vendor comparisons, clean Windows deployment,
  live upgrade verification and review of any unexplained regressions.
  The value `channels` selects the two approved packages plus 24 copies
  on subsequent tag pushes. Never drop channel names already shipped.

From the repository root with fresh staging directories:

```powershell
python tools/release_packages.py cmake-clang-cl-build tmp/channels/channel-clang-cl --pack clang-cl
python tools/release_packages.py cmake-oneapi-build tmp/channels/channel-oneapi --pack oneapi
python tools/release_packages.py tmp/channels tmp/assets
python tests/ReleasePackageTests.py tmp/channels
python tools/smoke_package.py tmp/assets/multipad4-x64.zip
python tools/smoke_package.py tmp/assets/multipad4-x64-intel.zip
```

## Measuring

Use a dedicated desktop without other editors or build tasks. Compile
each variant with the same Release optimization and IPO settings and
`BUILD_TESTING=ON`. Keep each build tree, plugins and runtime DLLs together.
For diagnostic variants, create `package.zip` in the build root with the same
member list as `release_packages.members(toolchain)`. Use trusted local
archives and execute only variants supported by the machine. Run
`simd_tests` first for the guarded checks and Highway target report, then
specify each measured build as `directory=archive` or just `directory`.

```powershell
python tools/isa-benchmark/MeasureChannels.py tmp/results.csv cmake-clang-cl-build=tmp/assets/multipad4-x64.zip cmake-oneapi-build=tmp/assets/multipad4-x64-intel.zip tmp/isa/cmake-clang-cl-build tmp/isa/cmake-oneapi-build
```

Each of six rounds rotates or reverses the process order. The first
128-byte UTF-8 call includes detection. Subsequent batches exercise short
sizes and the 1 and 16 MiB corpora from `Corpus.h`. Storage tests time
checked document insertion, local edits and both brace directions.
The 32 MiB ASCII and mixed UTF-8 reads use the previous `needle` recipe.
Each process performs five measured pairs after warm-up. The editor clock
includes document creation through synchronous redraw. Startup measures
process creation to discovering the file in a Scintilla window and plugin
log. The poll interval is 10 ms. EXE readiness excludes extraction. Timings
are warm-cache microseconds. Peak working set covers each process, including
setup, validation and all its samples. The measurements do not cover
physical display latency, OS clipboard transfer, IME or monitor changes.

## Local comparison, December 25, 2026

Source `906d540`, Windows 11 Pro 10.0.26300, Intel Core i9-12900HK,
clang-cl 24.0.0git and ICX 2026.2.0. CMake 3.31.2, Ninja, x64 Release
`/O2 /Ob2 /DNDEBUG`, IPO off. Set `MULTIPAD4_BUILD_CONFIGURATION=Release`
in the environment and run the local configure and build wrappers from
each source tree. For the dedicated copies use `MULTIPAD4_SIMD=AVX2`
and an empty update channel. For the two SSE4.2 channel builds enable
`MULTIPAD4_TEST_HIGHWAY=ON` for the separate ASCII test. The measured scan
command uses only production functions and the forced UTF-8 reference.
No other benchmark, build or test was running during collection.

The [3,024 samples](isa-channels/samples.csv) give the exact process order
and include the reference reads. [Medians and nearest-rank p95](isa-channels/summary.csv)
use 30 observations per read or loader stage, six elsewhere. For six
observations p95 is the maximum. Within a batch, the recorded latency is
the average per operation. [Hashes and sizes](isa-channels/images.csv)
identify the four archives and every measured executable.
[Target reports](isa-channels/targets.txt) cover the three baseline compilers.
AVX2 was selected. Higher Highway targets were skipped on this CPU.

| Median, µs | clang-cl baseline | clang-cl AVX2 | ICX baseline | ICX AVX2 |
| --- | ---: | ---: | ---: | ---: |
| Startup, file ready | 516508 | 501880 | 549856 | 552971 |
| 1 MiB ASCII | 34.76 | 29.57 | 34.40 | 26.99 |
| 1 MiB line endings | 151.04 | 88.41 | 140.42 | 80.78 |
| 1 MiB mixed UTF-8, production | 216.38 | 235.92 | 234.76 | 210.39 |
| 32 MiB ASCII ReadChunks | 24122 | 22546 | 20484 | 21643 |
| 32 MiB mixed ReadChunks | 28150 | 27132 | 26970 | 28658 |
| ASCII load through redraw | 72667 | 67981 | 68467 | 67798 |
| Mixed load through redraw | 72925 | 69763 | 72892 | 70796 |
| Mixed load, EOL stage | 2135 | 1768 | 2197 | 1450 |
| Contiguous insertion | 3068 | 3658 | 3691 | 3673 |
| Contiguous short edit pair | 1.63 | 1.75 | 1.72 | 1.80 |
| Contiguous brace forward | 759.58 | 273.56 | 425.91 | 268.46 |
| Gap brace forward | 782.69 | 272.71 | 429.21 | 291.78 |
| Chunked brace forward | 301.14 | 282.05 | 307.58 | 293.76 |
| Chunked brace reverse | 1371.71 | 1299.74 | 1232.64 | 1358.23 |

First UTF-8 calls at 128 bytes took 15.0 and 14.8 µs on the two baseline
images. Hot calls took 0.076 and 0.077 µs, versus 0.086 µs each when forced
to baseline. At 127 bytes production used the narrower implementation.
The existing 128-byte threshold remains appropriate for this workload.

The biggest difference was forward brace matching for contiguous and gap
storage. Those paths use wider masks in the dedicated builds. The separate
chunked path uses 16-byte scans in all builds. Keep the dedicated options
available. The compiler-dependent gap and slow reverse chunked traversal
warrant further investigation before retiring them. An EOL-only switch
cannot explain all the observed redraw differences. ReadChunks and
insertion also vary with compiler and layout. No net UI speedup, general
vendor recommendation or native AVX-512 result follows from these figures.

| Build | EXE bytes | ZIP bytes | Highest recorded process peak WS, bytes | Last successful wrapper build, seconds |
| --- | ---: | ---: | ---: | ---: |
| clang-cl baseline | 13245952 | 8537062 | 136142848 | 55.95 |
| clang-cl AVX2 | 13315584 | 8577019 | 135843840 | 236.81 |
| ICX baseline | 13147648 | 17829456 | 135905280 | 67.25 |
| ICX AVX2 | 13085696 | 17808852 | 136200192 | 252.35 |

Build times are incremental, include relinking and differ in work remaining.
They cannot compare compilation speed. Working sets exclude the startup
probe. CPU frequencies, affinity and filesystem caching were uncontrolled.
ICX initially encountered a sharing violation during parallel linking.
Serial linking succeeded. Nested diagnostic source copies needed
`GIT_CEILING_DIRECTORIES` set to their parent for the existing build-time
Git patch to apply independently of the outer worktree. Both dedicated
builds passed the SIMD, line-index, literal search, file and update tests.
Both baseline archives passed startup, nine-plugin loading, editing and
saving in every round.

## AMD channel comparison

The [Windows Server 2022 comparison job](https://github.com/missdeer/multipad4/actions/runs/51734885359/job/159939773819)
ran the two pre-dispatch channel candidates from PR head `b693f61` on
the same AMD EPYC 7763. Both selected AVX2. The
[1,512 samples](isa-channels/epyc-7763.csv) give median 32 MiB mixed
ReadChunks times of 10.238 ms (clang-cl 20.1.8) and 10.220 ms (ICX
2026.2.0). Corresponding load to redraw medians were 59.883 and
60.980 ms. See [runner details, tested merge SHA and image hashes](isa-channels/epyc-7763.txt).
The hosted VM and compiler versions differ from the local host. Compare
the channels within each run, without ranking CPU vendors across runs.

## Brace dispatch

The comparison above identified a large difference for forward contiguous
and gap-buffer matching. The [follow-up kernel](../../src/ScintillaBraceAvx2.inc)
uses the dedicated scan's pair of 32-byte comparisons and a 64-bit candidate
mask. Each side of the gap has an independent scalar tail. Scintilla still
checks nested depth, style and DBCS boundaries. The existing chunked path
returns before dispatch. Short searches, other compilers and unsupported
machines keep the previous code.

Only the clang-cl and ICX SSE4.2 builds add two non-inlined, target-specific
scan functions. Each call selects a direction once after a cached CPU
and OS state check using the UTF-8 guard. In both local Release builds
`llvm-objdump --disassemble --demangle --no-show-raw-insn Document.cxx.obj`
located all VEX vector instructions of this object in the two lambdas.
No LZCNT appeared. This inspection covers the non-IPO production objects.
The new tests run both directions at every gap position around 32-, 64-
and 128-byte boundaries, including explicit start positions.

The [first 12 rounds](isa-channels/brace-comparison.csv) and
[36-round repeat](isa-channels/brace-repeat.csv) used the
[initial binaries](isa-channels/brace-executables.csv) with all captures
by reference. ICX chunked traversal also slowed, despite returning before
the new dispatch. Moving the mutable scan state into the closure reduced
this sensitivity to code generation. The [24-round diagnostic](isa-channels/brace-pinned.csv)
compares both versions on logical CPU 4 during a concurrent test run.
`reference` is the initial prototype and `dispatch` is the revised build.
Use its [executable hashes](isa-channels/brace-pinned-images.csv) to identify
the variants. This run had higher tail noise.

For the [final comparison](isa-channels/brace-final.csv) rebuild
`literal_search_tests` at `b693f61` and with the dispatch change in the
same SSE4.2 build directories. Keep the before executables. Also use
the dedicated AVX2 builds above. Run `--storage-isa-benchmark` once per
variant per round, 36 rounds per compiler. Start with before, dispatch,
dedicated. Reverse on odd rounds and rotate the starting order left by
one every two rounds. Each complete match uses the same 1 MiB C++ body,
eight repetitions per process. No other build or test was active, and
affinity was unrestricted. [Program hashes](isa-channels/brace-final-images.csv)
identify this run. The table shows median / nearest-rank p95 in µs.

| Forward | Before | Dispatch | Dedicated AVX2 |
| --- | ---: | ---: | ---: |
| clang-cl contiguous | 774.37 / 969.81 | 270.36 / 367.91 | 284.72 / 407.16 |
| clang-cl gap | 775.39 / 978.92 | 267.42 / 314.11 | 295.15 / 364.91 |
| ICX contiguous | 434.31 / 491.77 | 279.45 / 337.99 | 274.27 / 356.88 |
| ICX gap | 428.07 / 447.14 | 271.53 / 305.94 | 276.67 / 332.45 |

Contiguous reverse medians fell from 347.81 to 330.88 µs for clang-cl
and from 376.36 to 327.66 µs for ICX. Both still trail the dedicated
reverse scan. Chunked forward medians went from 290.98 to 287.69 µs
for clang-cl and 293.32 to 309.99 µs for ICX. Chunked reverse medians
went from 1356.66 to 1209.00 and 1254.17 to 1332.89 µs respectively.
The remaining ICX difference in this unchanged path is unexplained.
Keep the measured dispatch for non-chunked views and keep the release
gate closed pending further hardware and regression checks. The latest
[upgrade exercise](ISA_UPGRADE.md) includes the dispatched scanner.
