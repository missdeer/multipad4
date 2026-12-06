# Search request cancellation experiment (#224)

Baseline: `9622a71b149f9ed49ef41158973a87534166ec58`, after the completed
[#220 baseline](ASYNC_BASELINE.md). This is a test-only candidate; production
SearchWork, FileIO, decoding, snapshots, stale-result checks and admission are unchanged.

## Question and scope

Does an owned OVERLAPPED read with background CancelIoEx improve cancellation
completion and retirement over SearchTask's background CancelSynchronousIo retries,
without a UI-return or buffered-read regression? Compare the same SearchTask
scheduler, token, thread lease, eight-group admission and final-completion ownership.
The candidate deliberately retains its worker until GetOverlappedResult acknowledges
completion. This isolates request cancellation; it is not an IOCP/coroutine worker
reclamation experiment. Existing synchronous cancellation remains available for open
and other synchronous phases.

Each candidate operation owns a duplicated file handle, event, OVERLAPPED, explicit
64-bit offset and 256 KiB buffer. A mutex serializes token-check/submission against
request cancellation. The cancel callback runs in the Windows background pool;
an atomic flag permits only one cancellation callback per operation, including
repeated Cancel calls before final completion.
Reset only requests cancellation and retires ownership. A successful cancellation
does not authorize destruction: final completion and all callback references must
finish first. ERROR_NOT_FOUND and success winning a cancellation race are accepted.
No thread-bound ReadCancellation is transferred or suspended.

The synchronous control deliberately uses the same request allocation, duplicate
and event (the event is unused). Thus handle/private-byte comparisons control for
fixture allocation and cannot establish production memory savings; the candidate
would add event/operation ownership to a production buffered reader.

## Reproduction

Windows 11 Pro 10.0.26300, i9-12900HK (20 logical CPUs), 34,107,224,064 bytes RAM;
MSVC 19.44.35228, C++20, RelWithDebInfo `/O2`, SSE4.2. Outputs must remain in the
issue worktree. Stop concurrent builds, static analysis and test workloads before
collecting samples. The normal OS/background services remain running.

```powershell
New-Item -ItemType Directory cmake-msvc-build -Force
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build -R 'request_cancellation|search_retirement|fileio_roundtrip|file_search|editor_integration' --output-on-failure
1..20 | ForEach-Object {
    .\cmake-msvc-build\request_cancellation_benchmark.exe "cmake-msvc-build/request-samples/session-$_"
    if ($LASTEXITCODE) { throw "Session $_ failed; keep its output" }
}
python tools/summarize_request_cancellation.py cmake-msvc-build/request-samples
```

Each fresh process runs correctness checks followed by 21 alternating-order pairs.
Run 0 is warmup; retain it in raw CSV but exclude it from summaries. Each read sample
consumes 64 MiB in 256 KiB chunks from a just-written cached file; open, allocation,
fixture write, decoding, matching and UI paint are outside its timer. Check returned
byte counts and each chunk's first/last byte. These are warm buffered API timings,
not physical-disk throughput or full-search/editor latency.

Cancellation uses an already-open, connected local byte pipe with no available
data. The candidate acknowledges pending submission; the synchronous control waits
2 ms after entering its callback because synchronous ReadFile has no such signal.
This fixture supplies a deterministic pending request, **not SMB/file-system evidence**.
Times share a monotonic epoch: Reset return, ReadFile/GetOverlappedResult return,
and request-owned event/duplicate closure. Group release is separately observed by
polling registry admission at 1 ms intervals (an upper-bound observation, not an
exact kernel/destructor timestamp). The request release timestamp precedes the
remaining trivial member destruction/deallocation. Resource columns are one
pre-cancel snapshot, not sampled peaks, process-tree accounting or leak proof.

## Correctness and phase boundaries

The contract checks cancellation before submission, pending request cancellation,
100 submission/completion races accepting either success or abort, one-byte short
read, ERROR_NOT_FOUND after completion, independently cancelled requests sharing
one underlying handle, eight blocked groups rejecting a ninth, and full group
drain before replacing jobs. Each of the eight pending groups receives 100 Cancel
calls and verifies exactly one native cancellation callback. Repeated processes exercise handle reuse only after
final completion; numeric Windows handle reuse is not assumed or forced. Late
notifications cannot target freed request memory because callbacks own the request.

The existing file/search and GUI-retirement regressions cover snapshot isolation,
late-result rejection, worker leases, rapid replacement, window shutdown and
admission closure. They do not establish candidate performance for those phases.
The candidate makes no API, resource-policy or UI change in production.

| Phase | Relevant API / limitation |
|---|---|
| Open | CreateFileW remains synchronous even with FILE_FLAG_OVERLAPPED |
| Buffered read | Candidate ReadFile + OVERLAPPED / CancelIoEx experiment |
| Enumeration | FindFirstFile/FindNextFile remain unchanged |
| Metadata | GetFileSizeEx / attributes remain unchanged |
| Mapped touch | Mapping/copy page faults remain unchanged |

## SMB attempt

Get-SmbMapping reported `E: -> \\192.168.233.126\D` and
`H: -> \\192.168.233.126\h`; H could not be accessed. D was accessible and the
existing controlled fixture identified SMB **3.1.1**. Running search_retirement
with both MULTIPAD4_SMB_TEST_ROOT and MULTIPAD4_SMB_TEST_LOCAL_ROOT set to D's UNC
path failed FSCTL_REQUEST_OPLOCK with **ERROR_INVALID_FUNCTION (1)**. The fixture
removed its uniquely named file; [raw output](performance/request-cancellation-2026-12-06/smb-oplock.txt)
is retained. Thus neither controlled blocked-open nor blocked-read SMB acceptance
was achieved. No pipe result substitutes for either. No controlled cold-cache or
kernel physical-I/O/page-fault attribution was collected.

## Results and adoption decision

Twenty fresh processes completed successfully in an exclusive window after the
other issue owner's build/test/static-analysis workloads stopped. All 840
variant rows (420 pairs) per CSV are retained (including warmup); each summary uses the 20
session medians after discarding run 0. The summarizer checks completeness,
nonnegative finite values and a constant-data bootstrap self-check. Fixed seed 224,
2,000 bootstrap replicates, MAD and the #220 variance-envelope rules are used.
No tail percentile is claimed from these session medians.

| Metric (ms) | Synchronous median [95% CI] | Request median [95% CI] |
|---|---|---|
| Reset-return proxy | 0.01228 [0.01180, 0.01280] | 0.00968 [0.00908, 0.01010] |
| Final I/O API return | 0.06715 [0.06275, 0.06950] | 0.08173 [0.07850, 0.08485] |
| Request event/handle release | 0.07208 [0.06933, 0.07642] | 0.08575 [0.08213, 0.08915] |
| Group-release observation | 31.73772 [31.58705, 31.78782] | 31.42740 [31.29473, 31.66293] |
| Warm 64 MiB read | 10.46898 [10.32570, 10.66908] | 10.44283 [10.36040, 10.58950] |

Both controls had 71 pre-cancel handles and 3,876,864 median private bytes; these
matched-allocation snapshots establish no production resource improvement. Both
retain their SearchTask worker through final acknowledgement; replacing the read
cancellation primitive alone does not return that worker early. The group remains
subject to the existing retry-owner lifetime, independently of request completion.
The 1 ms polling interval and Windows sleep scheduling limit group timing precision.

**Decision: retain the production path.** The request candidate does not improve
final completion or request release; it establishes no group-retirement benefit
(overlapping CIs and less than the 5% minimum effect). Warm
read CIs overlap; no throughput advantage is established. Reset-return is a proxy
on the main benchmark thread, not a measured UI gesture/paint; its observed 21.2%
median improvement also falls below the #220 MAD-derived 27.2% minimum effect for
this control. No adoption claim is made for SMB, disks, GUI latency, CPU, peak
memory, thread count or kernel fault/cancellation attribution. This is a negative
decision for the measured worker-retaining candidate, not proof that every future
callback/IOCP implementation is slower. A future experiment should justify a
different scheduling policy separately and obtain controllable SMB read/open
fixtures before a filesystem-wide cancellation claim.

The [raw dataset](performance/request-cancellation-2026-12-06/) contains complete
CSV files, summary, isolated-test and SMB-failure evidence. Final measured source SHA256:
`82A2C36E76E8A8147C82508DE7556EE08737E9CBB33568173EB0BB777BFDFC9A`.
Final measured binary SHA256:
`8010A51C25416F203816154AE2BF79FDB2D929B711D83A9D637891888C5E1172`.
All 20 sessions were recollected after the cancellation-deduplication regression;
there are no subsequent C++ changes. The initial pre-deduplication samples/source
remain separately identifiable in Git commit `ba65e82cdc4d11c3fa9362807d5a49297e34820a`.

During preliminary concurrent checks, editor smoke timed out and one contract
run failed a generic handle-creation check. Diagnostics were improved to preserve
the Win32 error; five fresh-process repetitions and all 20 final sessions passed.
The initial handle failure was not reproduced and no root cause is asserted.
Isolated editor smoke then passed in 51.77 s. These preliminary timings were
discarded. Correctness evidence does not depend on latency thresholds in the probe.

Validation: wrapper build passed; repository-configured
clang-format and clang-tidy passed (MSVC-compatible C++20/SSE4.2 analysis settings,
one documented ownership-transfer suppression); all four required C++ guideline
chapter passes and finding rechecks cleared. Main-agent Enum/A/NR coverage found
no issue. Final focused file/search/GUI-retirement tests passed 6/6; isolated editor
smoke plus candidate passed 2/2. The full enabled suite ran all 69 tests: 68 passed,
and editor_without_plugins timed out at 60 seconds during another owner's large
build. After that build ended it passed alone in 46.05 seconds. The raw full run
and isolated retry are retained; this is not a single-run 69/69 pass. The final
deduplication change passed all six affected checks and all four scoped review
rechecks, followed by 20 complete quiet-session contract runs. No product visuals changed; screenshots and
drag/IME/multi-monitor manual checks are not applicable to this test-only change.
