# Mapped-task and AutoSave completion notifications (#225)

Production baseline: `ae6cac6647f602938af17d984d1221f56a3775ff`.
The source/binary SHA-256 manifest in
`performance/ui-completion-2026-12-06/source-binary-hashes.csv` identifies the
measured candidate, including its test-only control paths. No coroutine is used.
`final-source-binary-hashes.csv` records delivery after test-only logging and cleanup
fixes: unmeasured concurrent workers no longer write the shared timestamp, and
retirement cannot delete an already-consumed outcome's path a second time. Measured
single-write operations still use the same endpoints and nonretired outcome path.
The timings were not recollected for these fixes; final visible and focused
regressions were rerun instead. No byte-identical binary claim is made.

## Ownership and scheduling

FastFileView now posts completion through a shared gate that owns a process-wide
monotonic operation identity. The UI checks that identity before consuming the
current task. Cancellation, replacement and `WM_NCDESTROY` invalidate the gate
under its posting lock before the HWND can be reused. Posted messages own no raw
document pointer. `SearchTask::Get` transfers its result without joining onDone;
retired callbacks retain their own state. Admission still retries every 10 ms.
An admitted worker uses a 1 s safety timer, so a failed post still progresses.

AutoSave's production path is retained. Its experiment is compiled only into the
test application: the worker publishes a separate outcome/error before Ready,
the UI dispatcher applies that immutable outcome without calling Get, and a
background retirement callback drains the original joining Task owner. The
existing Pump performs all document identity/path/revision and retirement checks.
Capture budgets, adaptive chunk sizes, per-document sequencing and foreground
overwrite serialization are unchanged. The 30 ms timer continues to drive capture
and style/completion slices; a notification does not replace those obligations.

## Method

Build with the repository login-shell wrappers, MSVC 19.44.35228 (toolset 14.44.35207), x64 C++20,
RelWithDebInfo `/O2 /Ob1 /DNDEBUG`, SSE4.2, without IPO. LLVM format/tidy version
24.0.0git (`d75906c0dc9d412cc95e6d7cac5c2ff96f8947a1`) uses the worktree-local
MSVC compilation database; analysis removes only the MSVC PCH switches.
Hardware, RAM, active power scheme and source/binary identities accompany samples.

`ui_completion_benchmark` runs the actual application with isolated settings and
plugins disabled. Each independent process warms both modes, then runs 20 pairs
per workload. Timer/callback order is fixed within each pair. Both paths use the
same binary, real UI dispatcher, worker, capture/write/apply code and fixtures:
an 8 MiB ASCII mapped file ending in `needle`, and a modified 4 MiB ASCII ordinary
document. Files are freshly generated and filesystem-cache warm. These long-line
fixtures deliberately include actual rendering/style costs; they are not a
representative distribution of document shapes.

Finished-to-applied timestamps are recorded inside the real worker and UI apply
paths. The benchmark explicitly shows the frame and mapped MDI client, requires
visible editor windows, and checks that synchronous editing/redrawing reaches an
actual WM_PAINT. This measures API edit-to-paint completion, not physical keyboard
input or compositor presentation. Waiting uses MsgWaitForMultipleObjects so posted
notifications wake the UI normally.

UI CPU is GetThreadTimes on the UI thread, including the operation, input/paint,
and a minimum 160 ms observation interval. A slow UI operation may exceed that
minimum; this is not a fixed-duration CPU-utilization metric. Thread accounting
is quantized, so the summary averages CPU within each process. Other metrics use
within-process medians. The paired process deltas have a deterministic 5,000-draw
bootstrap 95% median interval. Worker/reaper CPU is not included.

The warmup holds AutoSave's onDone tail until the UI has applied its result, then
releases it. Each process subsequently runs the complete AutoSave capture suite
against the safe callback candidate, including capture/write failures, continuous
editing, independent close, overwrite serialization and backup retention/removal.
Standalone notification checks cover ready-with-blocked-onDone, the joining Task
counterexample, immediate results, stale operation identity and failed posting
with timer fallback. Existing search retirement integration covers burst task
replacement, eight blocked admission groups, admission retry, close and shutdown.
The deterministic stale-message check reuses the same HWND with a new operation
identity; it does not depend on the OS recycling a particular handle value.

Reproduce in an idle desktop session, with no other builds/tests/static analysis:

```powershell
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
for ($i = 0; $i -lt 20; $i++) {
    $csv = 'tmp/ui-completion/sessions/{0:D2}/results.csv' -f $i
    $p = Start-Process .\cmake-msvc-build\ui_completion_benchmark.exe -ArgumentList $csv -WindowStyle Hidden -PassThru
    $p.WaitForExit()
    if ($p.ExitCode -ne 0) { throw "Session $i failed" }
}
python tools/summarize_ui_completion.py tmp/ui-completion/sessions
ctest --test-dir cmake-msvc-build --output-on-failure
```

The explicit visibility retry handles the Windows hidden-launch first-ShowWindow
override. All earlier screening and the first, unverified-visibility campaign were
discarded; their generated files remain local under tmp and are excluded from the
retained sample summary. Generated fixture directories are not delivery artifacts.

## Results and production choice

All 20 retained visible process sessions passed, totaling 400 measured operations
per mode per workload. Each process also passed the blocked-onDone warmup and
the complete callback-candidate AutoSave capture/failure/close regression suite.
Raw observations are `performance/ui-completion-2026-12-06/sessions/*/results.csv`;
the generated paired summary is `summary.csv` in that directory's parent.

| Workload / metric | Timer | Callback | Paired change, 95% interval |
|---|---:|---:|---:|
| Mapped finished → applied, ms | 10.595 | 0.808 | −9.792 [−11.646, −8.899] |
| Mapped WM_TIMER | 1 | 0 | −1 [−1, −1] |
| Mapped completion notifications | 0 | 1 | +1 [+1, +1] |
| Mapped UI CPU, ms | 8.594 | 9.766 | 0 [−2.344, +2.734] |
| Mapped API edit → paint, ms | 3.208 | 3.414 | +0.138 [+0.108, +0.278] |
| AutoSave finished → applied, ms | 18.531 | 0.040 | −18.466 [−18.996, −17.790] |
| AutoSave work WM_TIMER | 2 | 2 | 0 [0, 0] |
| AutoSave completion notifications | 0 | 1 | +1 [+1, +1] |
| AutoSave UI CPU, ms | 236.719 | 235.938 | −0.781 [−3.906, +1.563] |
| AutoSave API edit → paint, ms | 33.193 | 33.152 | −0.006 [−0.450, +0.474] |

Columns are medians of process aggregates; the paired change is summarized
separately, so it need not equal the difference between the two displayed medians.

Adopt the mapped notification path: its approximately 9.8 ms result-latency gain
outweighs the measured approximately 0.14 ms edit/paint increase. No UI CPU gain is
demonstrated. These short mapped operations exchange one timer for one notification;
their total wakeup count is unchanged. They do not demonstrate fewer invalid wait
polls for long-running tasks. The slower fallback only changes admitted-task waits;
the existing admission retry remains active.

Retain production AutoSave: its safe candidate updates recovery bookkeeping sooner,
but the file bytes are already written in both paths. The timer still performs the
same capture/style work, and neither CPU nor edit/paint improves clearly. The
candidate adds one posted notification, an owner-retirement callback and a separate
outcome copy. This experiment therefore does not establish a net runtime benefit
for adopting that extra scheduling path. This decision is based on measured work
and latency, not implementation effort.

The mapped timer control shares the candidate's gate construction and disabled
onDone wrapper; it is an instrumented scheduling control, not a byte-identical
rebuild of the old binary. Allocation cost below UI CPU accounting resolution and
background retirement CPU were not separately attributed. The report makes no
CPU-saving claim for either candidate.

## Validation

The wrapper build, clang-format verification, worktree-local clang-tidy for both
production/test configurations, and all four C++ Core Guidelines chapter groups
completed without unresolved findings. Review found test-only defects in mutable
callback mode access, timeout guard cleanup, disabled-phase timestamp logging and
repeated deletion of a retired snapshot;
all were fixed and rechecked.
Exact worker/UI endpoints, visible client setup and actual WM_PAINT checks were
verified before retained collection. Final setup-boundary self-review keeps
AutoSave disabled while setup messages are pumped.

`autosave_completion_cleanup` deterministically recreates a deleted snapshot path
while onDone is held, then destroys the retained owner off the UI thread and checks
that the replacement survives. The old handoff failed in 0.55 s; the fixed handoff
passed in 0.55 s. All four chapter groups rechecked the followup diff. Six focused
tests passed in 14.19 s. This small regression is registered in CTest and can run
without collecting the performance campaign.

Focused checks passed for notification ownership/fallback, AutoSave capture,
mapped integration, worker retirement and retirement UI. The earlier full-suite
screening overlapped compilation/static analysis: 71/72 passed, with the existing
60 s editor integration timeout. That run is not final acceptance. Final full-suite
results are reported in the PR and issue after the shared desktop slot is free.

## Limits

No cold-cache, SMB, physical I/O/wait-stack or hardware keyboard-to-display claims
are made. The baseline's WPR permission restriction remains; no profiling policy
was changed. This experiment measures the local application paths directly. It
does not establish a universal callback advantage across other workloads or
background CPU, and no timing thresholds were added to CTest.
