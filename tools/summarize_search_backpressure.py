"""Summarize the alternating, independent-process search backpressure samples."""
import csv
import random
import statistics
import sys
from pathlib import Path

rows = list(csv.DictReader(Path(sys.argv[1]).open(newline="", encoding="utf-8-sig")))
group_key = "mode" if "mode" in rows[0] else "workload"
metrics = [key for key in rows[0] if key not in {"variant", "session", "mode", "workload", "run"}]
randomizer = random.Random(226)
with Path(sys.argv[2]).open("w", newline="", encoding="utf-8") as output:
    writer = csv.writer(output)
    writer.writerow(["variant", "mode", "metric", "n", "median", "min", "max", "mad", "median_ci_low", "median_ci_high"])
    for mode in sorted({row[group_key] for row in rows}):
        for variant in ("blocking", "deferred"):
            group = [row for row in rows if row[group_key] == mode and row["variant"] == variant]
            sessions = sorted({row["session"] for row in group})
            assert len(sessions) >= 20
            for metric in metrics:
                values = [statistics.median(float(row[metric]) for row in group if row["session"] == session)
                          for session in sessions]
                median = statistics.median(values)
                mad = statistics.median(abs(value - median) for value in values)
                bootstrap = sorted(statistics.median(randomizer.choices(values, k=len(values))) for _ in range(2000))
                writer.writerow([variant, mode, metric, len(values), median, min(values), max(values), mad,
                                 bootstrap[49], bootstrap[1949]])
