# Completion, result paging and replacement indexes (#178)

The retained implementation consists of PR #206 plus the final mapped-page
lookup change. Results-page construction reuses read sessions and buffers;
fixed Unicode replacements reuse their encoded bytes. Mapped-page loading
now uses the tab registry's existing document-ID index, matching navigation
and the other asynchronous document consumers, instead of scanning every
open document. The snapshot-root check still rejects stale pages, and a
removed document has no registry entry. No extra registry or cache is added.

The registry is populated only after successful tab creation and erased before
document destruction (`EditorTabs::AddPage` / `RemovePage` in
`EditorDocument.h`). Lookup remains on the owner UI thread. This change removes
a linear scan per mapped page; it is not a measured end-to-end latency claim.

The keyword-prefix cache experiment was rejected: its 22 cold callback samples
had a median of 3.159 ms before versus 4.011 ms after, without stable warm-cache
benefit. The raw samples and original workload are retained in
`performance/p2-04/` and PR #206. The existing completion character/style cache
continues to invalidate on language identity and rules version. No
`SC_ORDER_PRESORTED` assumption is introduced, so case ordering and first-entry
deduplication remain unchanged. Document-derived completion keeps its existing
revision/option invalidation paths.

No direct-call styling conversion is adopted in this closeout. Existing
result styling uses its target editor HWND, and its subclass notification
regressions continue to exercise that path. This proposal was optional; there
is no measured gain here that warrants changing the message/subclass boundary.

PR #206 retains regex captures, stateful-code-page conversion, cancellation,
transactional snapshots and undo. It adds exact-output Unicode regressions for
UTF-8, UTF-16 LE/BE and GB18030. Its baseline/candidate measurements and their
limits are documented with that PR; completion-cache timings are not evidence
for replacement or paging throughput.

The final lookup passed the existing `large_file_integration` mapped paging
checks plus `file_search`, `hit_archive` and `file_replacement_integration`
(4/4 on a private Win32 desktop). Build, clang-format and clang-tidy checks
passed; clang-tidy used the generated compilation database with only MSVC PCH
arguments removed because Clang cannot read those PCH files. Full-suite and
required chapter-review results are recorded in the PR. The final full suite
passed 62/63 on a private desktop (392.50 seconds); only the DPI GDI-count
assertion failed there, and its native-desktop rerun passed (1.05 seconds).
Both editor smoke variants passed (48.71 and 40.88 seconds). All four required
C++ chapter groups found no introduced issue; Enum/A/NR had no changed contract.
