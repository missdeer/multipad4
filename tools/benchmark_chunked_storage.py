"""Alternate ordinary Scintilla storage executables and verify scenario checksums."""
import csv
from pathlib import Path
import subprocess
import sys


def main():
    baseline, optimized, destination = map(Path, sys.argv[1:])
    destination.mkdir(parents=True, exist_ok=True)
    executables = {"baseline": baseline.resolve(), "optimized": optimized.resolve()}
    expected = None
    for round_index, variant in enumerate(("baseline", "optimized", "optimized", "baseline")):
        result = subprocess.run([str(executables[variant]), "--storage-benchmark"],
                                capture_output=True, text=True, check=True)
        rows = list(csv.DictReader(result.stdout.splitlines()))
        checksum = [(r["bytes"], r["scenario"], r["round"], r["checksum"]) for r in rows]
        if expected is None:
            expected = checksum
        assert checksum == expected
        (destination / f"{variant}-{round_index}.csv").write_text(result.stdout, encoding="utf-8")
        (destination / f"{variant}-{round_index}-process.txt").write_text(result.stderr, encoding="utf-8")
    assert len(expected) == 432


if __name__ == "__main__":
    main()
