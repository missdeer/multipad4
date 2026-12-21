# LSP coroutine continuation experiment (#222)

Source baseline: `9622a71b149f9ed49ef41158973a87534166ec58`. The delivery
PR records the final candidate SHA; measured C++ is commit `c642ec1bbc356a970e97b802739308b47504daaf`.
A follow-up only uses the portable `-UNDEBUG` spelling for the same test assertion
configuration; it changes no measured C++ implementation. The sample manifest separately identifies
the measured sources and binaries. This follows the completed
[baseline](ASYNC_BASELINE.md) and [native callback B comparison](LSP_CALLBACK_COMPARISON.md).

## Contract and scope

`MULTIPAD4_LSP_IO=coroutine` selects C; `callback` selects B. Unset still selects
production A. C adds exactly two lazily started, owner-held `IoContinuation`
frames, one for each serialized direction. It uses B's same native pipes,
OVERLAPPED objects, 64 KiB read buffer, queue/batch limits, Windows default pool,
completion notification and worker submissions. Both call the identical
`Process` implementation; JSON/framing remains on workers. No continuation runs
on the I/O callback, and no extra worker submission is added by C.

This is the first LSP-specific void task, not a general AsyncTask runtime.
Initial suspend retains a not-yet-started frame; a direction worker resumes it.
Each awaiter submits/processes one direction cycle then suspends. A write cycle
can also suspend idle or while an earlier write is pending, exactly as B returns
in those cases. Final suspend retains completed test frames for owner destruction;
the production loops normally remain suspended until shutdown. Moving transfers
exclusive ownership. Discarding the public LSP request does not discard the
transport or its frames: a preallocated background retirement work item owns the entire transport.
No frame destroys itself, detaches, resumes from `work::Task::onDone`, or joins
the UI. Both opt-in B and C now prepare this same retirement work item and pin
the containing module before starting I/O. Session destruction and error paths
suppress future wake callbacks, transfer ownership and submit retirement work.
The worker drains and deletes the transport, and releases the DLL pin with
FreeLibraryWhenCallbackReturns after callback return. The retirement callback
never waits on itself: its work object is closed without a join, and its waits
refer only to the distinct direction I/O/worker objects. There is no allocation at
the ownership handoff and no fallback to a UI I/O join. A continues its existing
cleanup policy. This corrects the earlier #221 report assumption that plugin
callers already retired transports in the background. The old Task borrowing/destructor contracts remain untouched.

The direction gate is held by the *worker*, outside the coroutine. The coroutine
contains no lock guard or thread-affine state across suspension. Completion may
arrive before `await_suspend` returns, but must acquire that same gate; it cannot
publish/queue the next cycle until suspension and the submitting worker return.
Only workers resume the frame under the gate. Duplicate writer wakeups encounter
`pending` and suspend without another submission. The coroutine never stores a
callback-local pointer or a thread-local cancellation scope.

The inherited native state transitions remain:

| Event | State/action |
|---|---|
| Submission | Under gate: zero OVERLAPPED/count, mark pending, StartThreadpoolIo, issue native request |
| Pending or synchronous success | Keep pending; synchronous success still generates its sole kernel notification |
| Immediate failure without notification | CancelThreadpoolIo balances registration, clear pending, publish transport failure |
| Completion | Under gate: clear pending, record bytes/error, submit existing worker unless stopped |
| Cancel/abandon | Publish stopped, acquire both gates, CancelIoEx; ERROR_NOT_FOUND is benign and never implies callbacks have exited |
| Reclaim | Wait for I/O callbacks, cancel/drain workers, then release buffers, handles and frames |

Cancellation never substitutes CancelThreadpoolIo for CancelIoEx. No frame is
freed merely because the kernel completed. Coroutine submission/parser exceptions
are handled inside the shared noexcept Process and sent to the existing transport
failure channel; no exception is stored in an abandoned frame. An uncaught exception
escaping that internal noexcept boundary is a programming error and terminates.
After transport retirement, wake delivery is detached; late results/errors remain
owned by the retiring transport and are discarded at destruction, without a UI
exception or a retained promise result. After document/window closure, existing
plugin identity, epoch and document revision/version
checks discard stale results on the UI; this experiment adds no UI application
path, and preserves format-before-save.

## Reproduction and validation

Same Windows 11 / i9-12900HK (20 logical processors), MSVC 19.44.35228,
C++20 x64 SSE4.2, RelWithDebInfo `/O2 /Ob1 /DNDEBUG` configuration as #220/#221.
All fixtures and generated files remain in the issue worktree. Named-pipe LSP
messages do not use a disk-cache control. File fixtures are only required by the
existing real-editor UI runner and do not enter the LSP adoption decision.

```powershell
New-Item -ItemType Directory -Force cmake-msvc-build,tmp | Out-Null
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
powershell -NoProfile -ExecutionPolicy Bypass -File tools/measure_lsp_callback.ps1 -Coroutine
python tools/summarize_lsp_callback.py docs/performance/lsp-coroutine-2026-12-06/sessions --coroutine
```

The runner reuses #221's 20 alternating independent process pairs, 1/3/8 servers,
normal event waits, 20 RTT deliveries and 20 batches of 500 messages/server,
actual server-process exit, and actual LSPClient DLL UI hover and format/save
assertions on the [same ~657 KiB document](LSP_CALLBACK_COMPARISON.md).
The archived `_2mib` label was incorrect. The original timings are unchanged.
B and C use the same binaries and mock datasets.
Statistics reuse #220's frozen median/MAD/bootstrap implementation and bands;
session medians are independent units, not individual request samples.

`lsp_coroutine_lifetime` uses barriers/semaphores to force early completion before
await_suspend returns, then both normal resume and cancellation that suppresses
resume. It checks initial suspension, completion/final suspension, cross-thread
resumption, abandonment before/after first start, and 10,000 create/abandon cycles
with all tracked allocations and frame-local lifetimes back at their initial
counts. These deterministic tests exercise the gate/owner protocol; they do not
claim to force every Windows kernel cancellation outcome. The native retirement regression retains a destructor sentinel in the wake
closure, retires a transport with pending idle reads, and asserts final payload
destruction occurs on a different thread after the public owner gives it up.
The actual native pending/success/failure/close paths additionally run through the shared protocol
tests and repeated transport construction/destruction under C.

The [MSVC object disassembly](performance/lsp-coroutine-2026-12-06/frame-assembly.txt)
shows a single operator new call requesting 0x60 (96) bytes per actual LSP
Loop, hence two allocations / 192 requested bytes per server, excluding heap
metadata. Frames are allocated only at startup, never per message. The separate
micro fixture has its own measured frame size; it is not substituted for the
actual LSP frame measurement.

The micro probe reports allocated fixture frame bytes/count, creation/destruction,
ready awaits, suspend/resume, and cross-thread semaphore round trips. Optimizers
may collapse ready awaits; this is an optimized lower bound, not a scheduling
measurement. Cross-thread figures include both semaphore directions and worker
scheduling, not just coroutine instructions. End-to-end results decide adoption.

## Results and decision

[Raw samples and final statistics](performance/lsp-coroutine-2026-12-06/sessions/summary.csv)
contain 20 independent alternating B/C Transport pairs, 20 actual-DLL UI pairs,
and 20 micro/lifetime probes: 196 backend/metric combinations. Every content,
identity, count, save and lifetime assertion passed. Collection ran without
competing builds, tests or static analysis. Source-only review ran concurrently.

Each cell is **B / C**, the median across the 20 independent sessions.

| Servers | Idle total threads | Private MiB | Working-set MiB | RTT ms | Batch messages/s | Actual server exit ms |
|---:|---:|---:|---:|---:|---:|---:|
| 1 | 14 / 14 | 12.908 / 12.955 | 33.922 / 33.924 | 0.07378 / 0.07165 | 328222 / 329689 | 1.624 / 1.681 |
| 3 | 23 / 23 | 15.787 / 15.768 | 49.332 / 49.279 | 0.09963 / 0.11225 | 745677 / 747047 | 2.780 / 2.754 |
| 8 | 45 / 45 | 23.531 / 23.496 | 88.008 / 88.000 | 0.19823 / 0.18378 | 1258920 / 1253968 | 5.210 / 5.421 |

The matched B/C bootstrap intervals overlap for RTT, throughput, actual exit,
private bytes and working set at every server count. RTT changes by -2.9%,
+12.7%, -7.3%; these mixed point estimates do not establish an improvement or
repeatable regression. Throughput differences are below 0.5%. Private-byte
changes are below 0.4%, far below the frozen minimum 5% benefit requirement;
there is no total-thread reduction. After actual server exit the B/C thread
medians are identically 11/13/17: retained default-pool workers remain.

On the ~657 KiB document, actual DLL UI hover is **6.613 / 6.960 ms** and format/save is
**33.978 / 34.619 ms**. Their B/C median intervals overlap: hover
6.434-6.859 / 6.705-7.500 ms; format/save 33.639-34.768 / 33.934-35.691 ms.
C has no demonstrated UI benefit. Those latency intervals stay inside #220's
frozen bad-direction bands. Several absolute historical secondary bands are
exceeded, especially working sets and retained pool threads in both fresh B/C;
C's eight-server interactive private-byte interval also exceeds the historical
upper band. The fresh same-binary control is retained, and this report does not
attribute common historical shifts to coroutine frames or claim that all
secondary historical gates passed.

Idle CPU medians are zero at GetProcessTimes quantization, not evidence of zero
wakeups or an improvement. Partial observed context-count medians B/C for 1/3/8
servers are 545/631.5, 739.5/708.5, 1259/1179.5. These are neither complete
scheduler events nor isolated idle wakeups and do not decide adoption.

The micro fixture allocates one 64-byte frame in every session (the actual LSP
frame remains 96 bytes, as identified above). Session medians are 54.44 ns for
create/destroy, 0.266 ns per optimized ready await, 3.289 ns per suspend/resume,
and 394.77 ns per cross-thread semaphore round trip. Session ranges are
43.40-68.42, 0.223-0.472, 2.542-3.934, and 191.65-741.40 ns respectively.
These are compiler/host-specific costs, not an end-to-end speed prediction.
All 20 probes returned tracked allocations and frame-local lifetime counts to
baseline after stress; they do not measure expiry of retained Windows pool threads.

**Retain callbacks for native LSP I/O; keep A as the production default.** C
satisfies the local owned-frame contract but shows no established end-to-end or
resource advantage over matched B, adds two startup allocations / 192 requested
bytes per server, and retains extra coroutine resume state/dispatch. Keep C only
as an explicit reproducible experiment; do not spread it to production task or
Channel APIs on this evidence. The common native-background-retirement fix is
retained in B/C, independently of the coroutine adoption decision. No automatic
backend-selection preference or general asynchronous runtime was introduced.

The initial full CTest suite passed **71/71** (398.43 seconds). The subsequent
retirement correction passed all **8/8** affected editor and A/B/C LSP checks
(87.29 seconds), including off-caller destruction with pending I/O.
clang-format and clang-tidy ran using the MSVC compilation database; no diagnostics
remain in changed code. Thirteen diagnostics in unchanged LSPTests code are the
same existing test-only warnings recorded by #221. This is Win32, so clazy is
inapplicable. All four required C++ guideline groups, plus Enum/A/NR, are checked;
all four retirement follow-up rechecks also completed with no findings.


## Limits

The deterministic completion server measures client transport and UI delivery,
not language-server computation. No real-server workload, ETL/precise idle wakeup
trace, controlled cold-cache or SMB run is claimed. Resource observations retain
#220/#221's endpoint/quantization and partial context-switch counter limitations.
No product visual change was made; DPI/IME/drag screenshots are inapplicable.
This bounded continuation is not evidence that a general result-bearing task,
detached frame reclamation, Channel, cross-thread LazyDocument/LazySearch
cancellation, or arbitrary awaitables would be safe or beneficial.
