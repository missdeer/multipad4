# Repeated literal search preparation (#139)

Baseline issue source: `b6d56157ca7e90b19780fff42384983077b3539a`.
The implementation starts at `40c0d8d548a60425d1525c73d3c390449eaad583`, including
#137 and #138. Their changes do not modify Document::FindText. All compared
executables contain the same surrounding code and harness.

Each Document now retains one shift table, a copied pattern of at most 64 bytes,
its length and direction. Only MatchCase literal patterns of 2–64 bytes use the
cache. The table depends on pattern bytes, length and direction; word options,
code page and current document text do not change its values. Character-boundary,
range and word checks still run against current text and settings on every call.
Changing those settings therefore needs no table invalidation. Empty/single-byte,
case-insensitive and regex paths keep their existing behavior. Longer patterns
use the existing local table and are never copied into retained storage.

The cache adds 2,128 bytes per x64 Document, including padding, and introduces
no heap allocation. Its lifetime is the owning Document; FileReplace's local
Document naturally bounds it to one operation. It retains the last eligible
small query across intervening long/regex queries. Matching never retains a text
view or caller string pointer. Document edits, undo/redo and gap movement can
reuse the table because it contains no text-dependent positions.

## Method and reproduction

Hardware: Intel Core i9-12900HK, 14 cores / 20 logical processors; Windows 11 Pro
10.0.26300. Compiler: MSVC 19.44.35228 x64, Release `/O2 /Ob2 /DNDEBUG`, SSE4.2.
All builds use the MSVC wrappers. The task-local generated cache is changed from
the wrapper default RelWithDebInfo to Release before the wrapper build.

Save a baseline executable built with the original Document.cxx and the new
header/harness, then restore the optimized Document.cxx and build the cached
executable. The shared expanded header keeps field offsets and harness object
layout identical, isolating preparation costs. This control deliberately does
not measure the original smaller Document object's footprint; the additional
2,128-byte storage is reported separately. Measured sizeof(Document), including
the existing generated host adaptations, is 2,832 bytes in these benchmark builds.
The generated production and test sources retain indicator batching, selection
generation, lexer metrics defaults and existing link adapters.

```powershell
bash -lc "cmake-build cmake-msvc-build"
.\cmake-msvc-build\literal_search_tests.exe --benchmark > find.csv 2> find-process.txt
.\cmake-msvc-build\file_replace_tests.exe --literal-benchmark > replace.csv 2> replace-process.txt
```

The first benchmark constructs ordinary native Scintilla Documents with styles
disabled and undo collection disabled, as appropriate for search-only storage.
Each contains 1 MiB of `x`. A pattern is `a` repeated length-1 times followed by
`b`. Lengths are 2, 4, 8, 16, 64 and 65. Dense matches occur every length+1 bytes;
sparse matches occur every 4096 bytes; missing cases insert none. Every returned
position and length is checked, not just the count. The text remains unchanged.

`find_all_us` measures repeated Document::FindText calls through exhaustion.
`find_next_mean_us` measures a following batch of 128 dense or 4 sparse/missing
queries and reports average time per call. Its percentiles are percentiles of
batch means, not GUI input-latency percentiles. The host Find Next method and
Replace All command are checked separately by integration tests. Font, DPI and
rendering are absent from these core workloads; no painting speedup is claimed.

`cold_first_us` is one initial query per newly constructed scenario, before
warmups. Its repeated column values are the same observation, not independent
cold-start samples. Three warmups precede 30 samples per scenario per process.

The second benchmark calls the actual files::ReplaceContents implementation
on 64 KiB corpora with the same lengths/densities, replacing every match with `Q`.
It verifies the entire final text and count against an independent string
replacement. Timings include Document construction, matching, mutation, hit and
replacement archives and output construction; input/output disk commits are
outside this in-memory replacement phase. The native host and disk integration
paths are covered by the related CTest checks. Neither workload can select the
host's >=300 MiB mapped mode; mapped-file throughput is not part of these results.

Final uninstrumented run order is baseline/cached/trusted/trusted/cached/baseline.
Builds and other agent workloads were paused. Each variant supplies 60 samples
per scenario. CPU and Windows peak process commit/private and working-set
counters are read from the live benchmark process; these include setup and all
scenarios, not just the matching loop. No CPU frequency or affinity lock was
applied; raw samples expose run-to-run drift. With 60 samples, nearest-rank p99 is
the maximum observation, not a reliable population p99 guarantee.

## Scoped-state comparison

The `trusted` executable is a restricted immutable-query prototype: the first
call prepares its table, and later calls in the same synthetic forward-only
loop trust that query instead of repeating key validation. Every query in these
loops is programmatically constant for the Document's lifetime. A reproducible
patch is included with the raw data. This prototype does not implement the
mixed-query contract of the public function and is not shipped; the general
production function validates the current bytes and direction on every call.

This isolates the possible saving from an explicitly prepared per-operation
state, with no extra general API. It saves additional core lookup time for short
patterns. Full replacement results are mixed: for 2-byte dense replacement it is
slightly slower than the validated cache, while some other lengths improve.
Even the 65-byte fallback, whose algorithm is unchanged by this prototype, varies
between binaries/runs, so small differences cannot be assigned solely to key
validation. The production choice retains the existing full query contract and
the verified Document cache. The prototype remains evidence of residual cost,
not a claim that the validated cache is the fastest possible scoped API.

## Preparation counts and regression checks

Enable `MULTIPAD4_LITERAL_SEARCH_METRICS:BOOL=ON` in the generated task-local
CMake cache and rebuild with the wrapper to count preparation in the test variant
only. Counters are per thread. Production/default OFF builds contain no added
counter instructions. Instrumented timing values are discarded; only work counts
are reported. Run `literal_search_tests --verify-cache-metrics` for the exact
pattern/direction/option transition trace in `cache-keys.csv`.

At 2-byte dense input, one 1 MiB Find All loop makes 349,526 calls. Baseline prepares
349,526 tables; the already-warm cache prepares zero. Its initial cold query
prepares once and copies 2 pattern bytes. Actual 64 KiB replacement performs 21,846
preparations in the baseline and one in the cached implementation. Pattern lengths
through 64 show the same once-per-key behavior; 65-byte patterns use the original
preparation path on every call and copy no key bytes. A preparation initializes
256 entries; this is a source-level workload count, not a DRAM traffic claim.

The transition trace verifies same-address pattern mutation, direction change,
word-option and encoding changes, long-pattern fallback, restoring the eligible
query, single-byte queries, a miss and a repeated miss. Options/encoding that do
not affect the table preserve it. Returned positions and lengths are compared
with a fresh, cold Document across UTF-8, single-byte, Shift-JIS and GBK settings,
forward/backward and narrow ranges, word options, real DBCS bytes, 64/65-byte
patterns, document interleaving, gap moves and edits. Replacement tests check final
bytes, count, undo/redo and save points. The host fixture exercises Find Next and
Replace All through normal editor methods.

At the measured base, Release build succeeds. Related CTest checks literal_search, file_replace,
file_replacement_integration, lexer_inventory_coverage and editor_integration pass
(5/5, 46.16 seconds). The baseline host fixture also passes rich_text. The full
56-test suite was not repeated. No visual changes; manual IME/drag/multi-monitor
checks were not repeated. Raw timings, process counters and work counts follow
in `performance/literal-search/`.

## Dense work latency (milliseconds, p50 / p95 / p99)

### Find All over 1 MiB

| Pattern bytes | Baseline | Cached | Trusted prototype |
|---:|---:|---:|---:|
|2|13.6018 / 14.7895 / 16.3913|5.6012 / 7.9374 / 8.8587|4.5422 / 6.7234 / 8.8590|
|4|8.4893 / 9.7133 / 12.6867|4.0118 / 5.0293 / 6.3611|3.0370 / 3.7337 / 4.5253|
|8|5.0879 / 5.8896 / 6.0770|2.4975 / 3.2643 / 3.7879|1.9080 / 2.3139 / 2.3644|
|16|3.0870 / 3.8634 / 4.4089|1.6120 / 1.8687 / 2.3370|1.3943 / 1.7751 / 2.2627|
|64|1.5460 / 2.0151 / 2.3243|0.8957 / 1.1253 / 1.3487|0.8960 / 1.1587 / 1.3498|
|65|1.4858 / 1.8097 / 2.0154|1.4290 / 1.7346 / 1.7678|1.6348 / 2.0993 / 2.2631|

### FileReplace over 64 KiB

| Pattern bytes | Baseline | Cached | Trusted prototype |
|---:|---:|---:|---:|
|2|9.2014 / 10.2456 / 10.5436|8.3793 / 9.5113 / 10.6602|8.5094 / 9.9738 / 10.7490|
|4|5.7023 / 6.9753 / 7.0342|5.0712 / 6.1231 / 7.1420|4.9697 / 5.8111 / 6.3251|
|8|3.2715 / 4.0755 / 5.0819|3.2401 / 4.0952 / 4.3923|3.2141 / 3.9938 / 4.3063|
|16|0.8759 / 1.0817 / 1.5493|0.7331 / 1.3172 / 1.6854|0.7206 / 1.0667 / 1.1595|
|64|0.3706 / 0.5543 / 0.6200|0.3068 / 0.5227 / 0.6648|0.2723 / 0.4983 / 0.5181|
|65|0.3869 / 0.5096 / 0.6535|0.3719 / 0.4708 / 0.7395|0.3459 / 0.6424 / 0.8483|

### Find Next per-call batch means (microseconds, p50 / p95 / p99)

Density 0 = dense, 1 = sparse, 2 = missing.

| Pattern bytes | Density | Baseline | Cached | Trusted prototype |
|---:|---:|---:|---:|---:|
|2|0|0.0391 / 0.0430 / 0.0641|0.0164 / 0.0273 / 0.0391|0.0141 / 0.0242 / 0.0281|
|2|1|2.8250 / 3.0500 / 3.5250|3.1000 / 3.4000 / 3.5250|3.0250 / 3.3000 / 5.2750|
|2|2|979.2250 / 1121.7750 / 1229.2750|1015.6750 / 1143.4500 / 1235.8250|1036.4750 / 1184.7000 / 1274.1000|
|4|0|0.0398 / 0.0570 / 0.0820|0.0203 / 0.0297 / 0.4508|0.0156 / 0.0203 / 0.0266|
|4|1|1.8500 / 2.0750 / 2.0750|2.0250 / 2.2250 / 2.7500|1.8500 / 2.1000 / 2.1500|
|4|2|614.9750 / 669.3250 / 716.9000|632.0000 / 718.4500 / 749.4500|591.8750 / 691.2500 / 790.3000|
|8|0|0.0437 / 0.0469 / 0.4437|0.0219 / 0.0312 / 0.0344|0.0172 / 0.0211 / 0.0789|
|8|1|1.0000 / 1.0500 / 1.1500|1.0500 / 1.1250 / 1.2750|1.0750 / 1.2250 / 1.9000|
|8|2|336.3750 / 391.4000 / 428.9500|335.5750 / 370.4750 / 387.5750|354.2250 / 406.0000 / 493.2000|
|16|0|0.0492 / 0.0563 / 0.0852|0.0266 / 0.0305 / 0.0414|0.0227 / 0.0281 / 0.0406|
|16|1|0.6000 / 0.7000 / 3.8500|0.5750 / 0.6500 / 0.6750|0.6500 / 0.7000 / 0.7000|
|16|2|210.8000 / 243.1500 / 267.2750|178.4250 / 243.4250 / 285.1500|175.8500 / 230.0000 / 335.1500|
|64|0|0.0875 / 0.1453 / 0.3617|0.0563 / 0.0695 / 0.0977|0.0539 / 0.0703 / 0.1766|
|64|1|0.3500 / 0.3750 / 0.4250|0.2250 / 0.2500 / 0.2750|0.2250 / 0.2500 / 50.5000|
|64|2|77.2250 / 98.4500 / 107.8500|45.2750 / 84.3500 / 189.2500|81.6000 / 93.9500 / 112.1250|
|65|0|0.0914 / 0.1094 / 0.3563|0.0945 / 0.1297 / 0.2672|0.1000 / 0.1195 / 0.1562|
|65|1|0.2750 / 0.3000 / 0.3250|0.2750 / 0.3750 / 0.4750|0.2500 / 0.3750 / 0.5500|
|65|2|53.6000 / 90.3750 / 193.1250|75.0000 / 107.3000 / 127.9000|45.4000 / 54.1500 / 82.9250|

### Sparse and missing loop medians (milliseconds)

| Work | Pattern bytes | Density | Baseline | Cached | Trusted prototype |
|---|---:|---:|---:|---:|---:|
|find|2|1|0.9626|1.0527|1.0489|
|find|2|2|0.9645|1.0052|1.0326|
|find|4|1|0.6472|0.6942|0.6488|
|find|4|2|0.6030|0.6276|0.5805|
|find|8|1|0.3320|0.3629|0.3714|
|find|8|2|0.3386|0.3266|0.3399|
|find|16|1|0.2020|0.2163|0.2201|
|find|16|2|0.2129|0.1848|0.1751|
|find|64|1|0.1097|0.0652|0.0669|
|find|64|2|0.0772|0.0461|0.0824|
|find|65|1|0.0764|0.1059|0.0775|
|find|65|2|0.0541|0.0759|0.0454|
|replace|2|1|0.1535|0.1423|0.1404|
|replace|2|2|0.0874|0.1279|0.0957|
|replace|4|1|0.0617|0.0527|0.0615|
|replace|4|2|0.0527|0.0486|0.0518|
|replace|8|1|0.0413|0.0405|0.0410|
|replace|8|2|0.0323|0.0316|0.0344|
|replace|16|1|0.0344|0.0454|0.0344|
|replace|16|2|0.0259|0.0251|0.0243|
|replace|64|1|0.0245|0.0249|0.0210|
|replace|64|2|0.0151|0.0154|0.0148|
|replace|65|1|0.0253|0.0237|0.0256|
|replace|65|2|0.0153|0.0144|0.0160|

### Live process context

| Run | Work | CPU seconds | Peak private/commit MiB | Peak working set MiB |
|---|---|---:|---:|---:|
|baseline-1|find|1.5156|2.895|6.844|
|baseline-1|replace|0.7031|3.883|11.590|
|cached-1|find|0.9531|2.879|6.840|
|cached-1|replace|0.6875|3.863|11.477|
|trusted-1|find|0.9219|2.871|6.824|
|trusted-1|replace|0.6250|3.859|11.574|
|trusted-2|find|0.9062|2.848|6.332|
|trusted-2|replace|0.6406|3.918|11.195|
|cached-2|find|1.0312|2.832|6.324|
|cached-2|replace|0.6406|3.836|11.051|
|baseline-2|find|1.5938|2.848|6.332|
|baseline-2|replace|0.6719|3.867|11.059|

The dense 2-byte Find All median falls from 13.6172 ms to 5.6053 ms (58.8%);
actual replacement falls from 9.2017 ms to 8.3839 ms (8.9%). Gains vary with
pattern length and hit density. Sparse/missing searches spend most time scanning
text, and zero-hit replacement spends most time constructing its input/output
state, so preparation reuse does not imply the same end-to-end gain there.
The 64/65-byte measurements expose the bounded-cache boundary rather than
asserting that 64 is the globally optimal threshold. Cold query observations and
per-run variation remain in the raw CSV. No universal small-input speedup or
GUI-input latency guarantee is claimed.

To reproduce the trusted prototype, apply trusted-prototype.diff only to the
optimized source for these immutable-query benchmark loops, save its benchmark
executables, then reverse the patch and rebuild the validated production source.
The general regression suite is for the production implementation, not this
restricted prototype. Final production source and executables were restored
before the reported CTest run; the shipped implementation compares query bytes
and direction, as required for mixed callers.
