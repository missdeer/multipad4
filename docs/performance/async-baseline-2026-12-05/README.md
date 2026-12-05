# Reproducible asynchronous baseline samples

Source baseline: 18c71ccdc9de1c1f93a622d7323df8f470127f90. Candidate/source contracts,
workloads, configuration, interpretation and limits: ../../ASYNC_BASELINE.md.

`sessions/00` through `19` contain 20 independent process sessions per workload.
`summary.csv` contains 195 metrics, median/range/MAD, bootstrap median CI, and
baseline bands frozen before any B/C experiment. Correctness assertions passed.

Provenance is explicit:

* `sessions/initial-hashes.csv` identifies the executables used for retained
  Transport, search, real editor, and real plugin samples. Data hashes also match.
* `sessions/hashes.csv` identifies the reviewed executable used to recollect all
  file and file-cancellation samples after correcting CPU boundaries and guarding
  already-complete cancellation. These two CSV/resource pairs in every session
  were refreshed; their older versions remain in `pre-review-file-metrics/` and
  are excluded from summary. No sample reports already-complete in this run.
* `sessions/final-executable-hashes.csv` identifies final delivery binaries after
  Unicode argv parsing was changed from wmain to the repository's existing
  main/CommandLineToArgvW/LocalFree pattern. This pre-measurement parsing change
  does not alter any measured operation. A Unicode-path runtime check passed.
* Retained earlier workloads share the same successful execution and timing
  paths; later fixes guard allocation failures, Unicode parsing, or affect only
  the recollected workloads. No production scheduling/I/O policy changed.

`preliminary/` contains the earlier, explicitly incomplete exploration, including
samples that overlapped analysis; none contributes to summary or task decisions.
All controlled collection ran without concurrent builds, tests, reviews, or tidy.
Logs and sampled source/binary identities distinguish changes made after sampling;
no claim of byte-identical rebuilds or B/C candidate performance is made.

Each `.resources.csv` file is a companion workload-level observation. It includes
setup and internal observer work; phase wall/UI timings exclude counter queries.
CPU and context-count limitations are detailed in ASYNC_BASELINE.md. -1 context
values mean uncollected per-phase, not zero. The summary excludes these sentinels.
The deterministic LSP fixtures have no grandchildren. Memory peaks are sampled;
queue/active-worker maxima are exact test-hook observations, not memory bounds.

Validation: final expanded application CTest 65/65 passed in 331.19s. Final wrapper
build passed after a transient file-in-use post-link copy was retried. clang-format,
clang-tidy (MSVC compile DB; UI PCH disabled for analysis), and all four required
C++ Core Guidelines chapter passes/rechecks completed with no unresolved findings.
C++ review fixes are reflected in final source; only affected metrics were rerun.
No numerical timing thresholds were added to CTest. MinGW was not compiled locally.

Cold-cache/SMB unavailable. WPR failed 0xc5585011 with a medium-integrity token lacking
SeSystemProfilePrivilege; no security policy changed. API phase timers + PDH are
used, with no hard/soft fault split or physical I/O/wait-stack claims.

GitHub review follow-up: `sessions/search-hashes.csv` identifies the executable
used for all 20 refreshed search/control-cancellation samples after moving the
search wall endpoint before sampler shutdown and resource census. The superseded
search/resource CSVs are kept in `pre-review-search-metrics/` and excluded from
summary. Final source/executable manifests reflect this timer-only fix. Affected
five CTests, format/tidy, and all four C++ chapter rechecks passed again; no other
workloads were recollected or changed by the fix.
