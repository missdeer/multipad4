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
releasing buffers and handles. This preserves background retirement by callers.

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
single replies and 20 rounds of 500 replies/server, then times shutdown. Real UI
sessions load the actual LSPClient DLL and check 20 edit/sync/hover/calltip endpoints
and 15 2 MiB format/save operations. Message identities, counts and saved content
are asserted. These deterministic mock servers exercise protocol and delivery,
not a real language server's computation.

Statistics reuse #220's frozen median/MAD/bootstrap implementation (seed 220,
2000 resamples). The independent unit is a whole session; per-request samples are
aggregated within it. No request-tail p95/p99 claim is made. Compare both the
fresh alternating A sample and #220's frozen bands; do not count the removal of
two dedicated threads alone as a resource benefit. Production adoption requires
actual total-resource benefit with no repeatable target-latency regression under
the already-frozen rules.

## Results and production decision

[Raw independent sessions and statistics](performance/lsp-callback-2026-12-05/sessions/summary.csv)
contain 20 AB/BA pairs and 190 backend/metric combinations. All assertions passed.
The preliminary runner sanity pair is preserved separately and excluded.

Each table cell is **A / B**, the median of 20 independent sessions.

| Servers | Total idle threads | Private MiB | Working-set MiB | Small RTT ms | Batch messages/s | Exit ms |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 14.0 / 14.0 | 12.94 / 12.91 | 34.34 / 34.34 | 0.0607 / 0.0701 | 314022 / 314516 | 1.466 / 0.221 |
| 3 | 26.0 / 23.0 | 15.97 / 15.87 | 50.06 / 49.98 | 0.1097 / 0.1256 | 653614 / 643421 | 4.246 / 0.507 |
| 8 | 56.0 / 45.5 | 24.00 / 23.61 | 89.18 / 89.07 | 0.1939 / 0.2144 | 1181125 / 1164660 | 9.756 / 1.234 |

Actual DLL UI hover median: **7.270 / 7.111 ms**;
2 MiB format/save median: **34.189 / 34.800 ms**.
Their bootstrap intervals overlap, and B remains inside #220's frozen latency
bands. Small-message RTT medians rise about 10–15%, but the frozen rules do not
establish a repeatable latency regression; no such regression is claimed. Batch
throughput likewise does not establish a gain or regression.

B's measured total thread reductions are 11.5% / 18.8% for 3 / 8 servers, with
no reduction for one server. This is a process-tree census, not a deduction from
the two dedicated reader/writer threads. Shutdown improves roughly 6.6–8.4 times.
Private bytes decrease only 0.21% / 0.65% / 1.64%, below the frozen minimum 5%
effect requirement; working-set differences are at most 0.15%. Idle CPU medians
are 0 for both, at 15.625 ms quantization: this cannot establish zero CPU/wakeups
or an improvement. Whole-workload partial context counts have medians A/B
532.5/591, 829.5/795.5 and 1464.5/1223 for 1/3/8 servers; these are not isolated
idle wakeups and are not complete scheduler event counts.

Both fresh A and B working-set measurements exceed the old #220 bands; the
common shift cannot be attributed to B by this comparison. It also prevents
claiming that every absolute secondary resource metric passed the frozen gate.
The matched A sample is retained so this drift is visible rather than hidden.

**Keep A as the production default.** B demonstrates specific multi-server
thread-count and shutdown benefits, but no meaningful committed-memory or
working-set reduction, no one-server thread benefit, and no general improvement
of the measured interaction endpoints. A broad total-resource adoption claim is
not supported. The optional B implementation remains reproducible for #222's
separate same-policy coroutine comparison. No coroutine runtime or automatic
server-count-dependent backend policy was added.

Final wrapper build passed. Of 67 registered CTests, 65 passed in the initial
full run; `ordinary_search_storage` hit its existing completion budget and
`editor_integration` hit its timeout during competing desktop/CPU work. The two
failures plus all four A/B LSP tests then passed in a fully isolated six-test
rerun (98.40 s), using the final candidate. All 67 tests therefore passed across
the suite and isolated reruns. No test thresholds were relaxed.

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
