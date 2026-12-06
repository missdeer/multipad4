# Search backpressure evidence

See [the experiment report](../../SEARCH_BACKPRESSURE_EXPERIMENT.md) for the
candidate, methods, definitions, statistical rule, decision and limitations.

- `samples.csv`: 240 independent standalone process measurements.
- `summary.csv`: standalone session medians, observed ranges, MAD and seeded bootstrap CIs.
- `ui-samples.csv`: 920 rows from 40 independent real application processes.
- `ui-summary.csv`: bootstrap CIs over twenty per-process medians per variant.
- `identities.csv`: measured source/generated fixture and executable SHA-256 identities.
- `corpus.csv`: all 140 standalone input files, sizes and SHA-256.

Sanity runs are excluded. Baseline Git revision is
`6f3bd725945121c304281219537735b4baccfec8`; candidate source is preserved in the
same commit as this evidence and exact patch. UI corpora are generated and
removed by the unchanged generator in `tests/FileSearchWakeupTests.h` (only its
measurement endpoints were extended); source identity records the generator.
The generated task clone avoids altering the linked production SearchTask ABI.
