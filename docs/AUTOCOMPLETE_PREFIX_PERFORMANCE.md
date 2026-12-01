# Completion prefix selection (#138)

The baseline source identified by the issue is
`b6d56157ca7e90b19780fff42384983077b3539a`. This work starts at
`edbdd8ea69767bb093adf0c3277d55924deef7b0`, which additionally contains #137's
selection deduplication and its tests/report. AutoComplete and ListBox behavior
at the start is identical to the issue baseline. Both compared executables
contain the same #137 change and test harness.

`AutoComplete::Select` now finds the leftmost prefix match with binary lower-bound
search, using the existing sort matrix and comparison rules. Comparisons borrow
a bounded list-item view instead of constructing an owning string per probe.
`ListBoxX` is the only ListBox implementation in this checkout; it and the shared
interface are updated together. The existing owning `GetValue` API remains
available for completion insertion and notifications. A borrowed view expires on
SetList, Clear, or destruction and never crosses a UI notification in Select.

RespectCase still searches for the first exact-case prefix. Custom ordering
still chooses according to its original display-order/exact-case rules. Those
required forward scans remain; a Custom shared-prefix lookup is consequently
still linear. Each scan iteration fetches its view once. No additional index,
cache, dependency, worker, or ISA-specific implementation is added.

## Reproduction

Machine: Intel Core i9-12900HK (14 cores / 20 logical processors), Windows 11 Pro
10.0.26300. MSVC 19.44.35228 x64, Release `/O2 /Ob2 /DNDEBUG`, SSE4.2. The task-local
cache build type is changed from the wrapper's default RelWithDebInfo to Release;
all builds still run through `bash -lc "cmake-build cmake-msvc-build"`. Baseline
and optimized test executables sit beside each other and share the exact same
configuration, editor font/DPI/rendering settings, runtime DLLs and plugins.
No font, DPI, or drawing preference is changed between compared runs.

To produce the baseline executable, replace only AutoComplete.cxx with the
issue-baseline version and build using the wrapper. The bounded-view ListBox API
is present in both builds; its owning GetValue still performs the same copy in
the baseline. Restore the optimized source, update its modification time, and
rebuild for the optimized executable. Save both executables beside the normal
test executable so they share runtime files. No generated source adapters are
removed: both production and test targets compile the selected AutoComplete
source through the existing configure-file pipeline.

```powershell
$env:MULTIPAD4_AUTOCOMPLETE_BENCHMARK = "$PWD\completion-times.csv"
.\cmake-msvc-build\multipad4-tests.exe --smoke-test
```

The optional benchmark is part of the existing integration test and starts
timing only after `SCI_AUTOCSHOW` has displayed the candidate list. Corpus
construction is outside timing. Candidate strings are
`shared_prefix_abcdefghijklmnopqrstuvwxyz_` plus a six-digit zero-padded index,
with `?7` image-type suffixes and `|` separators. Lists contain 1, 10, 1,000 or
10,000 entries. PreSorted uses ascending indices; Custom reverses display order.
These small documents use ordinary Scintilla, never the >=300 MiB mapped path.

Modes: 0 = case-sensitive PreSorted, 1 = ignore-case RespectCase PreSorted,
2 = ignore-case RespectCase Custom. Prefixes: 0 = `shared`, 1 = the full shared
41-byte prefix, 2 = that prefix plus `000001`, 3 = `missing`. The first two match
every candidate, prefix 2 matches one candidate except in the single-item list,
and prefix 3 matches none. Three warmups precede 30 samples per scenario per run.
Every result is checked for match/no-match. The separate equivalence fixture
checks actual indices and completed text against the original algorithm.

The `prepare_us` column is one observed initial list preparation cost, repeated
on each sample row for that scenario; these repetitions are not independent
preparation samples. `select_us` is the synchronous API latency, including native
list selection notifications, but excluding a later paint/message-loop turn.

## Work counts

Set `MULTIPAD4_AUTOCOMPLETE_METRICS:BOOL=ON` in the task-local generated CMake
cache and rebuild through the wrapper to generate instrumentation in the test
variant only. Set `MULTIPAD4_AUTOCOMPLETE_PROBES` to an output CSV path while
running the benchmark. The production variant and default OFF builds contain no
probe instrumentation. All reported final latency samples use OFF executables;
the instrumented timing files are discarded.

Raw probe columns are: candidate count, prefix byte length, selected display
index, item reads, bytes materialized into owned values, owned-value count.
The counters also capture the existing selected-item notification inside Select.
At 10,000 candidates and the shared prefix, measured counts are:

| Mode | Baseline reads | Optimized reads | Baseline owned bytes | Optimized owned bytes | Baseline / optimized owned values |
|---|---:|---:|---:|---:|---:|
| Case-sensitive PreSorted | 5,001 | 16 | 235,047 | 47 | 5,001 / 1 |
| RespectCase PreSorted | 5,002 | 17 | 235,094 | 47 | 5,002 / 1 |
| RespectCase Custom | 15,001 | 10,016 | 705,047 | 47 | 15,001 / 1 |

Each owned value in this corpus contains 47 bytes, exceeds MSVC's small-string
storage and requires a string-buffer allocation. These counts describe candidate
materialization, not all native-window or notification allocations. The one
remaining optimized owned value belongs to the existing selection notification;
comparison probes themselves copy no candidate bytes. Missing-prefix probes
increase from 13 owning reads to 15 borrowed reads at 10,000 candidates, with
copied bytes falling from 611 to zero. This is the lower-bound verification cost,
not a universal reduction in comparison counts.

## Correctness and limits

The integration fixture compares the original algorithm with actual
SCI_AUTOCSELECT across PreSorted, PerformSort and Custom; both case settings;
RespectCase/IgnoreCase; both autoHide settings; progressively longer/shorter
prefixes; empty lists and prefixes; long and UTF-8 candidates; icon type
separators; replacement lists; and final inserted completion text. Both old and
new executables pass these checks and the full smoke path.

The final related CTest checks are editor_integration, rich_text (which also calls
the completion fixture), and lexer_inventory_coverage: 3/3 passed, 56.79 seconds.
The metrics runs also exit 0. No visual behavior changes. Manual IME, dragging
and multi-monitor checks were not repeated. Custom/RespectCase scans retain their
necessary linear worst cases, and this experiment does not measure the host's
candidate generation stage from historical #43.

Raw timing, process and probe data are stored in `performance/autocomplete-prefix/`.

## Final uninstrumented latency

Four process runs used baseline/optimized/optimized/baseline order, with builds
and other agent workloads paused. Each variant has 60 samples per scenario
(two independently prepared lists). Values below are microseconds, p50/p95/p99.

| Count | Mode | Prefix | Baseline | Optimized |
|---:|---:|---:|---:|---:|
|1|0|0|23.70 / 104.90 / 208.50|28.70 / 64.60 / 333.40|
|1|0|1|23.30 / 23.80 / 31.20|26.90 / 52.00 / 55.20|
|1|0|2|23.00 / 25.20 / 70.80|29.50 / 51.60 / 61.40|
|1|0|3|24.20 / 55.00 / 795.40|25.90 / 59.30 / 223.30|
|1|1|0|24.00 / 57.90 / 332.80|54.40 / 218.30 / 326.60|
|1|1|1|23.50 / 29.40 / 144.10|52.70 / 56.00 / 69.10|
|1|1|2|24.00 / 28.80 / 72.00|51.40 / 63.70 / 196.70|
|1|1|3|24.10 / 28.80 / 60.20|51.40 / 52.50 / 66.00|
|1|2|0|24.50 / 108.20 / 210.00|24.70 / 43.40 / 163.70|
|1|2|1|24.10 / 49.70 / 134.40|51.40 / 53.30 / 157.10|
|1|2|2|25.20 / 35.20 / 836.20|51.30 / 56.60 / 119.90|
|1|2|3|24.20 / 29.80 / 33.00|52.90 / 64.90 / 347.80|
|10|0|0|23.90 / 69.80 / 170.10|41.10 / 97.40 / 215.70|
|10|0|1|23.80 / 32.60 / 665.60|38.50 / 52.40 / 61.90|
|10|0|2|23.60 / 25.40 / 25.60|25.90 / 89.20 / 372.80|
|10|0|3|24.40 / 38.40 / 197.90|40.00 / 72.40 / 425.60|
|10|1|0|23.50 / 83.70 / 158.30|31.20 / 55.80 / 57.60|
|10|1|1|23.50 / 26.60 / 36.70|21.20 / 73.60 / 148.70|
|10|1|2|23.20 / 25.10 / 25.70|28.60 / 54.70 / 68.40|
|10|1|3|24.90 / 34.00 / 76.20|26.10 / 54.70 / 66.10|
|10|2|0|24.20 / 114.10 / 865.10|51.60 / 142.50 / 554.20|
|10|2|1|24.90 / 29.30 / 61.00|52.70 / 67.30 / 342.10|
|10|2|2|24.10 / 25.60 / 27.40|22.90 / 53.60 / 63.40|
|10|2|3|24.30 / 24.80 / 30.60|25.10 / 53.50 / 160.60|
|1000|0|0|41.00 / 81.60 / 303.70|24.80 / 107.20 / 324.40|
|1000|0|1|41.90 / 78.70 / 224.90|50.90 / 130.10 / 527.30|
|1000|0|2|26.70 / 31.00 / 139.60|54.10 / 173.50 / 360.70|
|1000|0|3|23.50 / 110.80 / 179.40|53.40 / 77.20 / 241.40|
|1000|1|0|45.20 / 131.20 / 424.50|29.50 / 829.00 / 1118.70|
|1000|1|1|59.60 / 112.70 / 513.50|22.80 / 344.70 / 553.10|
|1000|1|2|25.60 / 30.00 / 40.00|31.90 / 439.90 / 1748.20|
|1000|1|3|25.90 / 28.20 / 30.00|63.70 / 573.60 / 1099.00|
|1000|2|0|89.30 / 153.00 / 261.20|53.70 / 156.70 / 274.50|
|1000|2|1|138.80 / 186.00 / 196.10|121.60 / 175.20 / 440.90|
|1000|2|2|104.90 / 131.20 / 386.60|216.90 / 434.80 / 1020.30|
|1000|2|3|25.10 / 606.40 / 1291.00|48.70 / 68.40 / 281.30|
|10000|0|0|210.00 / 545.80 / 1229.70|55.60 / 68.50 / 1154.30|
|10000|0|1|345.20 / 497.30 / 1122.00|24.70 / 1167.10 / 1634.00|
|10000|0|2|57.60 / 91.80 / 103.10|52.30 / 905.70 / 992.20|
|10000|0|3|28.40 / 54.50 / 63.40|38.60 / 55.40 / 161.50|
|10000|1|0|240.00 / 502.00 / 767.00|24.80 / 76.40 / 422.20|
|10000|1|1|381.00 / 767.60 / 2513.70|29.10 / 78.00 / 309.60|
|10000|1|2|28.80 / 37.60 / 49.90|29.50 / 72.60 / 216.40|
|10000|1|3|28.10 / 31.50 / 59.00|27.70 / 57.20 / 342.10|
|10000|2|0|696.60 / 1386.00 / 3009.90|169.80 / 531.20 / 692.10|
|10000|2|1|1150.10 / 1632.40 / 2275.90|513.60 / 627.80 / 2444.10|
|10000|2|2|107.30 / 131.90 / 990.00|106.30 / 114.60 / 130.40|
|10000|2|3|26.10 / 34.80 / 318.30|25.70 / 26.90 / 31.20|

### Observed initial list preparation (microseconds)

| Count | Mode | Baseline run1/run2 | Optimized run1/run2 |
|---:|---:|---:|---:|
|1|0|4940.10 / 4276.10|4871.40 / 7754.70|
|1|1|5516.80 / 4737.70|8043.20 / 5428.10|
|1|2|6039.10 / 5868.90|8013.10 / 8817.30|
|10|0|4788.60 / 5409.60|9961.40 / 10255.60|
|10|1|5357.40 / 7762.20|7450.10 / 9029.40|
|10|2|5300.80 / 4741.20|4453.10 / 10285.00|
|1000|0|8644.10 / 7707.70|9015.20 / 11488.70|
|1000|1|8537.70 / 9559.40|7971.60 / 15028.80|
|1000|2|9596.80 / 9424.10|8701.40 / 25186.40|
|10000|0|39612.10 / 38526.70|34851.20 / 60747.40|
|10000|1|32027.90 / 34686.10|34525.40 / 43313.80|
|10000|2|37874.50 / 40623.80|41581.70 / 47693.70|

### Process context

| Run | CPU seconds | Peak working set MiB | Sampled peak private MiB |
|---|---:|---:|---:|
|baseline-1|34.41|209.16|121.11|
|optimized-1|35.33|209.59|34.47|
|optimized-2|35.41|208.41|132.34|
|baseline-2|35.06|209.50|41.17|

Whole-process values include all smoke tests and corpus/list setup. Private-memory
samples are taken every 500 ms and can miss short peaks; their large variation
must not be interpreted as a completion memory saving. The change removes
comparison temporaries and adds no persistent candidate cache. Native-window
selection and notification overhead remains in every timed call.

Both dense-prefix variants improve in both independently prepared runs. Sparse
and missing matches generally reach the same native-window overhead floor;
small controls fluctuate, and no universal speedup is claimed. Custom retains
its required scan, although copies and allocations are removed. Timing drift
between the two optimized runs is visible in the raw samples, so do not treat
these numbers as a hardware-independent latency guarantee. With 60 samples,
the nearest-rank p99 is the maximum, not a reliable population p99 estimate.

All four final timed smoke processes exited 0. Probe data validates the exact
selected index on every benchmark sample, including dense Custom ordering and
sparse/missing matches; the normalized probe CSV includes the three warmups
(rounds -3 through -1). Raw timing CSV excludes warmups. Timed and instrumented
executables are separate, and probe timing values are not reported.
