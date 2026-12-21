# LSP native callback comparison (#221)

Source baseline: `8bc37ee6d27ebd3727d26796883f47db6823499a` (#220 merged).
The candidate is the commit containing this report; PR delivery records its exact
head. The sample manifest records measured source, executables, DLL and fixture
SHA-256 values independently of the report's eventual commit identity.

## Implementation and invariants

`MULTIPAD4_LSP_IO=callback` selects experimental B for both the transport probe
and the real LSPClient DLL. Unset or `synchronous` selects A, the existing
CreatePipe/dedicated-reader/writer implementation. This is an experiment selector,
not a new editor preference or a generic asynchronous runtime.

B uses local byte-mode overlapped named-pipe parent ends and synchronous inherited
child stdin/stdout. Each name is first-instance only; a protected DACL permits the
current user and SYSTEM, remote clients are rejected, and the connected client PID
must equal the host PID. Name collisions or competing connections fail closed.
Only the existing explicit stdin/stdout/stderr handle list is inherited. Children
start suspended, enter the kill-on-close Job, then resume. Grandchildren retaining
pipe handles are killed with that Job.

Read and write are independently serialized, with one request in flight per
direction. StartThreadpoolIo precedes every request; immediate failures balance
with CancelThreadpoolIo, while synchronous success still waits for the kernel
completion notification. Completion callbacks only record bounded results and
submit work. JSON decoding/framing run in background workers, as in A, rather
than on the UI or in the I/O completion callback. B's workers and I/O share the
Windows default pool; no custom pool limit, priority, coroutine, or executor was
introduced. Pending buffers and the active JSON/frame remain owned until the
corresponding completion. Completed writes release their payload before idle.

Both paths retain 64 KiB read chunks, 4 KiB kernel pipe buffers on this Windows
host, Content-Length framing, partial-write progression and FIFO order. Queue
limits remain 4096 outgoing / 1024 incoming messages and 32 MiB per queue, with
separately bounded active requests/decoder storage. The existing wake/event and
plugin timeout, stale-response, encoding, sync and format-before-save policies
are unchanged. Shutdown publishes stopped, takes direction gates, cancels pending
requests, waits for I/O callbacks, then cancels/joins work callbacks before
releasing buffers and handles. At this revision plugin callers destroy Transport directly, so this drain can
run on the UI. The [#222 follow-up](LSP_COROUTINE_COMPARISON.md) corrects the earlier
background-retirement claim and adds identical off-UI retirement to opt-in B/C.
The historical measurements below still describe this revision, not that later
retirement implementation.

## Reproduction and measurement policy

Same host/toolchain as [the baseline](ASYNC_BASELINE.md): Windows 11, i9-12900HK,
20 logical processors, MSVC 19.44.35228, C++20 RelWithDebInfo `/O2 /Ob1 /DNDEBUG`,
x64 SSE4.2. Build directories, TEMP and fixtures stay inside the issue worktree.
No build, test, static analysis or competing measurement runs during collection.

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build,tmp | Out-Null
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File tools/measure_lsp_callback.ps1
python tools/summarize_lsp_callback.py docs/performance/lsp-callback-2026-12-05/sessions
```

The runner generates the same four deterministic file fixtures required by the
existing real-editor baseline. Those file timings are not an LSP adoption metric.
Each paired session launches independent A and B processes, alternating AB/BA
order. Transport warms each 1/3/8-server case, samples one second idle, checks 20
single replies and 20 rounds of 500 replies/server, then times destruction plus actual server-process exit. Real UI
sessions load the actual LSPClient DLL and check 20 edit/sync/hover/calltip endpoints
and 15 format/save operations on the same ~657 KiB document. Message identities, counts and saved content
are asserted. These deterministic mock servers exercise protocol and delivery,
not a real language server's computation.

The UTF-8 document starts at 672,920 bytes. Each operation adds one byte,
so the hover and format/save phases end at 672,940 and 672,955 bytes respectively.
The archived `plugin.txt` files retain the erroneous `_2mib` suffix. New reports
use `_657kib` and show the final byte count for each phase. Both versions use
the same sample rows for aggregation. The timings below are the original measurements.

After reviewing the first campaign, only Transport samples were recollected with
an equal actual-process-exit endpoint. `pre-exit-endpoint/` preserves every old
Transport CSV and the superseded summary; none enters final statistics. The
original UI reports remain valid: their executable, DLL and mock server did not
change, and `hashes.csv` identifies them. `transport-hashes.csv` identifies the
corrected probe/source and unchanged other binaries. The standalone reproduction
command above collects both using the final probe; `-RefreshTransport` repeats
only Transport while retaining UI reports. The preliminary sanity pair is also
excluded. No build, test or review overlapped either controlled campaign.

Statistics reuse #220's frozen median/MAD/bootstrap implementation (seed 220,
2000 resamples). The independent unit is a whole session; per-request samples are
aggregated within it. No request-tail p95/p99 claim is made. Compare both the
fresh alternating A sample and #220's frozen bands; do not count the removal of
two dedicated threads alone as a resource benefit. Production adoption requires
actual total-resource benefit with no repeatable target-latency regression under
the already-frozen rules.

## Results and production decision

[Final raw statistics](performance/lsp-callback-2026-12-05/sessions/summary.csv)
contain 20 independent AB/BA Transport pairs and the retained 20 real-DLL UI
pairs, producing 190 backend/metric combinations. All assertions passed.

Each table cell is **A / B**, the median of 20 independent sessions.

| Servers | Idle threads | Private MiB | Working-set MiB | Small RTT ms | Batch messages/s | Actual server exit ms |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 14.0 / 14.0 | 12.85 / 12.89 | 34.53 / 34.46 | 0.0660 / 0.0696 | 328706 / 328864 | 1.850 / 1.810 |
| 3 | 26.0 / 23.0 | 15.86 / 15.81 | 50.51 / 50.40 | 0.0910 / 0.1079 | 758611 / 746721 | 4.211 / 2.776 |
| 8 | 56.0 / 45.0 | 23.99 / 23.59 | 90.27 / 90.00 | 0.1679 / 0.1851 | 1373008 / 1276083 | 9.621 / 5.884 |

B reduces measured idle total threads by 11.5% / 19.6% for 3 / 8 servers, with
no one-server reduction. This is a process-tree census, not an inference from
removing dedicated threads. Batch thread medians A/B are 14/15, 26/25 and 56/49.
After actual server exit they are 8/11, 8/13 and 8/17: default-pool workers remain
in the host at this endpoint. Pool expiration time was not measured. These
observations prevent treating active-server thread savings as a general lifecycle
resource saving; the one-server batch snapshot also exceeds the frozen 14-thread
band.

Private bytes change by +0.27% / -0.27% / -1.67% for 1/3/8 servers, all below the
frozen minimum 5% effect requirement. Working-set differences are at most 0.31%.
Idle CPU medians are 0 for both, at 15.625 ms quantization; this does not establish
zero CPU/wakeups or an improvement. Whole-workload partial context-count medians
A/B are 333.5/420.5, 558.5/631 and 1218/997. They are not isolated idle wakeups or
complete scheduler event counts and do not alone decide adoption.

Against the fresh matched control, B's three-server RTT rises 18.5%: A's bootstrap
median interval is 0.08825–0.09970 ms, B's 0.10140–0.11313 ms. Eight-server batch
throughput falls 7.1%: A's interval is 1,351,212–1,390,503 messages/s, B's
1,250,225–1,310,251. Those fresh-control intervals separate, although neither B
interval lies beyond #220's wider historical frozen bad-direction band. Both
facts are retained; the historical-band rule does not establish its formal
latency/throughput regression trigger, and the fresh comparison does not support
a performance gain.

On the ~657 KiB document, actual DLL UI hover medians A/B are **7.270 / 7.111 ms**
and format/save medians are **34.189 / 34.800 ms**.
Their bootstrap intervals overlap and B remains inside the frozen latency bands.

Actual child-process exit is approximately unchanged for one server (overlapping
intervals), and 1.52 / 1.64 times faster for 3 / 8 servers. The earlier **6–8 times
shutdown claim is withdrawn**: that probe stopped at Transport destruction return,
allowing B's cancellation barrier to precede actual child termination. Final exit
timers include waits for every held fixture-server process handle to signal;
handle capture and identity/count checks occur before timing. Console hosts are
excluded from this exit wait because they live with the probe itself, while the
unchanged resource census still includes its observation facilities.

Both fresh A and B working sets exceed the old #220 bands. This common shift
cannot be attributed to B, and prevents claiming every absolute secondary
resource metric passed the historical gate. Fresh A remains visible in the data.

**Keep A as the production default.** B has specific multi-server active-thread
and actual-exit benefits, but negligible memory savings, additional one-server
batch/retained-pool threads, and mixed fresh-control interaction performance.
The complete data does not support broad adoption. B remains an explicit opt-in
experiment; no coroutine runtime or automatic backend-switch policy was added.

Final wrapper builds passed. Of 67 registered CTests, 65 passed in the initial
full run; `ordinary_search_storage` hit its existing completion budget and
`editor_integration` timed out during competing desktop/CPU work. Those two plus
all four A/B LSP tests passed unchanged in an isolated six-test rerun (98.40 s).
The subsequent benchmark-only endpoint fix passed A/B preflights and all final
20 paired runs, including exact server-count and actual-exit assertions. No
production C++ or CTest thresholds changed in that correction.

## Validation and limitations

The same protocol and editor integration tests run under A and B. Added regression
cases exercise failed startup cleanup, slow bytewise split frames, FIFO traffic,
a grandchild retaining pipe handles, and repeated construction/destruction. Existing
cases cover large concurrent read/write traffic, bounded queues, malformed/partial
messages, abrupt disconnect, exit details and shutdown with blocked writes. The
editor test retains capability/position encoding, sync/overflow recovery and
format-before-save checks.

Formatting and clang-tidy use repository rules and MSVC build flags. Changed-line
tidy has no diagnostics; 13 existing warnings in unchanged test code are outside
this diff. All four required C++ Core Guidelines chapter passes and a final
recheck have no unresolved findings. This is Win32 code; clazy is inapplicable.

Resource observations retain #220's limits: parent plus direct child process
census (these measurement fixtures have no grandchildren), endpoint thread counts,
summed working sets that double-count shared pages, quantized GetProcessTimes CPU,
and partial PDH context-count differences that miss short-lived threads. One-second
idle CPU cannot establish tiny improvements or zero wakeups; observed context
switches are not exact scheduler wakeups. No ETL, real-server load, controlled cold
cache or SMB measurements were performed. Named pipes reject remote clients.
There is no product visual change; DPI/IME/drag checks and screenshots were not
needed for this transport-only experiment.
