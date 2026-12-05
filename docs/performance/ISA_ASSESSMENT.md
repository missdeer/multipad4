# ISA experiment closeout (#181)

Retain the guarded UTF-8 validation added by #213. Matched real ReadChunks calls
on 32 MiB mixed UTF-8 improved from 14.964 to 12.549 ms; every one of the nine
paired process medians improved (median paired difference -2.318 ms). ASCII was
effectively neutral (11.794/11.580 ms; mixed paired directions). Do not infer an
editor-wide speedup. The production UI results are noisy and have no consistent
direction across C++/HTML startup, editing, plugin and dispatch measurements.

Reject the additional AVX2 EOL-dispatch prototype. It improved its kernel and the
real loader's EOL stage, but failed to establish stable net load-to-paint benefit.
The production EOL code, CMake source list and SIMD regression source are restored
exactly to the parent revision. No additional runtime kernel is shipped here.

## Baseline, build and admission

Source base `4087be3f7433360a169fc7452e606748a9d93499` (tree
`443470d03e69f867b53fe2b1efd0e56965244f88`), Windows x64,
Intel Core i9-12900HK, MSVC 19.44.35228 (tool directory14.44.35207).
Application artifacts use Release `/O2 /Ob2 /DNDEBUG /MD /arch:SSE4.2`, IPO off.
Only the isolated UTF-8/EOL candidate translation units use `/arch:AVX2`.
The screening also records RelWithDebInfo `/O2 /Ob1 /Zi` separately. Builds use
the required login-shell wrappers, independent task-local cache, four compile
jobs and one linker. Timings run without concurrent build/test work.

Application variants differ only in the cached dispatch switches:

| Variant | UTF-8 AVX2 | EOL AVX2 | Production EXE SHA256 |
| --- | --- | --- | --- |
| B (`ui-both-off`) | Disabled | Disabled | `d8631e7249963f7f2d938955d2ed52210af3a06adc6375a8ea515d07d42c03e9` |
| A (`ui-eol-off`) | Enabled | Disabled | `840cd84a6551a006958c0b527c3cc883206c97509f165cb33e79997773e72339` |
| C (`ui-eol-on`) | Enabled | Enabled at4096bytes | `12a9b61072bac81cf2bed0dff880cab4bcdd32888f0dd3878ed5b5561dcd1501` |

The prior #182 application artifact was copied for possible reuse, but final
measurements use all three locally built variants above. Exact image manifests,
source bytes and original object/library/executable timestamps are in
[build-identity.json](isa-assessment/build-identity.json). The runner now admits
only distinct production/test-host hashes and the verified source→object→library
→test-host chain. The candidate additionally passed a test-only call-counter
assertion proving the guarded SSE4.2 build actually dispatched at4096bytes and
kept4095bytes on the baseline. Direct candidate, forced baseline, scalar counts,
guard pages, cross-vector tails and segmented CRLF checks passed.

An initial C artifact accidentally reused B's image because restoring bytes with
Copy-Item retained an old source mtime. Its hashes were detected before accepting
an EOL conclusion; all those rows are explicitly invalid and retained only under
[discarded-stale/](isa-assessment/discarded-stale/loader.csv). The two eligible
loader runs use the distinct C above after both product and test objects,
libraries and hosts were rebuilt. Final rejection again touched restored sources,
rebuilt and verified the chain; neither final library contains a SimdEol object.
See [final-build-identity.json](isa-assessment/final-build-identity.json).

The first loader invocation used the wrong flag `--large-test`, remained idle and
produced no accepted rows. Only that verified task-owned process was stopped;
the corrected command is `--large-file-test`. No task processes remained. The
roaming user's INI retained its pre-run modification time (Dec4 23:59:25); later
process invocations explicitly put their settings path under this worktree.

## Kernel and candidate decisions

[screening-ob1.csv](isa-assessment/screening-ob1.csv) and
[screening-release.csv](isa-assessment/screening-release.csv) each contain6444
timing rows, nine alternating samples per eligible case. Deterministic ASCII,
valid mixed Chinese/emoji and arbitrary-byte corpora span0,7,31,128,4096,1MiB,
16MiB. Expensive allocating codecs stop at1MiB. Both variants share one process;
the alternating order reduces drift. Strict Windows UTF-8 checks, independent
scalar EOL/character/column/search checks, full codec output equality and
round-trips, planar byte equality and scalar bitmap pixels run outside timing.
The process high-water mark includes setup and all kernels, so it is not a
per-kernel allocation or memory comparison. Short timings near clock overhead
do not establish a small-input speedup.

The standalone tool builds current SimdText/SimdGraphics as two namespaces. It
extracts unchanged Base64/Hex, HTML mapping and FileSearch ASCII-folding functions
using configure-time source anchors; extraction fails if those anchors change.
UTF-16 swapping and style interleaving are explicit loop models of the production
operations, including their allocation, not complete editor commands.

| Candidate | Evidence and disposition |
| --- | --- |
| UTF-8 validation | #213's existing AVX2 kernel retains identical strict results; actual mixed ReadChunks has the repeatable gain above. Retain its guarded dispatch. |
| Newline scan | Release1MiB ASCII kernel60.56→34.35µs; eligible loader EOL stage~18–20%faster. Overall load-to-paint is inconsistent; reject extra dispatch. |
| MeasureUtf8 | Ob1 count-only115.96→39.75µs becomes45.73→41.34µs with Ob2. Assembly shows register allocation/inlining rather than wider vector work; every production caller supplies tabWidth, whose measured column path is neutral. Keep existing16-byte implementation; no count-only kernel. |
| Forward/reverse search | Actual generated code calls MSVC STL `__std_search_1`/`__std_find_end_1` in both variants; it is not assumed scalar. Long-scan1MiB timings are neutral by ISA. Keep STL and existing CRT single-byte scan. |
| ASCII-fold search | Existing16-byte folding plus STL search changes only~7–8%in this model; copy/allocation/view preparation remain. Existing search tests/caller contracts remain. No new dispatch without real search gain. |
| UTF-8↔UTF-16 and byte swap | Existing strict Windows converters and byte-order loops are neutral across compiler ISA flags; preserve malformed-input, surrogate and failed-save contracts. No new conversion kernel. |
| Base64/Hex | Exact current plugin loops are neutral across ISA flags. #214 already reserves capacity. Pinned upstream Base64 is also scalar; its decoder stops at invalid bytes rather than enforcing the plugin's whitespace/padding errors, so it is not a behavior-preserving drop-in. No SIMD/dependency added. |
| HTML escaping | Exact WebTools mapping is neutral by ISA; conversion and variable-size entity output dominate this function. Keep its tested conversion/selection/undo path. |
| Style interleaving | Allocation and planar→interleaved loop model is neutral. Bundled WebTools/RichText use planar reads directly, avoiding the compatibility conversion. Do not add a kernel to that cold compatibility path. |
| Bitmap alpha | Existing AVX2 kernel gives24×24pixels~384→326ns; at larger images results vary. Toolbar generation is infrequent, and no UI gain justifies runtime dispatch. Keep existing SSE/AVX compile-time paths. Disabled AVX-512 branch was not blindly enabled; its `/8` loop lacks the active implementation's tail handling. |
| UTF-16 heuristic / indentation | Detector scans only a4096byte sample; its gain is sub-microsecond. Existing AVX2 indentation is slower on these corpora. Keep current paths. |

The new MSVC CI step records actual runner CPU/runtime capabilities and executes
the existing headless simd_boundaries target for each supported matrix ISA.
Unsupported CPU/OS/runtime feature sets are explicitly skipped. AVX-512 requires
F,BW,CD,DQ,VL in addition to AVX2 state; no local AVX-512 execution is claimed.
Runtime results from the current PR are recorded before closeout.

The isolated production object disassembly is archived for
[UTF-8](isa-assessment/utf8-production-disasm.txt) and
[rejected EOL](isa-assessment/eol-production-disasm.txt). EOL emits BMI1 ANDN;
both kernels are checked against all enabled compiler features, not merely the
AVX2 CPUID bit. The existing production guard requires XSAVE/OSXSAVE/AVX/FMA,
AVX2/BMI1/BMI2 and enabled XMM/YMM OS state. The observed code contains no LZCNT,
MOVBE, ADX or FMA operation; CI additionally checks LZCNT/MOVBE/POPCNT and all
baseline vector features before executing whole-ISA binaries. Microsoft documents
that `/arch:AVX2` permits FMA and associated BMI instructions:
[MSVC /arch](https://learn.microsoft.com/en-us/cpp/build/reference/arch-x64?view=msvc-170).

## Real operations and UI limits

The reproducible runner is
[RunApplicationBenchmarks.py](../../tools/isa-benchmark/RunApplicationBenchmarks.py).
It rejects optimized Python (`-O`) so its admission checks cannot disappear.
The shared private-desktop/UI controller is published with SHA hashes in
[#182's reproduction recipe](https://github.com/missdeer/multipad4/issues/182#issuecomment-7432763223).
Run with that helper and `fileio`, `loader`, or `ui`. All C++ benchmark/test
reference checks use unconditional Require/throw logic and remain active under
Release/NDEBUG.

FileIO uses existing `fileio_tests.exe --benchmark-read-paired <corpus>`, alternating
B/A over nine process pairs for ASCII and mixed32MiB. Each process internally
alternates five measured reference/production reads after warmup. Counts of
validated/delivered bytes and unchanged disk hashes are checked; this API-level
timing does not claim UI latency or hash the complete delivered stream. Full
fileio_roundtrip regressions independently verify content/fidelity/failure paths.
There are360raw rows in [fileio.csv](isa-assessment/fileio.csv).

The EOL candidate uses the existing `multipad4-tests.exe --large-file-test` with
MULTIPAD4_LARGE_TEST_SOURCE and MULTIPAD4_LARGE_TEST_E2E. Its test-only minimum was
lowered from300MiB to128bytes so the same checked full-loader/paint operation can
run on32MiB. It verifies normal editable mode, length/line count, EOF position,
128byte ranges at front/middle/end, edit/undo and close. The timer includes load
and synchronous paint. Whole-buffer hashing is not performed by this entry point.

| Eligible loader run | Corpus | A total ms | C total ms | A EOL ms | C EOL ms |
| --- | --- | ---: | ---: | ---: | ---: |
| 1 | ASCII | 71.413 | 69.152 | 2.325 | 1.870 |
| 1 | Mixed | 72.721 | 76.358 | 2.274 | 1.899 |
| 2 | ASCII | 70.874 | 69.410 | 2.439 | 1.945 |
| 2 | Mixed | 73.431 | 69.819 | 2.432 | 1.914 |

All valid rows are retained in [run1](isa-assessment/loader-run1.csv) and
[run2](isa-assessment/loader-run2.csv). Each has360rows; analysis uses production
`optimized` rows. Mixed paired process median differences flip from+3.307ms to
-5.536ms. That fails the stable net-benefit requirement, so the prototype is
archived as [rejected-eol.patch](isa-assessment/rejected-eol.patch) and removed.

The production UI controller ran nine alternating B/A/C processes for independent
1MiB C++ and HTML corpora,54rows in [ui.csv](isa-assessment/ui.csv). It checks
startup search selection, document lengths after edits/undo and plugin undo,
disk SHA256 and clean exit. It does not hash the whole editor buffer. Scroll and
styling timings are synchronous message-dispatch measurements on a private
desktop, not physical input-to-presentation or a population p99 guarantee.

| Corpus / variant | Startup median ms | Median per-run dispatch P95 ms | Worst dispatch ms | Median peak WS bytes |
| --- | ---: | ---: | ---: | ---: |
| C++ / B | 335.033 | 11.096 | 17.885 | 76042240 |
| C++ / A | 328.391 | 12.084 | 20.558 | 75972608 |
| C++ / C | 337.437 | 11.765 | 17.219 | 76029952 |
| HTML / B | 322.289 | 14.523 | 18.370 | 75423744 |
| HTML / A | 334.118 | 13.273 | 20.883 | 75370496 |
| HTML / C | 318.133 | 14.581 | 20.438 | 75407360 |

Directions vary; no editor-wide UI improvement or memory reduction is claimed.
Process working-set/commit peaks include startup and both plugins, with1ms
sampling for loader/FileIO processes (shorter peaks may be missed). Corpora were
resident/warm; filesystem cache, CPU frequency and affinity were not controlled.
No cold-cache, real input/IME, mixed-monitor or drag claim is made.

## Final local validation

After rejecting EOL, restored C++ sources were touched, the full Release build
was regenerated/rebuilt through the wrappers and the final source/object/library
and executable hashes/timestamps were checked. Product/test archive member lists
contain no rejected SimdEol object. The standalone matrix self-check and SSE4.2
guard-page CTest checks passed; the AVX2 guard-page executable also passed.

clang-format and repository-configured clang-tidy covered all changed/new C++.
An analysis-only compilation database removed MSVC PCH switches where needed.
Four mandatory C++ Core Guidelines passes plus Enum/A/NR coverage found and
fixed a benchmark-only exception-path HeapAlloc leak by giving HTML mapper output
RAII ownership. Its affected build/checks and review passed after the correction.

The complete64-test run passed63 and failed editor_integration at its existing
INI worker nonzero-exit assertion (RuntimeFeatureTests.h260),36.45seconds into
that test. No other suite/GUI task was active. Test-only diagnostics now report
the actual worker save phase/iteration/error or exception, parent exit code and
preserve failed INI profiles before cleanup. The single isolated diagnostic retry
passed53.04seconds; this is not described as a pristine full-suite pass or proof
that the intermittent failed save is resolved. The issue is tracked separately
as [#216](https://github.com/missdeer/multipad4/issues/216), with bounded headless
reproduction assigned to its own isolated worktree. No test was weakened.
The [failed attempt](isa-assessment/ctest-initial-failed.log) and
[diagnostic retry](isa-assessment/ctest-diagnostic-retry.log) are retained.

PR review identified that evidence must also survive the outer runtime cleanup.
The final diagnostic supervisor waits/reaps/closes every owned worker before the
unchanged aggregate assertion, captures each child's stdout/stderr, and copies
the stable failed profile beneath the test executable's failed-settings-profiles
directory. Copy errors are reported separately with error_code. A deliberate
delete-denying handle forced worker exit2/error1175; the
[failure-path self-check](isa-assessment/diagnostic-preservation-selfcheck.log)
removed its outer caller tree and verified that the INI and all four logs
survived. No workers remained. Normal settings_profile then passed7.11seconds.
Affected format/tidy/build checks and all four review passes passed again.
