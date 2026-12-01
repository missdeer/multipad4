# Scintilla performance 1.1: bounded long-line preparation

This report records issue #133 against source baseline
`b6d56157ca7e90b19780fff42384983077b3539a`. The local, untracked
`SCINTILLA_PERFORMANCE.md` is preserved. Production and test generated sources
contain the change; existing indicator batching, selection generation and link
adaptations remain enabled.

## Implementation and bounds

Short lines retain heap storage. Long lines retain contiguous indexed arrays in
Windows demand-zero virtual storage, so drawing still uses direct character,
style and position accesses. Preparation copies a 64 KiB prefix block plus
4 KiB lookahead instead of copying and clearing the entire line. Lookahead keeps
the existing segment subdivision and character-boundary decisions intact.

Sparse checkpoints retain measured segment boundaries and cumulative widths.
Text/style notifications invalidate from a preceding checkpoint, including a
conservative 4 KiB rewind. Style spans invalidate every touched cached line;
single-line changes examine at most three slots, and multiline changes visit
the covered document-cache range or the bounded page cache. The retained prefix includes its original
tab advance and measured shaping segments. Line-count changes and existing
font/configuration invalidation discard reuse. Painting and X hit-testing demand
enough measured width for the viewport; explicit position requests prepare the
necessary prefix. EOL style and terminator sentinels preserve the original CR/LF
behavior. Printing and bidirectional paragraphs retain complete preparation.

The 64 KiB candidate was retained after the measurements below showed bounded
first-screen traffic and lower interactive latency. It is an internal work
budget, not a user setting. Virtual address space and commit charge still scale
with full line length. Physical page touches initially follow the prepared
prefix; visiting the end eventually touches the full arrays. Existing cache
eviction frees the mapping, including checkpoint storage. This design preserves
the direct indexed access contract without adding a lookup to each glyph access.

## Matched measurement

Machine: Intel Core i9-12900HK, 14 cores / 20 logical processors; Windows 11 Pro
10.0.26300. Compiler: MSVC 19.44.35228, x64 Release `/O2 /Ob2 /MD`, SSE4.2.
Scintilla window: 1000×600 with native margins/scrollbars, 96 DPI, Consolas 11 pt, GDI, UTF-8, no wrapping, no lexer,
one cursor. All corpora are exactly N repetitions of ASCII `a`; input inserts `b`
at position zero with the real `WM_CHAR` handler. Undo/redo and every resulting
byte are checked outside the timed phases. Both variants must return identical
middle/end coordinates for every sample.

The benchmark links the actual, uninstrumented production Scintilla core. It
times synchronous `WM_PRINTCLIENT`, `WM_CHAR` plus paint, and actual position
queries in fixed-size offscreen Scintilla windows. File reading, host lexer
detection and session restoration are outside these timings. Separate visible
window captures validate the rendering.

One complete pair warms the process/font paths. Fifteen fresh-process pairs
alternate baseline/optimized execution order. Each process visits 128 B, 1 MiB,
8 MiB and 32 MiB inputs in that order. Raw samples are in
[issue-133-long-line-layout.csv](issue-133-long-line-layout.csv). Quantiles use
nearest rank; with 15 samples, the observed p95 and p99 both equal the maximum.
They describe these samples, not a population tail estimate. The recorded core
is `f1e7281`; subsequent compiler-initialization and multiline-style invalidation
fixes do not change the layout work in this unstyled single-line workload.

Median milliseconds:

| Bytes | First paint baseline → optimized | WM_CHAR + paint baseline → optimized | Middle baseline → optimized | End baseline → optimized | Total process CPU baseline → optimized |
|---|---:|---:|---:|---:|---:|
| 128 | 0.296 → 0.325 | 0.096 → 0.137 | 0.0047 → 0.0052 | 0.0040 → 0.0043 | 0 → 0 |
| 1 MiB | 9.888 → 1.067 | 8.471 → 2.122 | 0.0150 → 1.986 | 0.0046 → 2.470 | 15.625 → 0 |
| 8 MiB | 37.733 → 1.319 | 71.050 → 2.650 | 0.0243 → 22.621 | 0.0050 → 22.381 | 109.375 → 46.875 |
| 32 MiB | 152.289 → 3.631 | 290.375 → 4.681 | 0.0229 → 88.579 | 0.0047 → 93.282 | 437.5 → 296.875 |

At 32 MiB, observed p95/p99 first paint is 156.887 → 5.138 ms; input plus paint is
325.190 → 5.562 ms. The 128-byte first-paint p95 is 0.559 → 0.666 ms. Its median
paint/input costs increase by 0.029/0.041 ms in this sample; no small-file speedup
is claimed. Process CPU uses
Windows process kernel+user times and includes worker threads. Its coarse
15.625 ms resolution explains zero for the tiny control.

The cost moves to the operation that needs distant layout: middle/end queries
now perform deferred work. The baseline input operation has already prepared
the complete line. End access is therefore slower in this sequence; front
painting/input and total CPU improve. Paragraph shaping and printing still incur
their required complete-layout cost.

## Work and memory

Counters exist only in generated test sources. These diagnostic runs are
separate from the uninstrumented timing run. Complete counter output is retained
in [baseline](issue-133-layout-work-baseline.txt) and
[optimized](issue-133-layout-work-optimized.txt) records.

Representative 32 MiB first paint:

| Work | Baseline | Optimized |
|---|---:|---:|
| Character bytes copied | 33,554,432 | 69,633 |
| Style bytes copied | 33,554,432 | 69,633 |
| Position bytes cleared | 268,435,488 | 557,056 |
| Segment bytes measured | 86,016 | 65,536 |
| Layout storage bytes requested | 335,544,480 | 336,199,680 |
| Process working set immediately after paint | 465,772,544 | 130,154,496 |
| Process private bytes immediately after paint | 459,431,936 | 458,690,560 |

The extra committed capacity allows small edits to reuse the allocation.
Immediate physical working set falls substantially, but private commit does not.
After end access, median process peak private bytes are 542,240,768 → 543,457,280
and peak working set is 466,268,160 → 465,629,184. These process peaks include the
document, corpus and undo buffers and all earlier input sizes. They do not show
an eventual whole-document memory saving.

The insertion diagnostic copies 33,554,433 → 201,729 character bytes and the same
number of style bytes; its multiple control queries remain bounded. Default
files of at least 300 MiB use the host mapped path. These tests directly create
ordinary Scintilla documents below that threshold; no mapped-path gain is
claimed or mixed into the results.

## Equivalence and verification

The standalone regression compares cached results with fresh layouts in all four
layout-cache modes after
front, block-boundary, middle and end insert/delete operations. It covers full
byte preservation, undo/redo, UTF-8 character boundaries, CP932 DBCS, tabs,
combining characters, emoji, ligatures, CJK, Arabic, wrapping, style changes,
font changes, zoom, shared-document views, horizontal scroll/hit-testing,
keyboard movement and printing. DirectWrite bidi uses a paragraph larger than
64 KiB to exercise complete preparation, plus a small mixed-script geometry
case. Style regressions use the container lexer with a real style buffer and
assert style bytes. A multiline style span after an edit on a later cached line
checks that pending prefix reuse cannot retain old widths. Different CR/LF styles
exercise EOL sentinels with EOL visible and hidden.

Visible test-window exports for first screen, middle, end, horizontal hit-test,
hidden/shown EOL and mixed-script bidi rendering are pixel-identical to the
baseline at the tested settings. Captures stay in ignored temporary storage and
are not committed. The Unicode capture was visually inspected. Actual IME
composition, drag interactions and physical multi-monitor DPI transitions have
not been manually exercised; font/zoom invalidation is covered automatically.

Validation results are recorded in the PR after syncing with the default branch.

## Reproduction

Build the branch using the repository wrappers. The configure wrapper selects
RelWithDebInfo, so change only the generated cache entry
`CMAKE_BUILD_TYPE:STRING=RelWithDebInfo` to `CMAKE_BUILD_TYPE:STRING=Release` before
the build wrapper. Confirm `/O2 /Ob2` in the build log; wrapper exit status alone
does not propagate all Ninja failures.

For a baseline, use another isolated worktree of this branch and restore only
`EditView.cxx`, `EditView.h`, `Editor.cxx`, `PositionCache.cxx`, and
`PositionCache.h` under `3rdparty/notepad4-scintilla/scintilla/src/` from the stated
baseline SHA. This keeps the same harness, generated-source adaptations and
compiler configuration. Build both worktrees independently, then run:

```powershell
python tools/benchmark_long_line_layout.py <baseline>/cmake-msvc-build/long_line_layout_benchmark.exe <optimized>/cmake-msvc-build/long_line_layout_benchmark.exe tmp/long-line-paired.csv
```

The script validates four input sizes and coordinate equivalence before writing
all 120 measured rows. Local captured baseline production/test libraries in
`tmp/notepad4_scintilla_benchmark_baseline.lib` and
`tmp/notepad4_scintilla_baseline.lib` also enable corresponding baseline harness
targets for the same comparison without keeping another build tree.

Run `long_line_layout_tests --metrics` for work counters and
`long_line_layout_tests --capture` for visible test-window artifacts. Run CTest
for host integration. The normal benchmark's production core and the production
application do not contain the counter hooks.
