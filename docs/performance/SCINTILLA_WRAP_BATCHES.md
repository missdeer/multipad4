# Scintilla performance 3.1: wrap worker batching (#140)

## Baseline and integration

The starting revision is `57ebc44`; final integration includes `29a7af4` (#136 and
#142). Relative to the issue baseline `b6d56157`,
Editor.cxx contains the existing long-line interaction/time-budget changes from
#133 (10 added lines); EditView.cxx has the lazy layout/partial-position changes.
The comparisons retain these changes. Work is synchronous: the worker context,
surface, immutable document and style data remain alive until all callbacks
finish. Long lines are left for the UI-thread loop, whose segment workers are
allowed to parallelize; short-line workers retain CallerMultiThreaded to prevent
nested parallel work.

The prototype claims at most 16 contiguous lines through a relaxed compare/exchange
and halves the range until its indexed byte extent is at most 16 KiB. A single
line can exceed the byte budget and is still claimed once; existing long-line
dispatch handles it. No document bytes are copied to schedule a batch.

No new pool lifetime or asynchronous ownership is introduced. Each batch uses
the current system thread pool and waits before publishing heights, as before.
The project performance report's 3.1 item is tracked by this focused document;
the user's untracked SCINTILLA_PERFORMANCE.md is left untouched.

## Correctness checks

WrapBatchTests.cpp uses the normal native Scintilla window API with GDI/default
and DirectWrite, Page and Document layout caches, annotation-bearing short,
multilingual, mixed long/short, ordinary wrapped, and tiny documents. It forces
pending wrapping through EnsureVisible, hashes every line's wrap count and
display height, verifies annotation height, and checks the first visible document
line after widths 320, 960 and 640. Repeated runs must produce identical hashes.
The baseline, single-thread, fixed-line and byte-budget executables emit the same
hashes, allowing an external comparison of all results.

The normal long-line-layout, editor integration and file I/O checks complement
this targeted check. Closing each test window after the worker wait exercises
worker-context destruction. No worker survives publication or accesses a new
document generation. Background wrapping is separately tracked in #141.

## Measurement method

Machine: Windows, Intel Core i9-12900HK, 14 cores / 20 logical processors.
Compiler: MSVC 19.44.35228, Release `/O2 /Ob1 /arch:SSE4.2`, 96 DPI,
Consolas 11 pt. All variants use the same generated source adaptations and host.
These full Scintilla inputs are below 300 MiB; the mapped-file host is not used.
No mapped-path result is claimed.

The harness resets the document then wraps all pending lines. Round zero is
cold; rounds 1–6 reuse the same text and layout cache as a warm resize/reopen
control. Each scenario runs with both cache modes and both rendering technologies.
The normal input has 20,000 lines of either a short ASCII literal, multilingual
words, or long/short mixtures (20,000-byte lines every 997 lines). The small input
has 20 lines. The ordinary-wrap control has 1,000 lines of 100 repeated ASCII
word groups. Generators are in the test source.

Final timings use uninstrumented production objects. The separate metrics binary
counts claim attempts, successful claims, processed lines, cache locks and wait
nanoseconds, pool create/submit and wait times, and longest worker; the existing
layout metrics count measured bytes. Instrumented timing is diagnostic only.
Process CPU uses GetProcessTimes and has coarse resolution for tiny cases;
private memory is the process peak including earlier scenarios.

## Selected implementation and results

Retain the 16-line / 16-KiB cap and retrieve each batch's cached layouts under
one lock, holding shared pointers until that batch finishes. The prefetch tests
every claimed line's cache eligibility, including an interior caret line. Page
cache slots may be replaced but each distinct layout remains alive through its
shared pointer. No two workers claim the same line. This reduces cache-lock
operations on Document cache from 20,001 to 1,251 for the short corpus.

Work objects are not retained across calls: measured create/submit costs are
microseconds while measurement and cache lock contention account for much more
time. Reusing work would add lifetime management without addressing that cost.

The final clean sequence was baseline / chosen / chosen / baseline, with seven
rounds per case, the first discarded. This gives 12 warm samples per result;
the empirical p95 is the largest of these samples and is not a robust tail
estimate. This focused pass omitted the expensive multilingual-only scenario,
which had already been measured in the full comparison. All final hashes match.

| Renderer / cache | Corpus | Baseline median → chosen (ms) |
|---|---|---:|
| GDI / Page | short | 1.803 → 1.689 |
| GDI / Document | short | 7.841 → 3.960 |
| GDI / Page | mixed long/short | 5.590 → 5.292 |
| GDI / Document | mixed long/short | 8.084 → 3.722 |
| GDI / Document | ordinary wrapped | 0.542 → 0.301 |
| DirectWrite / Page | short | 1.819 → 1.719 |
| DirectWrite / Document | short | 8.574 → 3.887 |
| DirectWrite / Page | mixed long/short | 6.521 → 5.615 |
| DirectWrite / Document | mixed long/short | 8.387 → 3.564 |
| DirectWrite / Document | ordinary wrapped | 0.510 → 0.293 |

The tiny 20-line case stays below parallel thresholds, at approximately
0.007–0.023 ms. GDI ordinary-wrap Page control is 1.585 → 1.593 ms, a 0.5%
increase in this sample; other focused Page cases are flat or faster. No new
parallel threshold was needed. Cold-round results, CPU and peak-private memory
are retained in the CSV rather than hidden in the warm summary.

The byte-only prototype did little for cached layouts (GDI short Document
7.351 → 7.112 ms in the full comparison); cache batching is the useful change.
Fixed-line claims with cache batching gave similar Document results but weaker
Page short controls (GDI 1.956 vs budgeted 1.716 ms, DirectWrite 1.919 vs 1.567).
The byte cap keeps uneven/long-line task sizes bounded without adding a task
queue or a second scheduling mechanism.

The single-thread comparison illustrates the tradeoff: short Page 6.877 ms vs
baseline 1.892 ms, whereas warm Document 2.029 vs baseline 7.351 ms. The chosen
implementation reduces lock contention while retaining useful parallelism for
uncached or newly measured lines; warm Document still has parallel overhead.

Corrected diagnostic counts for one warm GDI short Document round: claim attempts
20,021 → 1,274, cache locks 20,001 → 1,251, line visits remain exactly 20,001.
Pool setup 6.9 → 5.5 microseconds, pool wait 6.091 → 3.757 ms and longest worker
6.007 → 3.649 ms. Summed lock wait is 40.3 → 56.7 ms across workers; fewer longer
locks can accumulate more aggregate wait while reducing total completion time.
This does not claim a decrease in every contention metric.

Raw final rounds and diagnostic metrics are under [wrap-batches](wrap-batches),
with [summary.csv](wrap-batches/summary.csv). `bench-2-*` are the clean full
four-variant experiment before cache batching, `cache-*` the cache-batch
prototype comparisons, and `clean-*` the final uninstrumented ABBA plus corrected
metrics. Elapsed times in instrumented files are not used for the final
performance table.

## Reproduction

From a clean checkout, create ignored `tmp/EditorWrapBaseline.cxx` from the parent
Editor source using `git show 29a7af4:3rdparty/notepad4-scintilla/scintilla/src/Editor.cxx`.
For the Single variant replace `Editor::Editor() {` with the same declaration
followed by `hardwareConcurrency = 1; UpdateParallelLayoutThreshold();`. For Fixed,
use the current source and replace the byte-budget `while` condition with `false`.
Save these as `tmp/EditorWrapSingle.cxx` and `tmp/EditorWrapFixed.cxx`.

```powershell
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
./cmake-msvc-build/wrap_batch_Baseline.exe --focused
./cmake-msvc-build/wrap_batch_tests.exe --focused
./cmake-msvc-build/wrap_batch_tests.exe --focused
./cmake-msvc-build/wrap_batch_Baseline.exe --focused
./cmake-msvc-build/wrap_batch_metrics.exe --metrics-focused
./cmake-msvc-build/wrap_batch_baseline_metrics.exe --metrics-focused
```

`--bench` includes the expensive multilingual Page scenario; `--focused` omits
only that scenario. No worker counters are compiled into production.

## Limits

MSVC Release build passed after merging #135 (`65cc8be`). Targeted wrapping and
long-line tests passed. Full CTest passed 56/59 under concurrent compiler load;
the unrelated directory-watcher test hung and was stopped after 149.74 seconds,
and both editor smoke variants failed their existing completion-budget checks.
An isolated idle rerun passed all three (2.52 / 46.22 / 41.03 seconds), so each of
the 59 tests has passing evidence. The interrupted broad run is not reported as
an unconditional pass. Latest-head CI results are recorded in the PR.

This change does not move wrapping off the UI thread; its bounded synchronous
pool wait remains. The multilingual Page scenario can still take around 1.2s
in GDI or 0.28s in DirectWrite in this synthetic corpus, dominated by measuring
uncached text, with no meaningful win from claims alone. Those results support
measuring a separate asynchronous non-visible-line design in #141; they do not
justify closing that issue as unnecessary.

No visual output was changed, so screenshots are not applicable. Physical IME,
drag and multi-monitor DPI checks were not performed. Rapid programmatic width
changes and both renderer paths are covered by the targeted regression.
