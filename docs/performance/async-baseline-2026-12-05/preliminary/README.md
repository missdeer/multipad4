# Preserved preliminary samples

These are incomplete baseline probe samples, not a cleared acceptance gate or
performance comparison. Source baseline 18c71ccdc9de1c1f93a622d7323df8f470127f90;
candidate is the uncommitted issue-220-baseline worktree. See ../../ASYNC_BASELINE.md
for reproduction, configuration, workload definitions and every missing metric.
Executable and fixture SHA-256/lengths are in hashes.csv. Datasets are generated
by tests/AsyncBaselineBenchmark.cpp, not reused from the primary workspace.

The final LSP run completed 1/3/8 configurations with event/message waiting and
all response-count/identity assertions. The file and search probes passed their
assertions. File/search preliminary collection overlapped static analysis;
exclude them from any regression threshold or performance comparison and rerun
under controlled load before interpreting their elapsed times. LSP collection
ran after its build; all timings remain machine-specific and statistically
insufficient for candidate acceptance. No tail quantiles are reported.

Validation: original baseline wrapper build completed; latest candidate wrapper
build completed (underlying log inspected for failure despite wrapper exit 0).
Focused CTest passed 5/5: fileio_roundtrip, file_search, search_retirement,
thread_pool, lsp_protocol_transport. Full CTest was interrupted at 37/65 after
first 36 passed, to stop overlap with measurement activity. It did not finish.

clang-format ran on the new probe and changed FileSearch range. clang-tidy ran
against generated MSVC compile settings for probe and FileSearch including test
hooks; final probe tidy has no diagnostics. Four-pass cpp-core-guidelines-review
has NOT run. No commit or PR exists and no C++ pre-commit gate is claimed passed.
No changes were pushed or merged. Worktree retained intentionally.

External blocker: WPR GeneralProfile enable fails 0xc5585011, profiling policy
unavailable. Live-thread WMI raw context-switch counter access was confirmed but
cannot replace kernel open/read/enumeration/page-fault attribution. SMB and
controlled cold-cache runs unavailable. Additional unimplemented acceptance
metrics are explicitly enumerated in ASYNC_BASELINE.md, not attributed to WPR.
