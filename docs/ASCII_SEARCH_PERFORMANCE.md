# ASCII literal search (#142)

The production change scans forward, case-sensitive, single ASCII bytes in UTF-8
with bounded CRT `memchr` calls on each gap segment. ASCII bytes cannot occur
inside a valid multibyte UTF-8 character. Word checks still run on candidates.
DBCS, reverse, non-ASCII and case-insensitive searches keep their original
character advancement. Long patterns retain Sunday skipping, byte comparison and
the document's existing #139 preparation cache. No gap movement, allocation, new ISA
requirement, or persistent memory is added.

The issue baseline b6d56157 differs from measured base 57ebc44 by the #139
per-document shift-table cache in this function (plus unrelated host changes).
The comparison deliberately includes that cache on both sides. This is the
combined result with optimization 2.4, rather than crediting its gain again.
Production and test generated Document.cxx copies both include the change;
existing indicator batching and selection tracking transforms are preserved.

## Reproduction

Use the repository wrappers to configure/build with BUILD_TESTING=ON, then change
the task-local CMake cache CMAKE_BUILD_TYPE to Release and rebuild through the
wrapper. Save literal_search_tests.exe from base 57ebc44 with the new test fixture
as tmp/baseline.exe; rebuild with the production change as tmp/optimized.exe.
Run each executable with --benchmark, --benchmark-mixed and --benchmark-short.
Interleave baseline/optimized/optimized/baseline, redirect stdout CSV and stderr
process counters. Do not run builds or other benchmarks concurrently.

Fixture: deterministic 1 MiB 'x' bytes, or the same with UTF-8 中文 at every
16-byte offset before inserting hits. Short control is 128 bytes. Patterns are
`a` repeated length-1 followed by `b`, lengths 1,2,4,8,16,64,65. Density 0 inserts
one at each length+1 stride, density 1 every 4096 bytes, density 2 inserts none.
Each scenario warms three times, then records 30 rounds per process; every
result position, length and hit count is checked. Find Next reports a batch mean,
not individual event latency. Input remains ordinary full Scintilla; no mapped
document path is involved (all inputs are below 300 MiB). Font/DPI/rendering
do not participate in the document-only benchmark.

Hardware: Intel Core i9-12900HK, Windows x64; MSVC 19.44.35228, Release /O2 /Ob2,
SSE4.2. No custom SIMD kernel: use the platform CRT implementation rather than
duplicating its bounded scan/compare dispatch. Timing builds have metrics OFF.
CSV work counters from that build are zero and must not be interpreted as actual
candidate/preparation counts. For these corpora candidate-prefix matches equal
hits (background contains no 'a' or 'b'); candidate word filtering is separately
covered by regression tests. Process CPU and peak private/working set counters
include setup and all scenarios, not just the matching loop.

## Correctness and limits

Both baseline and changed implementations pass the independent byte oracle
across every gap location and every forward subrange of mixed ASCII/CJK/emoji,
malformed UTF-8, CRLF, word options and long patterns. Existing tests cover
reverse search, real DBCS trail bytes, different code pages, cache transitions,
replacement and undo/redo. Protected-page pattern buffers check lengths around
16/32/64 bytes and ranges shorter than the pattern; document buffers still use
Scintilla's allocator (not a guard-page allocator). The ordinary editor fixture
also checks two consecutive case-sensitive single-byte Find Next operations.

No visual behavior changes. Manual IME, drag and multi-monitor DPI interaction
were not repeated. Measurements are local observations; CPU frequency and
affinity were not locked, and 60 samples per scenario do not establish a
population p99 guarantee.

## Results and decision

Raw final samples and process counters are in `performance/ascii-search/`.
`summary.csv` contains median Find All microseconds over 60 samples per variant.

| UTF-8 1-byte search over 1 MiB | Base us | Changed us |
|---|---:|---:|
| ASCII dense | 7512.90 | 7139.00 |
| ASCII every page | 760.85 | 34.15 |
| ASCII absent | 751.95 | 26.75 |
| Mixed CJK dense | 9001.75 | 6601.40 |
| Mixed CJK every page | 1851.55 | 33.60 |
| Mixed CJK absent | 1736.75 | 25.00 |

Missing ASCII scans fall from about 0.734 to 0.026 seconds/GiB wall time;
mixed input falls from about 1.696 to 0.024 seconds/GiB. These are scan-only wall
throughput estimates, not CPU-time measurements; per-process CPU/peak memory are
provided separately. The 128-byte control is near timer resolution; raw values
must not be treated as a precise sub-microsecond latency estimate.

The split-memcmp prototype (reproducible patch and median summary retained)
improved dense 64-byte search from 1022 to 412 us, but added overhead for short
patterns: 2-byte dense 5962 to 6738 us and 4-byte dense 4277 to 4697 us, even with
the memcmp branch restricted to lengths >=8. It is not shipped. A dedicated
long-pattern loop could isolate the cost but is deferred; the measured single
byte fast path solves the linear candidate scan without widening that change.
The final unchanged long-pattern path still shows timing variation: 2-byte sparse
ASCII is 983 versus 1143 us (16% slower), while other cases improve or remain
close. No universal gain is claimed outside the selected fast-path conditions.

Release builds pass. The initial selected CTest run passed 7/7 (143.60 seconds),
including literal_search, file_replace, file_replacement_integration,
fileio_roundtrip, ordinary_search_storage, editor_integration and
lsp_editor_integration. Later ordinary_search_storage repeats fail in the
unmodified CompletionBudgetTests.h:100 (missing posted completion message),
including after restoring and rebuilding baseline Document.cxx. A later
editor_integration run reaches the same shared fixture failure. This is a
pre-existing UI-test/environment limitation, not waived as a passing result.
The isolated new `multipad4-tests --ascii-search-test` and the document oracle
pass with the final code. Full 56-test suite was not repeated.
