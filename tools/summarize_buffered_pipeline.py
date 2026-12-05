"""Summarize matched independent #223 sessions using #220's frozen rules."""
import csv
from collections import defaultdict
from pathlib import Path
import sys
from summarize_async_baseline import summarize


def main(root):
    metrics = defaultdict(list)
    for size in (0, 20, 320):
        sessions = sorted(p for p in (root / str(size)).iterdir() if p.is_dir())
        assert len(sessions) >= 20, "Need at least 20 independent sessions."
        for session in sessions:
            for mode in ("0", "1", "2", "control"):
                if mode == "control" and size == 320:
                    continue
                for source in ("files", "editor"):
                    if mode == "control" and source == "files":
                        continue
                    with (session / mode / (source + ".csv")).open() as stream:
                        rows = list(csv.DictReader(stream))
                    assert len(rows) == 4 and {r["kind"] for r in rows} == {"0", "1", "2", "3"}
                    for row in rows:
                        assert row["run"] == "0"
                        for field, value in row.items():
                            if field not in ("mode", "kind", "run"):
                                metrics[(size, mode, source, row["kind"], field)].append(float(value))
    stats = {key: summarize(values) for key, values in metrics.items()}
    with (root / "summary.csv").open("w", newline="") as output:
        writer = csv.writer(output)
        writer.writerow(["MiB", "mode", "source", "kind", "metric", "sessions", "median", "min", "max", "mad", "ci95_low", "ci95_high", "baseline_lower", "baseline_upper"])
        for key, values in sorted(stats.items()):
            writer.writerow([*key, *values])
    with (root / "comparisons.csv").open("w", newline="") as output:
        writer = csv.writer(output)
        writer.writerow(["MiB", "mode", "source", "kind", "metric", "A_median", "candidate_median", "relative_effect", "required_effect", "target_met", "regression"])
        for (size, mode, source, kind, metric), candidate in sorted(stats.items()):
            if mode not in ("1", "2") or "cpu" in metric or metric in ("memory_samples", "bytes", "lines", "source_bytes", "logical_read_bytes", "logical_read_ops", "threads_tree", "context_switches_observed", "faults"):
                continue
            baseline = stats[(size, "0", source, kind, metric)]
            if baseline[1] <= 0:
                continue
            effect = 1 - candidate[1] / baseline[1]
            required = max(.05, 3 * 1.4826 * baseline[4] / baseline[1])
            writer.writerow([size, mode, source, kind, metric, baseline[1], candidate[1], effect, required,
                             candidate[6] < baseline[5] and effect >= required, candidate[5] > baseline[8]])
    print(f"Summarized {len(stats)} matched metrics.")


if __name__ == "__main__":
    main(Path(sys.argv[1]))
