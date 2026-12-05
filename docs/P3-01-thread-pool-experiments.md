# P3-01: retain the current thread pool

Issue #179 is an experiment, not a requirement to replace a working scheduler.
The tested alternatives do not demonstrate a stable application-level win.
Keep `ThreadPool.h`, cancellation, the eight-worker ceiling, and the separate
background queue unchanged. No production or test C++ changes are delivered.

## Scope and identities

Consumers are UTF-8 validation in `FileIO.cpp`, parallel search batches in
`LazySearch.cpp`, and cancellation tests in `SearchWorkTests.cpp`. The proposed
change replaced per-job `Task<void>` state/function allocation with a fixed
vector of typed jobs, while retaining separate Windows work objects. It drained
all submitted work on creation failure and exceptions, ran nested compute work
inline, and closed each joined handle before exception propagation.

Baseline source: `073433dc6b7216b07c65169071d785b790ff32a0`.
Final candidate base: `be395027509bc7cecf5ab287b7614c503578661b`, plus
[candidate.patch](performance/p3-01/candidate.patch). These commits have identical
`FileIO.cpp`, `ThreadPool.h`, `FileIOTests.cpp`, and `ThreadPoolTests.cpp`.
The baseline benchmark uses the same added benchmark loop with the original
[header](performance/p3-01/baseline-header.txt).

Windows 11 10.0.26300 x64, Intel Core i9-12900HK (20 logical processors),
34,107,224,064 bytes RAM, MSVC 19.44.35228, RelWithDebInfo `/O2 /Ob1 /MD /Zi`,
C++20, SSE4.2. No ISA or distribution setting changed.

Measured executable SHA-256, baseline / final candidate:

| Executable | Baseline | Candidate |
|---|---|---|
| thread_pool_tests | `1bbe8f31aab17ade078d4591b09d5181425e11653520427140f1cef2cb942c14` | `9782a78d7616ab433475a6bf58d2da8105ad44e37a5231fef963cbdd8627e5fb` |
| fileio_tests | `f268767d8d364b011458ec7eab8f76920e69ddee70d3c3ac977971a2791dc0f9a` | `bc27e14111365fd5102a5d4a573297c8732e4bb8e40df5d6f1469f5059048917` |

## Final comparison

The [runner](performance/p3-01/runner.txt) ran six fresh processes in B/C/C/B/B/C
order for each workload, after all other local builds and tests stopped.
Each dispatch sample averages 100 joins; each compute sample averages ten joins
whose jobs each execute 32,768 dependent integer operations. The first sample
in each process/job-count group is excluded. All checksums agree.

ReadChunks reads the complete 117,440,512-byte UTF-8 corpus, SHA-256
`31c73f974c714f333812a292f17167829652b57e211b05e663d4d9c24dc027d2`.
It tests mapped and buffered backends with 1/2/4/8 validation workers. Unicode,
combining characters, CRLF, and supplementary-plane characters are included.
Every process exited zero and the corpus hash was unchanged. Cache state is warm
or uncontrolled; these are not cold-storage results.

| Workload | Baseline median / p95 | Candidate median / p95 |
|---|---:|---:|
| Dispatch, 4 jobs (us) | 12.779 / 18.969 | 13.160 / 16.996 |
| Dispatch, 8 jobs (us) | 14.213 / 20.717 | 12.805 / 22.091 |
| Dispatch, 64 jobs (us) | 36.778 / 47.304 | 28.690 / 40.954 |
| Compute, 8 jobs (us) | 94.305 / 140.800 | 123.080 / 153.630 |
| ReadChunks mapped, 8 workers (ms) | 25.355 / 31.601 | 25.372 / 35.487 |
| ReadChunks buffered, 8 workers (ms) | 31.071 / 35.079 | 31.936 / 43.806 |

Dispatch64 improves, but compute8 regresses and complete reads show no stable
gain. In particular, the application uses at most eight workers for validation;
the fastest microbenchmark is not representative of that path. Process peak
working/private memory samples are in [process.csv](performance/p3-01/process.csv);
read working sets remain about 140 MB with both versions. These 5ms process
samples do not establish exact allocator peaks.

All raw per-process samples and [summary.csv](performance/p3-01/summary.csv) are
retained. Earlier [contiguous-job samples](performance/p3-01/earlier-contiguous/)
showed better dispatch and mixed reads under different machine load; the final
comparison does not reproduce a reliable overall gain.

To reproduce, apply the candidate patch to its base in an isolated worktree and
build with the repository wrappers. Copy the two benchmark executables to an
ignored candidate directory; replace only the header with baseline-header.txt,
rebuild the same targets, and copy them to `tmp/baseline/`. Rebuild the candidate
last so the runner finds it in `cmake-msvc-build/`. Save runner.txt as
`tmp/paired-final.py` and run it with Python and the existing psutil module.
The runner creates and hashes the corpus, asserts every process exit code and
final corpus hash, and records timing/memory samples. Dispatch checksums must
also match across variants before accepting a summary.

## Other candidates and boundaries

One shared Windows work object per batch was rejected: eight-worker mapped reads
regressed from 51.513 to 55.282ms in the earlier paired run. The
[shared-work samples](performance/p3-01/shared-work/) and experimental
[20-cap header](performance/p3-01/shared-work-cap20-header.txt) are retained.
Raising the cap to 20 improved the synthetic 64-job compute case but did not
justify changing the application ceiling. Earlier readings were contended and
must not be compared directly with the final timings above.

Caller participation was not adopted: UI callers already synchronously join;
moving more compute onto them needs its own interaction evidence. Background
process/pipe tasks retain their separate queue. Existing `search_retirement`
tests cover blocked pipe cancellation inside nested ParallelFor, cancellation
before entry, resource retirement, and shutdown admission. Per-task event/I/O
redesign, production UI heartbeat tails, cold-cache storage, additional CPUs,
and a broad granularity matrix were not measured. None is claimed implemented
or universally slower. Reopen with a measured production hotspot and a proposed
candidate that can improve it without worsening interaction or cancellation.

## Validation

The final experimental candidate completed the MSVC wrapper build, clang-format,
clang-tidy across the test and FileIO/LazySearch header instantiations, and all
four required C++ Core Guidelines chapter groups with no findings. Enum/A/NR
were also checked. Final targeted CTest passed 4/4: thread_pool,
search_retirement, file_search, lazy_document. New experimental checks included
zero/single jobs, exactly-once callbacks, first exception propagation, initial
and partial submission failure draining, nested compute, and background queue
independence. These changes were then reverted, because the performance gate
failed. Full-suite validation of the retained baseline is recorded in the PR;
the candidate is not described as having passed the full suite.

After reverting the candidate and fast-forwarding to the INI fix at
`857296503f5a2c3b8cf4f203b230ea8d995d02a1`, the retained baseline rebuilt
successfully. Its full private-desktop CTest completed 62/63 in 364.18s;
`dpi_fonts` failed its GDI-count assertion at line 80. The unchanged test passed
on the native desktop in 2.01s. Both complete editor smoke variants passed
(editor_integration 56.89s). This split result is not a clean 63/63 suite run;
no assertions or timeouts were relaxed. The source change delivered here is
documentation/evidence only.
