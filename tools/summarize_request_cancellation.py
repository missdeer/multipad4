"""Summarize fresh-process sessions; omit run 0, preserve session-level variance."""
import csv
import math
from pathlib import Path
import random
import statistics
import sys


def summarize(values):
    median = statistics.median(values)
    mad = statistics.median(abs(value - median) for value in values)
    rng = random.Random(224)
    bootstrap = sorted(statistics.median(rng.choices(values, k=len(values))) for _ in range(2000))
    return [median, min(values), max(values), mad, bootstrap[49], bootstrap[1949],
            min(min(values), median - 3 * 1.4826 * mad),
            max(max(values), median + 3 * 1.4826 * mad)]


def main(root):
    assert summarize([1.0] * 20) == [1.0] * 3 + [0.0] + [1.0] * 4
    sessions = sorted(root.glob("session-*"))
    if len(sessions) != 20:
        raise ValueError("Expected exactly 20 complete independent sessions")
    values = {}
    for session in sessions:
        for name in ("cancel.csv", "reads.csv"):
            with (session / name).open(newline="", encoding="utf-8") as source:
                rows = list(csv.DictReader(source))
            for variant in ("synchronous", "request"):
                subset = [row for row in rows if row["variant"] == variant]
                if sorted(int(row["run"]) for row in subset) != list(range(21)):
                    raise ValueError(f"Incomplete session: {session}/{name}/{variant}")
                for metric in rows[0]:
                    if metric in ("variant", "run"):
                        continue
                    samples = [float(row[metric]) for row in subset if int(row["run"]) != 0]
                    if any(not math.isfinite(value) or value < 0 for value in samples):
                        raise ValueError(f"Invalid sample: {session}/{metric}")
                    values.setdefault((metric, variant), []).append(statistics.median(samples))
    with (root / "summary.csv").open("w", newline="", encoding="utf-8") as target:
        output = csv.writer(target)
        output.writerow(["metric", "variant", "median", "min", "max", "mad", "median_ci_low",
                         "median_ci_high", "baseline_band_low", "baseline_band_high"])
        for (metric, variant), samples in sorted(values.items()):
            output.writerow([metric, variant, *summarize(samples)])


if __name__ == "__main__":
    main(Path(sys.argv[1]))
