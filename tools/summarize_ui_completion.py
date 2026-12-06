"""Summarize complete paired UI completion sessions using only the Python standard library."""
import csv
import random
import statistics
import sys
from collections import defaultdict
from pathlib import Path


def interval(values):
    rng = random.Random(225)
    samples = sorted(statistics.median(rng.choices(values, k=len(values))) for _ in range(5000))
    return samples[125], samples[4874]


def summarize(folder):
    sessions = defaultdict(dict)
    metrics = ("ready_apply_ms", "timers", "notifications", "ui_cpu_ms", "input_paint_ms")
    paths = sorted(folder.glob("*/results.csv"))
    if len(paths) != 20:
        raise ValueError("Expected 20 independent process sessions")
    for path in paths:
        with path.open(newline="") as stream:
            rows = list(csv.DictReader(stream))
        if len(rows) != 80:
            raise ValueError(f"Incomplete session: {path}")
        grouped = defaultdict(list)
        for row in rows:
            grouped[row["workload"], row["mode"]].append(row)
        if set(grouped) != {(w, m) for w in ("fast_view", "autosave") for m in ("timer", "callback")}:
            raise ValueError(f"Missing comparison: {path}")
        for (workload, mode), group in grouped.items():
            if sorted(int(row["run"]) for row in group) != list(range(20)):
                raise ValueError(f"Missing runs: {path}")
            for metric in metrics:
                # Average CPU to reduce quantization from GetThreadTimes accounting ticks.
                aggregate = statistics.mean if metric == "ui_cpu_ms" else statistics.median
                sessions[workload, metric].setdefault(mode, []).append(aggregate(float(r[metric]) for r in group))
    with (folder.parent / "summary.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("workload", "metric", "timer", "callback", "paired_delta", "ci_low", "ci_high"))
        for (workload, metric), modes in sorted(sessions.items()):
            baseline, candidate = modes["timer"], modes["callback"]
            deltas = [b - a for a, b in zip(baseline, candidate)]
            writer.writerow((workload, metric, statistics.median(baseline), statistics.median(candidate),
                             statistics.median(deltas), *interval(deltas)))


if __name__ == "__main__":
    assert interval([2.0] * 20) == (2.0, 2.0)
    summarize(Path(sys.argv[1]))
