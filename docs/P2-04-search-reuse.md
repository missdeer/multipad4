# P2-04: search paging and fixed replacement reuse

This is a partial delivery for #178. Completion prefix indexing and broader
document-identity/style-path work remain open.

The delivered changes reuse a `ReadSession` for one disk-result page, reserve
the page's match vectors and appended text buffer, and encode a fixed Unicode
replacement once after the first match. Captures and legacy/stateful code pages
retain per-match conversion. A zero-match operation still does not validate the
replacement. Snapshot ownership, cancellation, native offsets, selection mapping,
transaction rollback, and undo behavior retain their existing paths.

The added mapped-editor regression replaces three occurrences with Chinese and a
supplementary-plane character in UTF-8, both UTF-16 byte orders, and GB18030, and
checks exact output and undo.

## Rejected completion experiment

Baseline: `073433dc6b7216b07c65169071d785b790ff32a0`, MSVC 19.44.35228,
RelWithDebInfo `/O2 /Ob1`, SSE4.2; Intel i9-12900HK, 20 logical processors,
34,107,224,064 bytes RAM. The candidate stably sorted cached keyword lists using
case-folded comparison and located the prefix using `lower_bound`.
The measured executable SHA-256 values were
`390d61517bf9ee7fe0788c3b64b4e74e67eb8f42b0b955ea631eda3dfc1bcae4`
(baseline) and
`15e18532f1bbaedc4986aa22aa6067e9e5557d04bd787f412175b620658d365b`
(withdrawn candidate).

Two baseline/candidate process pairs alternated on an isolated Win32 desktop,
with other builds and heavy tests paused. Each process ran the existing
`MULTIPAD4_COMPLETION_BENCHMARK` and `MULTIPAD4_RESULTS_BENCHMARK` workloads.
The filesystem cache was uncontrolled and warm; "cold" below means an empty
keyword cache, not a cold filesystem. Both variants passed the benchmark's
candidate, style, notification, and UI-state assertions.

| Completion callback, 22 samples | Baseline median / P95 (ms) | Rejected candidate median / P95 (ms) |
| --- | ---: | ---: |
| Reparse keyword cache | 3.159 / 3.965 | 4.011 / 7.249 |
| Reuse keyword cache | 2.442 / 4.446 | 2.602 / 7.394 |
| Deferred completion | 201.692 / 237.028 | 210.235 / 244.347 |

The sorting candidate did not demonstrate a net benefit and was withdrawn,
including its completion-test and generated-inventory changes. Raw samples are
in `performance/p2-04/`; they describe the rejected combined experiment, not a
speed claim for the delivered paging/replacement changes. The latter eliminate
specific repeated allocations, session construction, and conversions; a separate
end-to-end speedup for those paths has not been established by these samples.

Real mouse input on the interactive desktop caused existing completion tests to
fail at the queue/paint assertions. The unmodified baseline and candidate both
passed `ordinary_search_storage` on a private desktop created with
`CreateDesktopW`/`CreateProcessW`, without switching the user's input desktop.
No production behavior or existing test assertion was relaxed.

Formatting, clang-tidy (derived MSVC compilation database with binary PCH flags
removed), and four distinct C++ Core Guidelines chapter reviews passed for the
delivered C++ changes. Full CTest and CI results are recorded in the PR.

No manual IME, drag, or multi-monitor DPI session was performed. No UI appearance
change is intended.
