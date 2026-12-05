# Buffered read pipeline experiment (#223)

Baseline: `8bc37ee6d27ebd3727d26796883f47db6823499a` (merged #220).
Small/ordinary measured source: `75d09735c0d4ebcb91079c1fffeb1a96a3f5698e`.
Large measured source: `a2717823b4297509a501ef1d5a0c40dc8744acad`.
Their executable identities are in the raw data directory. No production read,
save, mapped-view, lazy-loading, scheduling or cancellation policy is changed.

## Compared implementations

A is the current buffered `ReadChunks`. D uses one persistent synchronous read
producer. B submits one native `OVERLAPPED` request with an event, without a
producer thread. Both candidates reopen the existing handle with `ReOpenFile`,
retain sequential-scan/cache policy, and use two bounded 16 MiB windows plus
encoding lookahead. The next offset comes from the existing `ChunkEnd` decoder
boundary. Prefetch writes the next buffer while validation, decoding and the
synchronous consumer retain the current buffer. Completion precedes swapping or
reuse. Fallback drains the old request before resetting the transactional
candidate; exceptions and cancellation retire requests before releasing storage.

The hooks are compiled only with `MULTIPAD4_SEARCH_TEST_HOOKS`; the production
executable cannot select them. There is no ready awaitable dependency, so C is
not added. This experiment does not change asynchronous save behavior.

## Measurement contract

Twenty independent process sessions per size and implementation; one warm-up and
one measured read/load per encoding in each process. A/D/B order rotates by
session. Fixtures are deterministic ASCII, multibyte UTF-8, UTF-16LE and explicit
Latin1, with CRLF. Nominal UTF-8 sizes are approximately 4 KiB, 20 MiB and 320 MiB;
actual disk/decoded sizes and SHA-256 identities are recorded separately. The
large inputs exceed the editor's 300 MiB large-document threshold in decoded
size. They are not a 5 GiB or memory-pressure experiment.

The file probe uses an owning string consumer. The UI probe uses real MDI
`NewDocument(false)` followed by `EditorDocument::LoadFile`, for all A/D/B sizes,
so the streaming policy is matched. It records return to a fully editable
Scintilla document and completion of the first content `WM_PAINT`; it does not
measure monitor scanout. Small/ordinary `MainFrame::Open` controls retain the
normal product policy and are reported separately, never subtracted as a
pipeline speedup. Existing mapped/lazy paths remain production behavior and are
covered by regression tests; their timing is not claimed by this buffered-only
comparison.

Every measured load checks the full UTF-8 contents, length, line count, EOF
positioning, append/undo and the saved state outside the timing interval. Failure
injection additionally verifies retention of the prior editor document. The
contract test checks split UTF-8/UTF-16 characters, CRLF, late invalid UTF-8
fallback/rollback, consumer exceptions, cancellation with prefetch outstanding,
allocation failures, short reads, GB18030 four-byte boundaries and file-version protection. Write sharing
prevents concurrent truncation; delete-sharing replacement tests retain the
opened version. Synthetic short reads are not presented as a real truncation
race on an unlocked file.

Open, request submission/read waiting, validation, decode, consumer and editor
insertion/line scan stages are retained. Pipeline read timing includes submission
and consumer-side waiting, not the overlapped request's physical service time;
phase values cannot establish a disk throughput gain. `GetProcessIoCounters`
reports logical process read bytes/operations. Page faults include soft faults.
Physical I/O and memory-bandwidth attribution are unavailable with the baseline
profiling restriction; no causal hardware claim is made from these counters.

`MemorySampler` spans reading/loading through first paint and records sampled
private/working-set peaks and sample counts. These can miss allocations shorter
than the sampling interval. Endpoint resource snapshots are labeled separately;
they do not count the retired D producer. CPU uses `GetProcessTimes` and is
quantized on this machine; zero/one-tick results are not evidence of zero CPU or
small percentage savings. Cancellation tail is measured from cancellation in
the first consumer callback until `ReadChunks` returns/throws and owns no pending
request. A one-chunk small file can already be complete; this is not UI-reset or
SMB cancellation latency. D can wait for its synchronous read during retirement,
and neither candidate establishes request-level cancellation for uncontrollable
network I/O.

The same machine/toolchain/ISA as #220 is used: Windows 11 Pro 10.0.26300,
i9-12900HK, 20 logical processors, approximately 32 GiB RAM, MSVC 19.44,
RelWithDebInfo `/O2 /Ob1 /DNDEBUG`, x64 SSE4.2. Files are local and warm after
fixture generation and warm-up. There is no controlled cold-cache or available
SMB run. Builds, tests, static analysis and the other issue's measurements are
serialized around the collection windows.

The summarizer reuses #220's fixed 2,000-resample bootstrap and MAD/CI rules.
Each encoding/size is compared with its contemporaneous A, not November's read
optimization or #220's differently sized fixtures. Quantized CPU and logical
read counts remain raw observations, not percentage adoption gates.

## Result: retain the current production path

Neither candidate qualifies for production adoption under #220's frozen rules.
D demonstrates a real local-hot pipeline benefit: large ASCII editable median
improves from **205.953 to 162.102 ms (21.29%)**, with disjoint median confidence
intervals, exceeding its 19.83% variability-adjusted target. Its first-paint
improvement is 19.84%, below that metric's 20.94% required effect. Other D editable
improvements do not clear their variability-adjusted thresholds. These are not
proof that pipelining never helps.

Both candidates add approximately **16 MiB** to sampled large-load private peaks,
with confidence intervals entirely above A's frozen memory bounds in every large
encoding. D additionally regresses the cancellation-tail gate for large ASCII,
UTF-8 and UTF-16; B regresses it for UTF-8 and UTF-16. For ASCII the median tail is
0.657 ms in A, 4.429 ms in D and 1.114 ms in B (the B difference does not exceed A's
frozen regression bound). These secondary regressions rule out the isolated D
latency win. Additional latency sampling cannot make either candidate pass the
already decisive large-load memory gate, so the adoption decision is not left
inconclusive by overlapping latency intervals. D ASCII UI CPU medians are 203.125 / 265.625 ms for A / D, in coarse
GetProcessTimes units; no small percentage CPU claim is made.

B has **no qualifying editable-time gain** at any measured size/encoding. Its
large medians range from 4.56% slower to 0.26% faster. Small/ordinary cases do not
establish a general benefit either. Physical I/O and memory-bandwidth counters
are unavailable, so these observations do not identify a hardware cause for B's
result. No old 1.66x example, mapped-reader optimization or coroutine claim enters
this decision. Keep the small-file, mapped/lazy and buffered product policies.

The following are independent-session medians in milliseconds. Compare variants
within a row; input sizes differ by encoding on disk.

### Complete streamed editable time

| Nominal UTF-8 size | Encoding | A | D | B |
|---|---|---:|---:|---:|
| small | ASCII | 28.857 | 29.263 | 27.247 |
| small | UTF-8 | 26.851 | 31.159 | 25.881 |
| small | UTF-16LE | 26.768 | 26.411 | 26.194 |
| small | Latin1 | 26.674 | 27.107 | 26.092 |
| 20 MiB | ASCII | 55.171 | 53.554 | 54.272 |
| 20 MiB | UTF-8 | 48.861 | 53.180 | 54.338 |
| 20 MiB | UTF-16LE | 87.395 | 94.634 | 88.328 |
| 20 MiB | Latin1 | 99.777 | 104.697 | 100.965 |
| 320 MiB | ASCII | 205.953 | 162.101 | 215.352 |
| 320 MiB | UTF-8 | 213.602 | 174.630 | 222.247 |
| 320 MiB | UTF-16LE | 848.561 | 770.978 | 856.888 |
| 320 MiB | Latin1 | 1098.135 | 1051.185 | 1095.330 |

### First completed content paint

| Nominal UTF-8 size | Encoding | A | D | B |
|---|---|---:|---:|---:|
| small | ASCII | 33.280 | 33.144 | 31.428 |
| small | UTF-8 | 47.303 | 55.694 | 48.864 |
| small | UTF-16LE | 48.118 | 48.418 | 47.338 |
| small | Latin1 | 31.755 | 32.235 | 31.057 |
| 20 MiB | ASCII | 71.245 | 71.290 | 71.471 |
| 20 MiB | UTF-8 | 215.674 | 216.206 | 217.626 |
| 20 MiB | UTF-16LE | 247.952 | 254.512 | 248.642 |
| 20 MiB | Latin1 | 109.769 | 115.852 | 112.960 |
| 320 MiB | ASCII | 223.329 | 179.023 | 232.100 |
| 320 MiB | UTF-8 | 370.627 | 329.120 | 378.050 |
| 320 MiB | UTF-16LE | 1006.805 | 930.581 | 1014.060 |
| 320 MiB | Latin1 | 1110.465 | 1062.280 | 1106.180 |

### Large-load resources and retirement

| Encoding | Private peak A / D / B (MiB) | File cancellation tail A / D / B (ms) |
|---|---:|---:|
| ASCII | 685.97 / 702.06 / 701.88 | 0.657 / 4.429 / 1.114 |
| UTF-8 | 687.54 / 703.42 / 703.47 | 0.596 / 4.285 / 1.193 |
| UTF-16LE | 867.84 / 883.73 / 883.78 | 0.998 / 1.693 / 1.607 |
| Latin1 | 1104.74 / 1120.34 / 1120.29 | 1.306 / 2.151 / 1.812 |

[All 1,360 summarized metrics and bootstrap intervals](performance/buffered-pipeline-2026-12-05/summary.csv)
and [explicit target/regression comparisons](performance/buffered-pipeline-2026-12-05/comparisons.csv)
include file phases, ordinary Open controls, CPU, logical reads, faults and sampled
memory. No p95/p99 is reported from 20 sessions.

## Reproduction, identity and validation

From an isolated repository worktree, keep build/temp directories local and do not
run other builds, tests, reviews or measurements during collection:

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build,tmp | Out-Null
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
$env:TEMP = Join-Path $PWD 'tmp'
$env:TMP = $env:TEMP
ctest --test-dir cmake-msvc-build --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File tools/measure_buffered_pipeline.ps1
python tools/summarize_buffered_pipeline.py docs/performance/buffered-pipeline-2026-12-05
```

The delivered small/ordinary run completed at source 75d0973. The large run used
`-Sizes 320` at a271782 after adding queue servicing before each warm/measured
load, outside its timing/paint scopes. Each size's A/D/B uses the same executable
and protocol. Both use the same window size and topmost visibility setup.
Full-sweep reproduction at the final code services the queue at every size.

Initial long UI loops missed content paints even with a visible, nonminimized,
1167x668 editor. Frame-wide/direct redraw alone and topmost alone were insufficient;
normal Windows queue servicing between large loads made all 20 A/D/B sessions
pass. Do not infer a proven kernel/ghost-window cause from this observation.
Earlier visibility trials and incomplete large sessions are preserved in
`pre-visibility`, `preliminary-large` and `pre-pump-large`, excluded from summaries.
The final small/ordinary samples all observed paint and are compared only with
variants from their own phase; no cross-phase speedup is claimed. Start/end large
executable hashes match. The first archived run's missing final executable hash is
disclosed in its audit identity note rather than reconstructed.

Wrapper builds succeed. The local 66-test run initially timed out in two GUI tests
while another issue's workloads ran; all other runnable checks passed and the
single-instance check was expected to skip. Fully isolated GUI/contract reruns
passed (3/3, 99.12 s), accounting for **65 passed checks plus one expected skip**.
The final expanded boundary contract passed again (3.79 s); the rebuilt large UI
A/D/B dry check and all 20 recorded sessions per variant/size pass full correctness.
Raw validation logs are retained alongside the samples. A post-measurement
portability correction uses the existing wide Windows argument parser in the
console probe. Unicode-path fixture/read checks passed in all four encodings;
its pipeline and timed regions are unchanged. The expanded contract passed again
in 3.83 s after that correction. Recorded timing samples were not rewritten.

Every C++ commit passed clang-format, clang-tidy and the four required C++ Core
Guidelines chapter-group reviews; a transient peak-memory measurement finding was
fixed and re-reviewed. FileIO tidy used its non-PCH multipad_files_tests compile
entry, avoiding MSVC PCH ingestion by clang. The benchmark and TestMain translation
units cover the new headers. No production visual change requires a screenshot.
CI and PR delivery are recorded in the linked GitHub issue/PR.

Unmeasured: controlled cold cache, SMB, 5 GiB/memory pressure, physical disk I/O,
kernel waits and memory-bandwidth attribution. The mapped/lazy path is retained and
regression-tested but not newly timed here. The test-only synchronous retirement
strategy does not establish production cancellation on uncontrollable I/O; this
report makes no such adoption claim.
