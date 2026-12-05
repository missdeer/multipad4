# LSP callback comparison raw samples

See ../../LSP_CALLBACK_COMPARISON.md for policy, configuration, interpretation,
validation and limits. `sessions/00`–`19` contain 20 independent AB/BA pairs;
`sessions/summary.csv` uses #220 statistics and is the only adoption summary.
All transport and real-DLL correctness assertions passed in every session.
`sessions/hashes.csv` identifies the original UI executable/DLL/mock-server/source
and fixtures. `sessions/transport-hashes.csv` identifies the corrected Transport
probe/source; other executable/DLL hashes remain unchanged. Only Transport was
recollected after adding the actual child-exit endpoint. `pre-exit-endpoint/`
retains all superseded Transport CSVs plus their old summary and manifest; these
are excluded from final statistics. The old destruction-only shutdown claim is
withdrawn; see the report for the corrected comparison.

`preliminary/00` is the runner sanity pair collected before the quiet window,
with other issue work active. It is preserved for audit and excluded from all
statistics. No builds, tests, analysis or competing timings ran during sessions.

Each backend directory preserves transport CSV/resource observations plus the
existing real-editor harness's editor CSV and plugin report. File/editor timing
rows are incidental harness output and are not LSP adoption metrics. Empty UI
stdout/stderr files indicate no redirected output, not absent measurements.
CPU/context-count and working-set limitations are explicit in the report.
