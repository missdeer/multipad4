# Lazy index synchronization experiments (#180)

Decision: retain the existing lazy index and its synchronization. Neither tested
candidate established a stable benefit. No production code or build setting changes.

## Identity and workload

Source baseline: `be395027509bc7cecf5ab287b7614c503578661b`.
Windows x64, Intel Core i9-12900HK (14 cores, 20 logical processors),
MSVC 19.44.35228, RelWithDebInfo `/O2 /Ob1 /DNDEBUG -MD -Zi`, SSE4.2.
All builds used the repository MSVC wrappers in an isolated worktree.

The probe creates an immutable 8,000,000-byte UTF-8 string containing 400,000
20-byte CRLF lines. Each of one or eight threads performs 10,000 checked
`LineCount` and `PositionFromLine` pairs against the same snapshot, selecting
line `(iteration * 7919) % 400001`. The expected position is `line * 20`.
A barrier releases the threads together. Warm runs call `LineCount` before
timing; cold runs start with an unmaterialized index. This is index coldness,
not physical disk cache coldness: the source is memory-backed.

Each executable runs seven repetitions of each combination. An initial
baseline/candidate pair was followed by four pairs with alternating order.
Raw samples, checksums and indexed-block counts are in `lazy-index/`.
The source object measured 312 bytes in both first-candidate builds; this is
not the per-node index allocation size or a peak process-memory measurement.

## Candidate 1: publish immutable node summaries

Replace `Document::Node`'s optional summary with a `Summary` and an atomic
readiness flag. Compute outside the existing node mutex, acquire the mutex to
publish only once, and release-store readiness. Readers acquire-load readiness
before reading the immutable summary. Exceptions leave readiness false;
concurrent builders can retry. Snapshot shared ownership retains node lifetime.
Source index publication and duplicate cold block construction remain unchanged.

Medians across 35 repetitions per combination (milliseconds):

| Readers | Index | Baseline | Candidate |
|---|---|---:|---:|
| 1 | cold | 18.323 | 18.666 |
| 1 | warm | 12.400 | 12.476 |
| 8 | cold | 114.689 | 111.631 |
| 8 | warm | 106.841 | 107.628 |

The small cold difference does not establish an overall improvement. Warm
queries did not improve. Cold eight-reader runs built a median 750 baseline
blocks and 778 candidate blocks, versus 123 unique blocks: removing the outer
summary lock does not eliminate competing block construction.

## Candidate 2: serialize construction of each leaf block

Retain the original node summaries. Hold each source leaf's existing mutex
through `Build` and publication instead of building outside it. Failed builds
publish nothing and release the mutex. This avoids duplicate construction but
also makes readers wait for an individual 64 KiB build; it does not add a
cancellation-aware wait or parallel traversal scheduler.

Seven screening repetitions produced medians of 17.852/12.518 ms for one
cold/warm reader and 122.013/121.744 ms for eight cold/warm readers. The cold
block count became exactly 123, but eight-reader latency was worse. This
screening result does not justify adoption or a performance claim; no further
candidate matrix was run.

## Correctness and limits

Candidate 1 built successfully and passed `lazy_document`, including an
additional eight-reader regression checking CRLF at the 64 KiB boundary,
cancellation/retry, position/line correspondence, retained snapshots and an
edit during reads. The test does not force a particular thread interleaving.
Changed ranges passed clang-format and clang-tidy; the four required C++
chapter reviews found no introduced issue. The candidate and temporary test
were then reverted. Candidate 2 built and passed every probe checksum but
did not receive the full candidate correctness gate; it was also reverted.

These results do not prove that every possible lock-free index, parallel line
builder or directory queue is slower. They provide no evidence for changing
the current bounded traversal, search thresholds or sorting behavior. No new
parallel traversal is adopted, so existing CRLF composition, cancellation,
retry, memory/handle bounds and publication semantics remain in force.
Disk-cold files, peak memory, real UI latency and larger directory workloads
were not measured here.

Retained-baseline validation: PR #207's final source
`86394ad9edc6c2aca03066a1fa77420773b95096`, merged as
`857296503f5a2c3b8cf4f203b230ea8d995d02a1`, built successfully and passed all
63 CTest checks on a private Win32 desktop (488.65 seconds), including
`lazy_document`, `search_retirement` and `file_search`. Its 24 build CI jobs
passed. This closeout has identical production/test/build source to that
validated baseline; its only changes are this report and raw measurements.
Neither rejected candidate is represented as having passed that full suite.
