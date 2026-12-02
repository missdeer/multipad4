# Sparse lexer checkpoints (#135)

JavaScript and HTML can now restart long interpolation spans at a recent safe
line boundary. Each lexer instance owns a document-identity-bound checkpoint
cache. Each snapshot copies the complete active interpolation stack and lexical
context, not only the line-state mask. Eligible boundaries are every 128 lines,
in default JavaScript state while inside an interpolation; HTML also retains
embedded-language, tag, CSS, escape and fold state. Other boundaries keep the
original restart algorithm. Lookback is limited by a checkpoint only when the
normal backtracking path actually reaches it; unrelated later spans still use
their normal restart state.

Before lexing, invalidate every checkpoint at or after the original requested
start (before any backtracking). A preceding snapshot therefore describes an
unchanged prefix. Changes to properties, keywords, document identity or code page
clear the cache. Normal lexer replacement/destruction releases it. No pointer
to document storage is kept. Edits before the first checkpoint take the original
path. Suffix results are fully replayed; there is no speculative early stop based
only on matching masks. Shared-document views use the document's lexer instance.

Only documents with at least 256 lines allocate a cache; cache size is capped at
256 entries and checkpoint stack depth at 256. Older regions/deeper syntax use
ordinary backtracking. This bounds snapshot memory below roughly a MiB per
eligible lexer instance, depending on allocator overhead. Short documents select
a separately instantiated loop with checkpoint branches compiled away. All other
18 BacktrackToStart callers retain their existing behavior. JavaScript/HTML are
the verified pilots; no claim is made for other lexer grammars.

## Correctness

The document test builds a 1024-line nested-template corpus in each pilot.
Sixty deterministic edits per language insert comments, newlines, unclosed
templates and braces in the tail; each insertion, undo and redo is compared with
a fresh full lex byte-for-byte, including every line state and fold level.
Cross-line deletion/undo, 300-level nested templates beyond the snapshot depth
cap, CRLF, CJK/emoji, separate document/lexer lifetimes, property/keyword and code
page transitions are exercised. Existing lexer configuration and behavior
baselines remain unchanged. The host baseline test additionally configures normal
`.js`/`.html` documents, edits inside a long interpolation and compares styles,
line states and folds with a freshly configured editor document.

## Reproduce

Measured baseline is 57ebc44; the issue's b6d56157 lexer code is identical in the
changed areas. #139's unrelated search cache is present on both measured sides.
Final branch is synchronized onto 77d1162 (#142); that search-only change does not
alter this lexer benchmark. Production/test copies receive the modified lexlib
and lexer sources through the existing CMake transforms; no transform is removed.

Use MSVC wrapper configuration/build in a task-local cmake-msvc-build. Set its
CMAKE_BUILD_TYPE cache entry to Release and rebuild through the wrapper. Save
the resulting literal_search_tests.exe for original versus changed lexer sources
as tmp/baseline.exe and tmp/optimized.exe. Run:

```
python tools/benchmark_lexer_checkpoints.py tmp/baseline.exe tmp/optimized.exe docs/performance/lexer-checkpoints
```

The runner executes baseline/changed/changed/baseline in separate processes and
captures live retained-process CPU/peak commit/working-set counters. No other
builds/benchmarks ran during measurement. Intel Core i9-12900HK, Windows x64,
MSVC 19.44.35228, /O2 /Ob2, SSE4.2, metrics OFF. Font/DPI/render backend do not
participate in this document-only work. All inputs remain under 300 MiB and use
ordinary Scintilla storage; mapped-view behavior is outside this change.

Deterministic corpus starts with `const x =` and an outer template interpolation,
contains 32/1024/16384 copies of `    ({value: ` followed by a nested template
`inner ${42}` and `, pattern: /a+/g}),` with LF, then closes the outer template.
HTML wraps this in a script tag plus a style tag and configures real binary HTML
options and tag/script keyword lists. Each sample inserts a byte eight lines
before the end, times incremental lex/fold, removes it and restyles before the
next round. Three warmups then 30 samples per process; two processes give 60
samples per scenario. Raw rounds are retained; frequency/affinity are not locked.

## Results

| Language / lines | Baseline median us | Checkpoint median us |
|---|---:|---:|
| JS / 32 | 13.70 | 13.90 |
| JS / 1024 | 391.50 | 52.30 |
| JS / 16384 | 6644.95 | 55.30 |
| HTML / 32 | 16.35 | 14.80 |
| HTML / 1024 | 447.20 | 60.15 |
| HTML / 16384 | 6743.95 | 61.40 |

The initial unspecialized prototype increased short HTML median from 14.6 to
17.2 us; selecting separate short-file loops removes its per-character cache
checks. Final short JS varies by 0.2 us (1.5%); no universal small-file speedup is
claimed. Large spans improve about 110–120x here, smaller eligible spans about
7.4x. Per-process CPU and peak memory are in process.csv; increased snapshot
memory and initial full-lex cost are included there. These are replay-loop
measurements, not OS event-to-paint p99 guarantees.

Work counters use a separate enabled instrumentation pass (`--checkpoint-metrics`)
and are not used as final timings. 16K-line JS changes backtrack/submitted bytes
from 753270/753691 to 5520/5941; HTML from 753224/753735 to 5520/6031. Instrumented
raw samples are adjacent to final timing samples. No custom SIMD is needed after
removing the repeated prefix replay.

No visual behavior change. Manual IME/drag/multi-monitor checks were not repeated.

MSVC Release build passes after synchronization to 77d1162. Four focused CTests
(lexer_configuration_baseline, lexer_behavior_baseline, lexer_inventory_coverage,
literal_search) pass in 2.34 seconds; fileio_roundtrip and editor_integration pass
in 45.19 seconds. The full test suite was not repeated.
