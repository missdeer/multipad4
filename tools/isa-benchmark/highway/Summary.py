"""Validate completeness and summarize raw per-kernel and whole-build measurements."""
from collections import defaultdict
import csv
from math import ceil, isfinite
from pathlib import Path
from statistics import median
import sys


def read(folder, name):
    with (folder / (name + ".csv")).open(encoding="utf-8") as stream:
        yield from csv.DictReader(stream)


def summarize(folder):
    groups = defaultdict(lambda: ([], []))

    def add(group, row, name, case, value):
        if not isfinite(value) or value <= 0:
            raise ValueError(f"Invalid {group} timing: {row}")
        groups[group, row["compiler"], name, case][int(row["hwy"])].append(value)

    for compiler in ("clang-cl", "oneapi"):
        for row in read(folder, compiler):
            row["compiler"] = compiler
            add("scan", row, row["name"], row["size"], float(row["ns"]))
        for row in read(folder, compiler + "-layout"):
            row["compiler"] = compiler
            add("layout", row, row["operation"], row["size"], float(row["ns"]))
    for row in read(folder, "storage"):
        add("storage", row, row["operation"], row["layout"], float(row["us"]) * 1000)
    for row in read(folder, "reads"):
        for stage in ("total_ms", "validate_ms", "eol_ms", "insert_ms"):
            add("reads", row, row["kernel"] + "_" + stage, row["layout"], float(row[stage]) * 1e6)

    with (folder / "summary.csv").open("w", newline="") as out:
        writer = csv.writer(out)
        writer.writerow("group,compiler,operation,case,n,original_ns,highway_ns,original_p95_ns,highway_p95_ns,original_GiBs,highway_GiBs,highway_wins".split(","))
        for (group, compiler, name, case), (a, b) in groups.items():
            count = {"scan": 11, "layout": 11, "storage": 24, "reads": 30}[group]
            if name == "dispatch":
                if a or len(b) != 1:
                    raise ValueError("Expected one first dispatch sample")
                writer.writerow((group, compiler, name, case, 1, "", b[0], "", "", "", "", ""))
                continue
            if len(a) != count or len(b) != count:
                raise ValueError(f"Incomplete pair: {compiler} {name} {case}")
            rates = ["", ""]
            if group == "scan" and name in ("ascii", "utf8", "plain", "chars", "metrics", "indent", "units", "utf16",
                                             "eol", "index", "fold", "words", "position_ascii", "candidate", "link"):
                rates = [int(case) * 1e9 / 2**30 / median(values) for values in (a, b)]
            writer.writerow((group, compiler, name, case, count, median(a), median(b),
                             p95(a), p95(b), *rates, sum(new < old for old, new in zip(a, b))))
    for compiler in ("clang-cl", "oneapi"):
        for group, expected in (("scan", 243), ("layout", 19), ("storage", 12), ("reads", 40)):
            if sum(key[:2] == (group, compiler) for key in groups) != expected:
                raise ValueError(f"Incomplete {group} inventory for {compiler}")

    results = defaultdict(list)
    rows = list(read(folder, "channels"))
    if len(rows) != 3024:
        raise ValueError("Expected six full rounds over four editor packages")
    for row in rows:
        build = Path(row["build"]).name
        results[build, row["operation"], row["layout"], row["bytes"]].append(float(row["us"]))
    with (folder / "channel-summary.csv").open("w", newline="") as out:
        writer = csv.writer(out)
        writer.writerow("build,operation,layout,bytes,n,median_us,p95_us".split(","))
        for key, values in results.items():
            writer.writerow((*key, len(values), median(values), p95(values)))


def p95(values):
    return sorted(values)[ceil(0.95 * len(values)) - 1]


if __name__ == "__main__":
    summarize(Path(sys.argv[1]))
