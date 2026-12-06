# Bounded search backpressure experiment (#226)

Decision: keep the production condition-variable pipeline. The bounded callback
experiment returns blocked producers and reduces private memory under forced
backpressure, but increases ordinary small-file GUI CPU without establishing a
UI-latency or throughput benefit. Production `FileSearch` and `SearchTask` remain
unchanged; the candidate and its lifecycle regressions are test-only.

## Compared paths

The blocking path is the existing `FileSearch::State::Run/Publish` pipeline. The
candidate returns the producer callback when publication fills the queue and
retains its completed result in a FIFO. `Poll`/`Done` promote that pending result
and submit a background continuation under the same shared search permit. This
is a callback experiment, not a coroutine Channel: no callback blocks waiting
for a coroutine, and there is no generic executor or I/O pipeline.

Both binaries compile the same generated source and matching/decoding kernels.
Only `MULTIPAD4_BACKPRESSURE_CANDIDATE` selects nonblocking publication. The
exact experiment patch is `tests/SearchBackpressureCandidate.patch`; CMake copies
production source to the build directory and applies that patch there. No
product source or runtime switch is added.

The generated headers name their task fixture `BackpressureTask`, so the linked
library's `SearchTask` definition and ABI remain intact. Both standalone variants include
the fixture's optional retirement callback and test hook; the blocking variant
leaves the callback empty. This adds a few hundred bytes of task metadata and an
empty-function check to the instrumented baseline. Candidate retirement emits a
weak-owner notification *after* releasing callback capacity. A deterministic
regression holds nine ready task reservations, discards earlier notifications,
releases those reservations and requires a fresh event before finishing with
event-only waits. It covers the final-wakeup race that ordinary polling hides.

The candidate preserves eight production loops per admitted group and the
existing eight-group admission limit. Pending publication consumes one of those
eight producer positions: it cannot keep producing while its payload waits.
The queue retains its default 64 entries/16 MiB accounting and permits a single
oversized result when empty. A weak admission registration cancels parked
producers during application shutdown without owning the search or creating a
reference cycle. Completed callback reservations are reclaimed before resubmission;
continuations respect the permit's existing ninth slot for an open-document
search. All enumeration, opens, reads, matching, decoding, snapshots and archives
remain on background callbacks. A resumed producer creates a fresh matcher;
that cost is part of the measured candidate, not removed from the comparison.

## Reproduction

From a Windows worktree, using the repository's login-shell wrappers:

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build -R '^search_backpressure_' --output-on-failure
./tools/measure_search_backpressure.ps1 -Sessions 20 -Output tmp/backpressure-samples.csv
python tools/summarize_search_backpressure.py tmp/backpressure-samples.csv tmp/backpressure-summary.csv
./tools/measure_search_backpressure_ui.ps1 -Sessions 20 -Output tmp/backpressure-ui-samples.csv
python tools/summarize_search_backpressure.py tmp/backpressure-ui-samples.csv tmp/backpressure-ui-summary.csv
ctest --test-dir cmake-msvc-build --output-on-failure
```

Use a quiet machine with no concurrent build, analyzer, test suite, or other
benchmark. The runner alternates variant order by independent process/session,
uses the same corpus, and performs 20 sessions for each variant and regime.
Corpus creation precedes timing. Files and filesystem metadata are warm from
preparation and earlier sessions; there is no controlled cache eviction or
physical-storage-throughput claim. Input and temporary backing files are on the
local Windows filesystem. Normal consumption drains available results and waits
on an event only when empty; slow consumption takes one result per requested
5 ms sleep (actual Windows wakeups are measured). Stopped consumption publishes
nothing to the consumer for at least 500 ms, then cancels and retires. Repeated
cancellation is separately checked 16 times per contract process; independent
measurement processes cancel after at least 10 ms.

The dense corpus contains 128 UTF-8 files, each exactly 1,024 copies of
`needle\n` (7,168 bytes; 1,024 matches). No-hit uses the same files and `absent`.
Huge contains twelve 20 MiB UTF-8 files, each starting with `needle` followed by
`x`, and exactly one hit. That regime deliberately sets queue count to one and
byte budget to 16 to check single-oversized-result progress. All other regimes
use the default queue. Matching is case-sensitive literal matching, workers=8.

## Measurement meanings and bounds

Wall time ends when consumption completes or cancellation returns; separate
retirement time waits for callback reservations and every observed payload to
expire. First-result latency is first successful `Poll`; maximum poll duration
is API/consumer latency in this standalone harness, not compositor or GUI input
latency. Results are checked for unique paths, exact counts, the first offset,
and immutable snapshot contents. Consumed results remain retained until search
completion, matching Finder ownership of snapshots and archives. Full CTest provides the existing GUI, snapshot,
archive, file replacement and retirement regressions; this harness is not a
replacement for those tests.

The UI comparison reuses `RunFileSearchWakeupBenchmark` in the actual test
application. The existing `multipad4-tests.exe` is the production-search baseline;
`search_backpressure_ui_deferred.exe` links the same application/test sources
and libraries and overrides only `FileSearch` with the generated candidate.
It searches 400 small files, 32 files of 512 KiB, and an open 32 MiB document
plus twenty disk files. These are the existing benchmark's unchanged corpora.
Each independent process runs six repetitions per workload plus five close
operations requested after starting a search. UI summaries first take each process's
median, then bootstrap twenty process medians, rather than treating all repeats
as independent sessions.

The frame is maximized; both editor and results HWNDs must be visible with
nonzero client rectangles. First application is observed after the real dialog
dispatch has added a file and result rows. A posted Right-key message must move
the editor caret from zero to one; its timestamp measures queued message handling,
not physical keyboard or operating-system input delivery. After first application,
the results HWND is invalidated, and the subclass records a real `WM_PAINT` that
consumes the update region. This is application paint completion, not compositor
presentation. The message pump continues until search, input and first paint all
complete. The existing longest/p95 dispatch metrics include actual SearchDialog
callbacks. UI CPU uses current-thread kernel/user times and shares Windows timer
quantization. The inherited `cancel_active` rows do not assert that work is still
active immediately before close; active cancellation evidence comes from the
standalone full-queue/repeated-cancel contracts and GUI retirement regression.
Candidate-specific CTest targets also run the original file-search,
GUI wakeup and GUI retirement regressions.

Worker milliseconds sum complete `Run` callback lifetimes, including queue waits
in the blocking path and excluding suspended intervals in the candidate. Active
workers at stop are sampled before cancellation. Peak active workers are also
instrumented at callback entry, rather than inferred from a process thread count.
A thread-pool thread can remain allocated while idle: `end_threads` measures
allocated process threads, not occupied producers.

Peak private memory and working set sample the *entire process* at a requested
1 ms interval and include pending payloads, matchers, read buffers, task state,
the observer and allocator retention. Shorter peaks can be missed. Starting
private bytes are retained in the raw data. Weak references separately count
completed-but-live full snapshot bytes plus fixed 32-byte archived hit records
across workers, pending FIFO, queued results and all retained consumer results. This is
logical retained content, including disk-backed snapshots/archives; it is not a
resident-memory estimate and must not be added to process private bytes. It does
not represent unfinished capture/spool content; process sampling includes its
resident allocations. No-hit must retain zero completed payloads. The UI queue's
estimated byte accounting alone is not used as a total-memory claim.

At most 64 queued plus eight producer-held completed payloads exist under the
default policy, in addition to completed results retained by the consumer. Huge snapshots can therefore retain
far more logical backing content than the 16 MiB queue accounting; the oversized
progress rule is not a total logical-disk-byte limit. Both paths have the same
bound and the candidate cannot increase its pending producer count with corpus
size. Full-queue cancellation and publication-before/after-close/pop races use
32 two-phase barrier rounds per variant. Every round requires callbacks and
payloads to retire; application admission shutdown is also checked with a full
queue.

CPU uses process kernel/user times, subtracting the final resource census's
measured observer CPU. Windows CPU counters are quantized; zeros do not establish
zero CPU cost. Context-switch values observe threads alive at the two PDH
censuses and can miss short-lived threads; they are not complete ETW counts.
Summary intervals bootstrap session medians with seed 226 and 2,000 resamples;
raw samples retain outliers. Local hot-file observations do not establish SMB,
cold-device, physical-storage, or unmeasured interactive workloads.

Selection follows #220's predeclared rule: a target median confidence interval
must improve on the baseline median interval, with relative effect at least
`max(5%, 3 * 1.4826 * MAD / baseline median)`. A secondary metric is a regression
when its median interval lies wholly outside the baseline range
`[min(observed min, median - 3 * 1.4826 * MAD), max(observed max, median + 3 * 1.4826 * MAD)]`
in the bad direction. Quantized/zero CPU values require absolute interpretation.
Returning producer callbacks is a manipulation check; it does not by itself
prove smaller allocated process resources or better storage throughput. Adoption
requires a net resource benefit with normal/no-hit/huge/cancel and real UI
behavior preserved; unresolved results do not justify replacing production.


## Recorded results

Actual baseline: `6f3bd725945121c304281219537735b4baccfec8`, containing #222 and
#224. Candidate identity is that baseline plus the exact committed experiment
patch and test sources; their SHA-256 and executable identities are recorded in
[identities.csv](performance/search-backpressure-2026-12-06/identities.csv).
Measured C++ source commit: `82e4469b8c7359f46a4a5b5176888e93eba62c8b`.
A subsequent CMake portability fix copies the original UI target's linker
options, including MinGW's Unicode entry point; MSVC linker options and measured
C++ code are unchanged. The PR's final head identifies that complete delivery. The experiment
keeps matching/decoding kernels intact. Machine: Windows 11 Pro 10.0.26300,
Core i9-12900HK (14 cores/20 logical processors), 34,107,224,064 bytes physical
RAM, CT1000P3PSSD8 NVMe volume D:. MSVC 19.44.35228, x64 SSE4.2,
RelWithDebInfo `/O2 /Ob1 /DNDEBUG`, IPO off. Temporary backing and corpora live
inside this worktree on D:. Collection completed 2026-12-06 13:18 +08:00.

There are 240 independent resource samples and 920 UI rows from 40 independent
application processes. UI statistics use twenty per-process medians per variant.
Sanity measurements are excluded. All sample processes returned success; every
measured search checked its results. Raw files, complete median/range/MAD/CI
summaries and input corpus hashes are under
[performance/search-backpressure-2026-12-06](performance/search-backpressure-2026-12-06/).

| Regime | Blocking wall median (ms) | Deferred wall median (ms) | Blocking/deferred peak private median (MiB) | Blocking/deferred Run frame time median (ms) |
|---|---:|---:|---:|---:|
| Normal | 5.442 | 5.668 | 9.158 / 9.146 | 30.28 / 31.60 |
| Slow | 2028.04 | 2031.84 | 16.885 / 15.256 | 7647.78 / 60.15 |
| Stopped | 509.53 | 507.22 | 14.695 / 12.854 | 4064.71 / 20.67 |
| No hit | 4.010 | 4.244 | 9.221 / 9.170 | 14.69 / 14.04 |
| Huge | 84.90 | 82.26 | 13.029 / 13.014 | 508.96 / 493.64 |
| Repeated-cancel sample | 18.815 | 14.059 | 14.799 / 12.641 | 138.07 / 18.56 |

Stopped consumption has eight occupied producer loops in the blocking path and
zero in the candidate. Allocated end-of-sample threads are 14 versus 13, rather
than an eight-thread allocation saving; slow consumption has 13 in both. Slow
peak-private reduction is 9.65%; stopped reduction is 12.53%. Median confidence
intervals are disjoint for those memory metrics. The matching caches are released
when the callback returns and recreated on continuation, so those memory savings
cannot be attributed to suspension alone or assumed for a coroutine retaining
its frame and matcher caches. Slow wall time remains consumer-limited at about
two seconds. CPU medians are 46.875 ms for both slow variants; counter quantization
and overlapping intervals do not establish a CPU benefit.

Full retained content is identical between variants: 5,111,808 logical bytes for
normal/slow, 2,875,392 at stopped/cancel backpressure, zero completed payloads for
no-hit, and 251,658,624 bytes (240 MiB plus hit records) for huge results retained
by the consumer. The default maximum observed unconsumed payload count is 72,
including pending producer payloads; all asserted queue/producer bounds passed.
Huge results progress with a one-entry/16-byte queue budget. These measurements
do not confuse the queue's estimated byte count with total backing resources.

| Real UI workload | Blocking/deferred completion median (ms) | Blocking/deferred first application (ms) | Blocking/deferred first results paint (ms) | Blocking/deferred UI CPU (ms) |
|---|---:|---:|---:|---:|
| 400 small files | 114.20 / 125.80 | 29.18 / 37.51 | 30.59 / 38.98 | 54.69 / 78.13 |
| 32 x 512 KiB | 25.04 / 25.35 | 23.88 / 24.16 | 25.03 / 25.35 | 23.44 / 19.53 |
| Open 32 MiB + 20 files | 65.01 / 65.32 | 23.32 / 22.69 | 24.34 / 23.66 | 15.63 / 23.44 |

Small-file UI CPU rises 42.9%, with median CIs `[46.88, 66.41]` and
`[70.31, 85.94]` ms. That adverse median comparison remains inside the broad
predeclared baseline dispersion envelope; it is not a claim that the frozen
range-based regression alarm fired. Completion and paint intervals overlap,
and input medians stay near one millisecond without a proven candidate benefit.
The two larger UI workloads likewise do not establish an end-to-end improvement.
Rebuilding producer callbacks and matcher state trades retained working memory
for additional ordinary GUI work. The observed resource gain therefore does not
justify replacing the production path. This rejects this candidate policy;
it does not prove that every asynchronous queue or coroutine design is slower.

The existing PDH observer counts only threads present at both censuses; newly
created worker threads can be absent from its deltas. Slow observed counts are
346 versus 353.5, stopped counts 239 versus 227, with overlapping CIs. No complete
process/worker context-switch improvement or kernel wait attribution is claimed.

## Validation

Wrapper build succeeded. Formatting and clang-tidy were clean for both standalone
variants, the UI override, and the edited UI benchmark through TestMain, using
only worktree-local compilation databases. All four C++ Core Guidelines chapter
groups and required finding rechecks passed. The source review found and fixed
a real capacity-release wakeup race; the deterministic nine-reservation/event-only
regression proves that fix. It also found and fixed a Unicode CLI boundary;
both variants subsequently passed a corpus under `tmp/搜索-😀`.

Focused CTest passed **6/6**: both pipeline contracts, corpus setup, original
candidate file-search regressions, GUI wakeup, and GUI retirement. This includes
32 barrier rounds, sixteen repeated cancels per variant, full-queue application
shutdown before owner destruction, no-hit, huge-result progress and complete
payload retirement. The actual visible UI sanity and both retained campaigns
passed their content/application/input/paint checks.

Full enabled CTest is required before merge; the final run/count and current-head
CI results are recorded in PR #233's validation. They were pending at PR creation.
No product visuals changed, so no new screenshots were added. SMB, controlled
cold-cache/storage throughput, physical display latency and complete ETW context
switch/wait attribution remain unmeasured.
