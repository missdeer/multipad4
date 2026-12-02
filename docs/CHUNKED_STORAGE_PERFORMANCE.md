# Ordinary Scintilla chunked byte storage (#134)

Ordinary documents retain the existing gap until a document of at least 1 MiB
receives a second edit more than 1 MiB from its gap. Text and style storage then
use an augmented treap of local-gap leaves (24 KiB initial payload, 32 KiB limit).
Per-reader SplitView caches and the mutation-only edit path preserve locality. Empty leaves disappear; adjacent small
leaf nodes coalesce. Existing line/index vectors, undo history, save points and
per-line notifications keep their coordinate/CRLF/UTF-8 behavior. Duplicating the
line index inside byte-tree nodes would add per-edit work without replacing a
consumer, so subtree summaries contain bytes; exact line summaries stay in the
existing indexed line model (including #136 batch deletion).

Lexers receive a cached segmented SplitView. Search, range reads, styles, SIMD
link and forward/reverse brace scans cross leaves without flattening the file.
Sequential byte reads reuse the current span. Small gap views keep their original
two-segment path. IDocument's continuous pointer API remains noexcept: text
materialization capacity is allocated during fallible promotion/mutation, and
pointer requests fill that backing storage without allocation. A within-leaf
range can borrow its existing contiguous bytes. Mutations invalidate borrowed
views/pointers as before; no persistent pointer is kept across edits. Styles do
not reserve unused continuous backing. Tree split nodes and inserted data are
allocated before destructive tree updates so allocation failure cannot discard
the original tree. Public save/autosave callers retain their existing error paths.

Promotion is deliberately delayed: initial prototypes promoted every large file
and filled leaves completely, making local typing 10–20x slower by repeatedly
splitting/deleting tiny boundary leaves. Headroom and retaining the original gap
for local work remove that regression. The final design trades additional memory
and one promotion pause for repeated distant-edit throughput; the costs below are
part of the decision, not omitted startup work.

## Reproduction

Measured original-source baseline is 29a7af4 (includes #136/#142); final branch
also includes #135's lexer checkpoints, which do not participate in this
document-only storage loop. The issue's b6d56157 predates #136 batch deletion and
#139 search cache; both are retained. Baseline source is restored for ILexer,
LexAccessor, CellBuffer, Document and ScintillaBase while compiling the same test
fixture. Compare saved `literal_search_tests.exe` binaries with:

```
python tools/benchmark_chunked_storage.py tmp/baseline.exe tmp/optimized.exe docs/performance/chunked-storage
```

Use repository configure/build wrappers, task-local build caches with
CMAKE_BUILD_TYPE=Release, MSVC 19.44.35228 /O2 /Ob2, SSE4.2. Machine: Intel
Core i9-12900HK, Windows x64. Baseline/changed/changed/baseline process order,
three warmups and 20 recorded rounds per scenario/process (40 samples total).
No competing build/test ran during this final measurement. No CPU affinity or
frequency lock. Font/DPI/rendering do not participate. Peak counters and CPU
include all setup, promotion, checks, range copies and all scenarios, rather than
being attributed solely to the timed inner loop.

Inputs are deterministic 128 B, 16 MiB and 128 MiB 'x' bytes with LF at each
80-byte offset. All use ordinary full Scintilla, not the host's >=300 MiB mapped
path. Local/end/multipoint rounds each perform 32 insert/delete pairs; insertion
is `!`, deletion restores the original. Search is absent case-sensitive ASCII
`z`. Linear requests insert at zero, materialize the pointer, checksum a byte per
page and delete the insertion. Edited scenarios first perform two endpoint edit
pairs, explicitly recording first/second cold-jump latency before the warm loop.
Final bytes and all per-round checksums match the original-source baseline.

## Final medians (microseconds)

| Work | 16 MiB original | 16 MiB changed | 128 MiB original | 128 MiB changed |
|---|---:|---:|---:|---:|
| Local 32 edit pairs | 6.10 | 6.70 | 6.20 | 6.70 |
| Alternating ends, 32 pairs | 68460.60 | 8.20 | 575105.20 | 9.00 |
| Multipoint 32 pairs | 2781.65 | 10.50 | 34123.70 | 14.05 |
| Search before distant edits | 504.85 | 524.60 | 7690.30 | 7145.40 |
| Search after promotion | 386.00 | 613.15 | 7897.00 | 8463.45 |
| Linear pointer before promotion | 1955.25 | 1245.10 | 18729.30 | 12599.40 |
| Linear pointer after promotion | 1963.45 | 1247.20 | 18794.35 | 12736.80 |
| Cold first jump | 2253.00 | 2092.05 | 18943.65 | 17117.85 |
| Cold second jump / promotion | 2281.05 | 22606.70 | 19536.55 | 185439.70 |

The second jump now includes tree construction, style promotion and backing
reservation: roughly 23 ms/185 ms here. Later distant edits recover that cost,
but a user performing only two such jumps pays the extra latency. Search after
128 MiB promotion regresses about 7% (16 MiB regresses 59%); this segmented-scan cost is retained as an
explicit tradeoff. 128-byte edit batches change from 3.5–3.85 to 3.7–4.15 us
(roughly 0.5 us per 32-pair batch); single search values are near timer resolution
and do not support sub-microsecond latency claims. Raw distributions are retained.

Process CPU is 17.75/17.77 s original versus 3.17/3.22 s changed. Peak private
commit increases from about 524 MiB to 901 MiB; peak resident working set from
about 525 MiB to 829 MiB. These include the 128 MiB input/reference and copies.
This is a material memory increase, largely from tree leaf headroom and reserved
continuous text backing; it preserves the existing pointer contract. No claim is
made that the mapped-file path should use this implementation.

The source-level relocation bound explains the distant-edit result: 32 full
endpoint gap moves in each of text and styles move about 8 GiB per 128 MiB round.
After promotion each local gap moves at most 32 KiB, bounding equivalent leaf
movement by 2 MiB for 64 moves, plus logarithmic tree metadata work. This is an
algorithmic bound derived from the fixture, not instrumented DRAM traffic or a
measured SplitVector call counter. Linear pointer materialization still copies
the entire text when invalidated; its full cost is timed above.

## Correctness and limits

The direct buffer fixture compares 2000 deterministic random/endpoint edits,
cross-leaf range reads and repeated full pointers with std::string. The full
Document fixture compares 120 edit/undo/redo sequences with exact bytes and line
starts, styles and literal positions; it covers split CRLF, malformed UTF-8,
CJK/emoji, DBCS trail-byte ambiguity, promoted forward/reverse brace matching,
full deletion/reinsertion and pointer reads followed by further edits. The normal
editor fixture loads >2 MiB C++, promotes via distant edits, recolors, uses Find
Next, materializes the public pointer, edits again and saves/reloads exact bytes.
Existing 16 MiB autosave capture and save/replacement integration tests pass.

Four focused CTests (file_replacement_integration, autosave_capture,
lexer_behavior_baseline, scintilla_line_index) pass in 26.05 seconds; Release build,
direct storage/document oracles and the host pointer/edit/save fixture pass.
Full-suite results are recorded in the PR. No visual behavior changes; manual
IME/drag/multi-monitor interactions were not repeated.

The final read path has no shared mutable leaf cache: concurrent wrapping readers
may traverse one document safely. An eight-reader regression checks independent
ranges/bytes concurrently against the reference. After this correction, Release
build and the document oracle pass, with autosave_capture, lexer_behavior_baseline
and editor_integration all passing (43.74 seconds). The earlier complete suite
passed 58/58 (243.02 seconds). Final raw timings above are from the corrected code.
