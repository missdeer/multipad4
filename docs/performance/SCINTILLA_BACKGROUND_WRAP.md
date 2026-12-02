# Scintilla performance 3.2: non-visible background wrapping (#141)

## Decision and ownership

#140's bounded task claims reduced cached-layout contention but left uncached
multilingual GDI/DWrite measurement blocking the UI. This change sends only idle
non-visible/non-caret line ranges to a background thread. Visible layout, hit
testing, caret movement, explicit EnsureVisible and printing retain their exact
synchronous paths.

There is one in-flight job per editor. Each job copies at most 64 KiB of text
and an equal style-byte range, covering at most 256 whole lines. It also captures
representations, tab stops, code page, active line endings,
indent settings, view styles, wrap width, document identity, generation and DPI.
It owns a private Document/EditModel/EditView. Its worker creates a private
measurement window at the source monitor and DPI-awareness context, a private
surface and private realised fonts. Worker fonts/surface/window are destroyed on
that worker before its COM apartment is released. No live Editor, document, view
or surface is accessed from the worker.

UI edits, style changes, resize/font/DPI invalidation and document switching
cancel the obsolete job. Cancellation only sets an atomic flag; it does not
wait during input. A new job replaces it after completion, so rapid changes
cannot accumulate a queue. The worker checks cancellation between lines.
Completion is consumed on the UI thread with document identity, generation,
style clock, width and DPI checks. A range that has become visible or contains
the caret is also discarded. Only the still-pending matching range can publish
heights. Annotation heights are added from the current UI visibility at publication,
so showing/hiding annotations during a job cannot restore stale annotation space.
Scrollbar updates preserve the first visible document-line/subline
anchor. Closing cancels and joins the bounded job before releasing resources.

A failed window/surface/DPI match or snapshot allocation falls back to the
existing synchronous implementation. A line larger than the byte budget is
handled by the existing long-line/partial-layout path. The 64-KiB cap limits text,
not total job memory: styles, fonts, layout positions and representations add
their necessary memory. No partial text or styles are borrowed from the live
gap/chunked store.

Idle polls do not restyle/restart a live job: doing so changed the style clock
under container lexing and repeatedly invalidated otherwise-correct results.
Completion is consumed even if a foreground operation has already finished the
pending wrap range. The Windows idle loop yields to its timer while a job runs,
allowing painting and input to execute instead of posting idle polls continuously.

## Validation

`background_wrap` drives the actual Windows idle message. Test-only probes and
counters are injected into the test library; production has no test messages or
counter increments. The regression requires actual successful background commits,
compares every committed line height against exact WrapCount, uses nonzero style
bytes with an 18-point font, and compares later rewrapping synchronously.

While a job runs it exercises insert/undo/redo, font size, zoom, width, lexer,
scroll-to-pending-region, tabs, annotations, shared documents, document replacement
and immediate window destruction. Both GDI and DirectWrite run. The same test
checks that obsolete jobs drain rather than keeping idle enabled forever.
The existing wrap-batches and long-line-layout tests complement this check.

Initial targeted tests passed 3/3. The broad CTest run passed 59/60 in 287.38s;
editor integration timed out at 120s during a concurrent integration build.
After syncing #134 and completing the wrapper build, an isolated relevant rerun
passed 6/6 in 83.93s, including background/wrap/long-line/literal-search, editor
integration (45.63s) and LSP editor integration. Thus every one of the 60 tests
has passing evidence, without describing the interrupted broad run as green.
Baseline source was `526fec6` (the selected #140 implementation);
the final branch includes `2415a62`, including #134 chunked storage and #135 lexer
checkpoints. Snapshot reads use the normal Document range API and never depend
on the underlying storage layout. Both generated production/test Scintilla
copies contain the implementation, preserving existing build transformations.

## Performance method

Windows, Intel Core i9-12900HK (14 cores / 20 logical processors), MSVC
19.44.35228 x64 Release `/O2 /Ob1 /arch:SSE4.2`, 96 DPI, Consolas 11-point.
The harness generates 4,000 multilingual ASCII/CJK/emoji lines, styles a range
with an 18-point font and invokes 80 real idle callbacks. It inserts at the caret
every eighth round and alternates widths 620/640 every sixteenth round. Each
callback is followed by an input/selection operation and a 1-ms pause. This
models interleaved input and resizing, not just an isolated layout kernel.

The final sequence is baseline / async / async / baseline, giving 160 samples
per renderer/implementation. No competing builds or benchmarks ran during it.
After samples, pending work is drained and exact layout is requested. Summary
CPU includes all process threads; total completion includes pauses and the final
drain. Native GetProcessTimes has coarse resolution. Process peak private memory
includes previous phases. Samples are uninstrumented for line/lock metrics; only
UI-thread queued/copy/commit/discard counters remain in the test library.

The separate two-line control measures 40 idle callbacks per process, with no
background job permitted. Largest input is below the host's 300-MiB mapped-file
threshold; mapped-view performance is not included or claimed.

## Results

| Renderer | Idle p95 baseline → async | Idle p99 baseline → async | Input p95 baseline → async | Maximum idle baseline → async |
|---|---:|---:|---:|---:|
| GDI | 95.041 → 1.642 ms | 246.767 → 7.447 ms | 0.502 → 0.256 ms | 247.274 → 7.522 ms |
| DirectWrite | 48.875 → 1.048 ms | 55.324 → 1.186 ms | 0.403 → 0.205 ms | 55.614 → 1.446 ms |

Median idle callback increases from about 0.005 ms to 0.21–0.26 ms because work
is distributed across short asynchronous submissions/polls instead of a few long
callbacks followed by no-ops. This is an explicit latency/overhead tradeoff.
Small-file idle median is 0.0001 ms in both implementations; maximum is
0.027/0.033 ms baseline vs 0.024/0.019 ms async (GDI/DWrite).

Total process CPU per run: GDI 1531–1609 → 938 ms; DirectWrite 3938–4109 → 750 ms.
Total completion: GDI 2573–2647 → 1496–1557 ms; DirectWrite 1477–1522 →
1409–1432 ms. This CPU reduction includes replacing repeated multi-worker layout
and shared cache work with a private serial worker, not only removing UI waits.
Peak private memory from the sampled process: GDI 4,452,352 → 3,833,856 bytes,
DirectWrite 8,953,856 → 4,845,568 bytes. These are measurements of this workload,
not universal memory guarantees.

Async GDI queued 67 jobs per run, committed 58, discarded 9 and copied 1,975,712
text/style bytes cumulatively. DirectWrite queued 79, committed 70, discarded 9,
copied 2,332,064 bytes. Discards correspond to the real edits/resize invalidations;
the queue remains one job deep. The separate active-job close regression measured
1.843 ms (GDI) / 2.136 ms (DirectWrite), including cancellation and join.

Raw per-round idle/input/job-state/memory data, summary totals, small controls and
active-close output are in [background-wrap](background-wrap). Summary rows are
`summary,technology,completion_ms,cpu_ms,close_ms,queued,copied_bytes,committed,discarded`;
numeric rows are `technology,round,idle_ms,input_ms,job_state,peak_private_bytes`.
`small` rows are the separate two-line control. Empirical p99 is based on 160
samples; it is not a hard worst-case latency guarantee.

## Reproduction

Create ignored `tmp/EditorBackgroundBaseline.cxx` from
`git show 526fec6:3rdparty/notepad4-scintilla/scintilla/src/Editor.cxx`, then include
`BackgroundWrap.h` after `ElapsedPeriod.h` so the current Editor declaration's
private snapshot pointer has a complete destructor type. The baseline object
overrides only Editor; host, Document, rendering and configuration remain equal.

```powershell
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure --timeout 120
./cmake-msvc-build/background_wrap_baseline.exe --bench
./cmake-msvc-build/background_wrap_tests.exe --bench
./cmake-msvc-build/background_wrap_tests.exe --bench
./cmake-msvc-build/background_wrap_baseline.exe --bench
```

## Remaining checks

Physical IME/drag/multi-monitor-DPI interactions were not manually exercised.
Captured DPI is validated against both the worker measurement window and live
window before publication; a mismatch falls back synchronously. Programmatic
font, zoom and width invalidation is covered. No visual output changes, so there
is no new screenshot. A single very slow OS font call cannot be canceled inside
that call; cancellation takes effect before the next line, and close must wait
for that bounded in-flight line to return.
