"""Alternate two Release long_line_layout_benchmark executables; retain every sample."""
import csv
from pathlib import Path
import subprocess
import sys


def run(executable):
    output = subprocess.run([str(executable), "--sample"], check=True,
                            capture_output=True, text=True).stdout
    rows = list(csv.DictReader(output.splitlines()))
    assert [int(row["bytes"]) for row in rows] == [128, 1 << 20, 8 << 20, 32 << 20]
    for row in rows:
        assert int(row["middle_x"]) > 0
        assert int(row["end_x"]) >= int(row["middle_x"])
    return rows


def main():
    baseline, optimized, destination = map(Path, sys.argv[1:])
    executables = {"baseline": baseline.resolve(), "optimized": optimized.resolve()}
    records = []
    for sample in range(-1, 15):
        order = ("baseline", "optimized") if sample % 2 else ("optimized", "baseline")
        pair = {variant: run(executables[variant]) for variant in order}
        assert [(r["middle_x"], r["end_x"]) for r in pair["baseline"]] == [
            (r["middle_x"], r["end_x"]) for r in pair["optimized"]]
        if sample >= 0:
            for variant in order:
                records.extend(dict(variant=variant, sample=sample, **row) for row in pair[variant])
    assert len(records) == 120
    destination.parent.mkdir(parents=True, exist_ok=True)
    with destination.open("w", newline="", encoding="utf-8") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)
    print(f"Wrote {len(records)} verified samples to {destination}")


if __name__ == "__main__":
    main()
