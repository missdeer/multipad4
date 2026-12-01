# Selection deduplication (#137)

Baseline: `b6d56157ca7e90b19780fff42384983077b3539a`. The original nested
comparison/erase algorithm is retained for fewer than 64 ranges and allocation
failure. Larger sets use one zero-initialized open-addressed table, keyed by both
document position and virtual column, followed by stable compaction in the same
pass. Entries refer to retained ranges. Nonempty ranges are never discarded.
The main index subtracts every discarded original index at or before the original
main index, including when the main range itself is discarded.

The table occupies `8 * bit_ceil(2 * rangeCount)` bytes on x64 (256 KiB at 10,000
ranges), performs one allocation, and is released on return. No mutation precedes
the only allocation; `bad_alloc` falls back to the original implementation. Hash
lookup has expected linear total work; adversarial collisions and the allocation
failure fallback retain a quadratic worst case. No threads or ISA-specific code
are needed.

## Reproduction and correctness

Machine: Intel Core i9-12900HK, 14 cores / 20 logical processors, Windows 11 Pro
10.0.26300. Compiler: MSVC 19.44.35228 x64, SSE4.2, Release `/O2 /Ob2 /DNDEBUG`,
the same runtime and executable configuration for baseline and optimized tests.
The wrapper initially selects RelWithDebInfo; the task-local generated
`CMakeCache.txt` build-type entry was changed to Release before rebuilding through
`bash -lc "cmake-build cmake-msvc-build"`. No wrapper or project default changed.

`selection_dedup_tests` links the production Scintilla library, whose Selection
source is compiled directly; the generated Editor/Document adaptations are kept.
Its fixed seed 137 checks the entire retained sequence, main index and selection
mode against the old algorithm: distinct, identical, grouped, mixed nonempty,
virtual-space, rectangle/line mode, boundary counts 63/64, 1,000 random sets,
and allocation failure. The allocator failure is injected before the actual
production call; storage is unchanged when fallback begins.

The existing editor integration test also exercises 100 carets through typing,
rotation, undo/redo, Backspace and clipboard paste. Undo/redo restores text but
does not promise to retain every caret; the fixture explicitly reconstructs the
carets before checking the next operation.

Run the wrapper build and CTest, then:

```powershell
.\cmake-msvc-build\selection_dedup_tests.exe --benchmark > kernel.csv
$env:MULTIPAD4_SELECTION_BENCHMARK = "$PWD\keys.csv"
.\cmake-msvc-build\multipad4-tests.exe --smoke-test
```

For the baseline editor executable, replace only `Selection::RemoveDuplicates`
with its baseline version, rebuild with the same wrapper, and save the test
executable beside the optimized executable so both use identical runtime files.
Restore the optimized source, update its modification time, and rebuild before
the optimized run. Do not compare differently configured builds.

Kernel corpus: positions `i` (distinct), `0` (identical), or `i % 100` (grouped),
zero virtual columns. Counts are 1, 10, 100, 1,000 and 10,000. Three warmup rounds
precede 30 samples; baseline and optimized order alternates each round. Setup and
correctness comparisons are outside timing. Reference comparison/move counters
run separately, with compile-time-disabled counters in timed baseline calls.
Production code contains no timing instrumentation. The failure-injection
allocator is inactive during timing and used identically for both algorithms.

Editor corpus: `"ab\n"` repeated once per caret, with each caret initially between
`a` and `b`. Selection setup is outside timing. Each sample sends `WM_CHAR('x')`,
then times Backspace separately and verifies the complete original text. Undo
storage is cleared outside timing. Three warmup rounds precede 30 samples per
count. These are synchronous command latencies, excluding a later paint.
The small documents use full Scintilla, never the >=300 MiB mapped-file path.
The existing application settings, font, DPI and rendering backend are shared
between both executables; this change does not affect drawing.

## Measurements

Raw samples and results are stored in `performance/selection-dedup/`.
Builds and the other agent's benchmarks were paused for the final measurements.
Sub-microsecond single-caret timings are below useful timer resolution; the
unchanged small path is the relevant control.

At 10,000 ranges, the old algorithm performs 49,995,000 comparisons for distinct
carets. Identical carets require 9,999 comparisons and 49,985,001 range shifts;
the grouped case requires 504,900 comparisons and 24,987,600 shifts. The new
path visits 10,000 inputs, hashes each empty range once, and retains respectively
10,000, 1, or 100 ranges. These three ordered corpora require no survivor moves.
Mixed-order compaction is checked separately in the randomized regressions.

Typing empty ranges does not normally call deduplication, so it is a control,
not evidence of a large typing speedup. Backspace exercises the actual caller.
Whole-process CPU and sampled peak private memory include corpus setup and the
rest of the smoke suite; they do not isolate the kernel's temporary table.

No visual behavior changes. Manual IME/drag/multi-monitor checks were not repeated;
the change only removes duplicate empty ranges and preserves existing ordering.

### Kernel latency (microseconds, p50 / p95 / p99)

| Ranges | Corpus | Baseline | Optimized |
|---:|---|---:|---:|
| 1 | distinct | 0.00 / 0.10 / 0.10 | 0.00 / 0.10 / 0.10 |
| 1 | identical | 0.00 / 0.10 / 0.10 | 0.00 / 0.10 / 0.10 |
| 1 | grouped | 0.00 / 0.10 / 0.10 | 0.00 / 0.10 / 0.10 |
| 10 | distinct | 0.20 / 0.30 / 3.10 | 0.20 / 0.30 / 0.30 |
| 10 | identical | 0.10 / 0.10 / 0.10 | 0.10 / 0.10 / 0.10 |
| 10 | grouped | 0.20 / 0.20 / 0.20 | 0.20 / 0.30 / 0.30 |
| 100 | distinct | 12.80 / 12.90 / 13.00 | 0.50 / 0.60 / 0.60 |
| 100 | identical | 1.40 / 1.40 / 1.40 | 0.60 / 0.60 / 0.60 |
| 100 | grouped | 12.80 / 13.00 / 13.00 | 0.40 / 0.70 / 7.80 |
| 1000 | distinct | 1046.10 / 1249.90 / 1346.40 | 3.80 / 9.00 / 10.50 |
| 1000 | identical | 88.80 / 114.90 / 205.60 | 2.60 / 3.60 / 6.30 |
| 1000 | grouped | 164.80 / 175.70 / 182.00 | 3.00 / 5.00 / 7.40 |
| 10000 | distinct | 106030.60 / 133974.80 / 146709.10 | 74.10 / 111.70 / 119.60 |
| 10000 | identical | 26207.50 / 28727.30 / 29096.30 | 43.80 / 60.30 / 108.10 |
| 10000 | grouped | 13600.30 / 14519.10 / 14760.90 | 39.20 / 60.50 / 62.20 |

### Real editor latency (microseconds, p50 / p95 / p99)

| Ranges | Operation | Baseline | Optimized |
|---:|---|---:|---:|
| 1 | typing | 201.2 / 567.3 / 781.3 | 218.9 / 450.3 / 538.4 |
| 1 | Backspace | 126.8 / 387.4 / 553.9 | 141.3 / 204.3 / 357.7 |
| 10 | typing | 264.4 / 475.5 / 759.3 | 279.7 / 482.9 / 515.0 |
| 10 | Backspace | 195.0 / 363.7 / 374.8 | 206.9 / 283.9 / 442.4 |
| 100 | typing | 1185.7 / 1434.7 / 1787.7 | 1142.9 / 1568.3 / 2769.2 |
| 100 | Backspace | 885.2 / 1291.7 / 1371.7 | 873.8 / 1235.5 / 1657.3 |
| 1000 | typing | 11622.2 / 13333.0 / 16480.7 | 11916.6 / 13109.2 / 53840.2 |
| 1000 | Backspace | 9344.0 / 11566.0 / 11866.7 | 8887.0 / 10370.2 / 21958.5 |
| 10000 | typing | 236618.0 / 458748.0 / 484920.0 | 205033.0 / 285832.0 / 354126.0 |
| 10000 | Backspace | 346756.0 / 526461.0 / 544078.0 | 189457.0 / 260818.0 / 368944.0 |

The 10,000-caret Backspace median falls from 346.756 ms to 189.457 ms (45.4%).
Other per-caret edit work still dominates after deduplication. Small UI samples
are noisy; no small-input speedup or tail-latency guarantee is claimed. With
30 samples, p99 is the maximum sample, not a reliable population p99 estimate.
The 64-range cutoff retains the original code for the 1/10-range controls; the
100-range kernel already improves substantially. The cutoff is conservative,
not claimed to be the optimal hardware-independent crossover.

Kernel runs alternate baseline/optimized each round. Editor runs used unchanged
settings in baseline/optimized/baseline order; the first baseline was discarded
because a concurrent six-second functional test overlapped its tail. The clean
optimized and repeated baseline are reported. This is a limited paired experiment,
not a randomized long-duration editor study.

Whole smoke benchmark processes consumed 66.56 CPU seconds baseline and 57.20
optimized. Sampled peak private memory was 131.81 MiB baseline and 121.71 MiB
optimized; peak working set was 209.64 and 209.73 MiB. Sampling every 500 ms can
miss short private-memory peaks; these whole-process numbers are contextual, not
proof of a kernel memory saving. The exact new temporary allocation at 10,000
ranges is 256 KiB, and the original small path allocates nothing.

Validation: wrapper Release build completed without errors; 54/55 initial CTest
checks passed, including editor integration and the new differential test. The
remaining lexer inventory check identified an existing stale source line reference
(UpstreamUI.cpp 677 -> 678); after refreshing that metadata, it and the differential
test passed again. Both final baseline and optimized benchmark smoke runs exited 0.
No functional source or lexer baseline was changed to hide a failure.
