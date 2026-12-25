"""Compare prepared Release builds on this runner. Use the same flags except ISA and channel."""

import csv
import ctypes as c
from ctypes import wintypes as w
import hashlib
import io
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from smoke_package import smoke


class Memory(c.Structure):
    _fields_ = [("size", w.DWORD), ("faults", w.DWORD), ("peak", c.c_size_t), ("other", c.c_size_t * 7)]


def execute(program, argument, *args, env=None):
    with tempfile.TemporaryFile() as stream:
        with subprocess.Popen([program, argument, *args], stdout=stream, env=env) as proc:
            try:
                if proc.wait(timeout=180):
                    raise RuntimeError(f"Failure {proc.returncode}: {program} {argument}")
                memory = Memory()
                if not c.windll.psapi.GetProcessMemoryInfo(w.HANDLE(int(proc._handle)), c.byref(memory), c.sizeof(memory)):
                    raise c.WinError()
            finally:
                if proc.poll() is None:
                    proc.kill()
        stream.seek(0)
        return memory.peak, stream.read().decode("utf-8", errors="replace")


def measure(build, package, directory):
    ready = smoke(package)
    yield "startup", "package", 0, 1, ready * 1000, ""
    for exe, arg, count in (("simd_tests", "--benchmark-scans", 33),
                            ("literal_search_tests", "--storage-isa-benchmark", 12)):
        peak, result = execute(build / (exe + ".exe"), arg)
        scans = list(csv.reader(io.StringIO(result)))
        if len(scans) != count + 1:
            raise ValueError(f"Incomplete benchmark: {exe}")
        for layout, operation, size, iterations, value in scans[1:]:
            yield operation, layout, size, iterations, value, peak
    for layout, pattern in (("ascii", "    needle plain ASCII text\r\n"),
                            ("mixed", "    needle 中国 🌍 é text\r\n")):
        data = pattern.encode()
        size = 32 * 1024 * 1024
        data = data * (size // len(data)) + b"x" * (size % len(data))
        path = directory / (layout + ".txt")
        path.write_bytes(data)
        env = dict(os.environ, MULTIPAD4_LARGE_TEST_SOURCE=str(path), MULTIPAD4_LARGE_TEST_E2E="1",
                   MULTIPAD4_SETTINGS=str(directory / "settings.ini"))
        for exe, args, stage in (("fileio_tests", ("--benchmark-read-paired", path), "paired"),
                                 ("multipad4-tests", ("--large-file-test",), "e2e")):
            peak, result = execute(build / (exe + ".exe"), *args, env=env)
            rows = [line.split(",") for line in result.splitlines() if line.startswith(stage + ",")]
            if len(rows) != 10 or path.read_bytes() != data:
                raise ValueError(f"Failed benchmark: {result}")
            for _, variant, sample, *columns in rows:
                values = dict(column.split("=", 1) for column in columns)
                if int(values["delivered"]) != size or (stage == "e2e" and
                        (int(values["length"]) != size or int(values["lines"]) != data.count(b"\n") + 1)):
                    raise ValueError("Wrong length or line count")
                for metric in (("total", "eol", "insert") if stage == "e2e" else ("total",)):
                    yield f"{stage}_{variant}_{metric}", layout, size, 1, round(float(values[metric]) * 1000, 3), peak


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit("MeasureChannels.py OUTPUT.csv BUILD[=PACKAGE.zip] ...")
    variants = []
    for spec in sys.argv[2:]:
        folder, _, archive = spec.partition("=")
        source = Path(folder).resolve()
        package = Path(archive) if archive else source / "package.zip"
        for item in [package] + [source / (name + ".exe") for name in
                                  ("multipad4", "multipad4-tests", "simd_tests", "fileio_tests", "literal_search_tests")]:
            print(item, item.stat().st_size, hashlib.sha256(item.read_bytes()).hexdigest(), flush=True)
        variants.append((folder, source, package))
    with open(sys.argv[1], "x", newline="") as out, tempfile.TemporaryDirectory() as scratch:
        writer = csv.writer(out)
        writer.writerow(("round", "order", "build", "operation", "layout", "bytes", "iterations", "us", "peak_ws"))
        for sample in range(6):
            order = variants[sample // 2:] + variants[:sample // 2]
            if sample % 2:
                order.reverse()
            for index, (label, build, package) in enumerate(order):
                print(time.ctime(), sample, label, flush=True)
                for row in measure(build, package, Path(scratch)):
                    writer.writerow((sample, index, label, *row))
                out.flush()
