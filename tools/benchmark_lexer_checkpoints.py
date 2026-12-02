"""Run isolated Windows lexer benchmarks in ABBA order, retaining raw samples."""
import csv
import ctypes
from ctypes import wintypes
from pathlib import Path
import subprocess
import sys


class ProcessMemory(ctypes.Structure):
    _fields_ = [("size", wintypes.DWORD), ("faults", wintypes.DWORD)] + [
        (name, ctypes.c_size_t) for name in (
            "peak_working_set", "working_set", "peak_paged", "paged",
            "peak_nonpaged", "nonpaged", "pagefile", "peak_private")]


def run(executable, destination):
    with destination.open("w", encoding="utf-8", newline="") as output:
        process = subprocess.Popen([str(executable), "--checkpoint-benchmark"], stdout=output,
                                   stderr=subprocess.PIPE, text=True)
        _, diagnostics = process.communicate()
    assert process.returncode == 0, diagnostics
    handle = wintypes.HANDLE(int(process._handle))
    times = [ctypes.c_ulonglong() for _ in range(4)]
    assert ctypes.windll.kernel32.GetProcessTimes(handle, *(ctypes.byref(t) for t in times))
    memory = ProcessMemory()
    memory.size = ctypes.sizeof(memory)
    assert ctypes.windll.psapi.GetProcessMemoryInfo(handle, ctypes.byref(memory), memory.size)
    rows = list(csv.DictReader(destination.open(encoding="utf-8")))
    assert len(rows) == 180 and all(float(row["microseconds"]) >= 0 for row in rows)
    return {"cpu_seconds": (times[2].value + times[3].value) / 10000000,
            "peak_private_bytes": memory.peak_private, "peak_working_set_bytes": memory.peak_working_set}


def main():
    baseline, optimized, destination = map(Path, sys.argv[1:])
    executables = {"baseline": baseline.resolve(), "optimized": optimized.resolve()}
    destination.mkdir(parents=True, exist_ok=True)
    records = []
    for round_index, variant in enumerate(("baseline", "optimized", "optimized", "baseline")):
        counters = run(executables[variant], destination / f"{variant}-{round_index}.csv")
        records.append(dict(variant=variant, round=round_index, **counters))
    with (destination / "process.csv").open("w", encoding="utf-8", newline="") as output:
        writer = csv.DictWriter(output, fieldnames=list(records[0]))
        writer.writeheader()
        writer.writerows(records)


if __name__ == "__main__":
    main()
