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
drain before replacing jobs. Repeated processes exercise handle reuse only after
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
| Reset-return proxy | 0.01320 [0.01273, 0.01393] | 0.01045 [0.00995, 0.01078] |
| Final I/O API return | 0.06443 [0.05965, 0.06748] | 0.08328 [0.07708, 0.09033] |
| Request event/handle release | 0.06975 [0.06715, 0.07415] | 0.08683 [0.08090, 0.09453] |
| Group-release observation | 31.34750 [31.24962, 31.46218] | 31.36958 [31.26143, 31.64470] |
| Warm 64 MiB read | 10.85530 [10.66060, 11.05895] | 11.01373 [10.81365, 11.49028] |

Both controls had 71 pre-cancel handles and 3,670,016 median private bytes; these
matched-allocation snapshots establish no production resource improvement. Both
retain their SearchTask worker through final acknowledgement; replacing the read
cancellation primitive alone does not return that worker early. The group remains
subject to the existing retry-owner lifetime, independently of request completion.
The 1 ms polling interval and Windows sleep scheduling limit group timing precision.

**Decision: retain the production path.** The request candidate does not improve
final completion, request release or group retirement in this local fixture. Warm
read CIs overlap; no throughput advantage is established. Reset-return is a proxy
on the main benchmark thread, not a measured UI gesture/paint; its observed 20.8%
median improvement also falls below the #220 MAD-derived 26.1% minimum effect for
this control. No adoption claim is made for SMB, disks, GUI latency, CPU, peak
memory, thread count or kernel fault/cancellation attribution. This is a negative
decision for the measured worker-retaining candidate, not proof that every future
callback/IOCP implementation is slower. A future experiment should justify a
different scheduling policy separately and obtain controllable SMB read/open
fixtures before a filesystem-wide cancellation claim.

The [raw dataset](performance/request-cancellation-2026-12-06/) contains complete
CSV files, summary, isolated-test and SMB-failure evidence. Measured source SHA256:
`E016ED7312F82234E7B9CFB371F398A7B8E2EBFAC2F209CE524444234D7E1257`.
Final source SHA256:
`6CD119A0ED39691B94199D79349F44333076B5EB516390355FEF764CFBEA3C8D`.
The post-sampling C++ changes add explicit standard-library headers and
`cancel.close(); reads.close();` before success to expose final flush errors.
All measured CSVs were subsequently parsed
and verified complete. Timed code is identical; the final binary's contract test
passed. Final binary SHA256:
`838B39DCA9BB303F700D587F0BA24F21E47F934DF5D937F7F646C69460C2D39E`.
The measured executable hash was not captured before that rebuild; source identity
and the exact include/close-only difference are recorded instead.

During preliminary concurrent checks, editor smoke timed out and one contract
run failed a generic handle-creation check. Diagnostics were improved to preserve
the Win32 error; five fresh-process repetitions and all 20 final sessions passed.
The initial handle failure was not reproduced and no root cause is asserted.
Isolated editor smoke then passed in 51.77 s. These preliminary timings were
discarded. Correctness evidence does not depend on latency thresholds in the probe.

Validation before the initial commit: wrapper build passed; repository-configured
clang-format and clang-tidy passed (MSVC-compatible C++20/SSE4.2 analysis settings,
one documented ownership-transfer suppression); all four required C++ guideline
chapter passes and finding rechecks cleared. Main-agent Enum/A/NR coverage found
no issue. Final focused file/search/GUI-retirement tests passed 6/6; isolated editor
smoke plus candidate passed 2/2; the final candidate binary passed again after the
include/CSV-close fixes. The full 69-test enabled suite is pending the other
owner's measurement-window release. No product visuals changed; screenshots and
drag/IME/multi-monitor manual checks are not applicable to this test-only change.
