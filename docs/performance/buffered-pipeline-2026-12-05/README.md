# #223 buffered pipeline samples

Final inputs: directories `0`, `20`, `320` only, each with 20 sessions and modes
`0=A`, `1=D`, `2=B`. Each mode contains four file and four editor measurements.
`control` contains the normal MainFrame::Open small/ordinary path. Warmups are not
printed. CSVs are independent-session samples, not pooled timing tails.

`source-0-20-320.txt` and `executable-hashes-0-20-320.csv` identify the successful
small/ordinary phase (75d0973); its originally attempted large phase stopped and is
in `pre-pump-large`. `source-320.txt` / `executable-hashes-320.csv` identify the final
large phase (a271782). `executable-hashes.csv` is its matching end-of-run identity.
`hashes-*.csv` gives exact fixture bytes and SHA256; fixtures are regenerated.

`pre-visibility`, `preliminary-large`, `pre-pump-large` are audit-only and excluded.
Some audit files are incomplete/failed. See their stderr and first-phase identity
note; no binary hash is invented for an interrupted initial run.

See ../../BUFFERED_PIPELINE_EXPERIMENT.md for methods, command lines, results and
limits. summary.csv uses the existing #220 bootstrap/MAD rules; comparisons.csv
omits quantized CPU, logical I/O counts and sample counts from percentage gates.
