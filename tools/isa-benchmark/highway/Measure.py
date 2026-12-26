"""Gather paired storage and editor timings from the same Release settings."""
import csv
import os
from pathlib import Path
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / "tools/isa-benchmark"))
from MeasureChannels import execute


def storage(writer, compiler, before, after):
    for sample in range(24):
        for slot in range(2):
            hwy = (slot + sample) % 2
            folder = after if hwy else before
            _, output = execute(folder / "literal_search_tests.exe", "--storage-isa-benchmark")
            rows = list(csv.reader(output.splitlines()))[1:]
            if len(rows) != 12:
                raise ValueError(output)
            if not hwy:
                _, output = execute(after / "brace-original.exe", "--storage-isa-benchmark")
                original = list(csv.reader(output.splitlines()))[1:]
                if [row[:-1] for row in original] != [row[:-1] for row in rows]:
                    raise ValueError(output)
                rows = [old if old[1].startswith("brace_") else row for old, row in zip(original, rows)]
            for layout, name, size, iterations, value in rows:
                writer.writerow((compiler, sample, slot, hwy, layout, name, size, iterations, value))


def reads(writer, compiler, after, tmp, dedicated=None):
    path = tmp / "sample.txt"
    size = 32 * 1024 * 1024
    for layout, pattern in (("ascii", "    needle plain ASCII text\r\n"), ("mixed", "    needle 中国 🌍 é text\r\n")):
        body = pattern.encode()
        data = body * (size // len(body)) + b"x" * (size % len(body))
        path.write_bytes(data)
        env = dict(os.environ, MULTIPAD4_LARGE_TEST_SOURCE=str(path), MULTIPAD4_LARGE_TEST_E2E="1",
                   MULTIPAD4_SETTINGS=str(tmp / "settings.ini"))
        kernels = ("eol", "utf8", "ascii", "indent", "utf16")
        if dedicated:
            kernels = ("ascii",) if layout == "ascii" else ("package",)
        for kernel in kernels:
            for sample in range(16 if dedicated else 6):
                for slot in range(2):
                    hwy = (slot + sample) % 2
                    if kernel == "package":
                        program = (dedicated if hwy else after) / "multipad4-tests.exe"
                    else:
                        env["MULTIPAD4_ORIGINAL_SCAN"] = "" if hwy else kernel
                        program = after / "reader.exe"
                    _, output = execute(program, "--large-file-test", env=env)
                    rows = [line.split(",") for line in output.splitlines() if line.startswith("e2e,optimized,")]
                    if [row[2] for row in rows] != list("01234") or path.read_bytes() != data:
                        raise ValueError(output)
                    for _, _, index, *metrics in rows:
                        row = dict(field.split("=") for field in metrics)
                        if (int(row["delivered"]) != size or int(row["length"]) != size
                                or int(row["lines"]) != data.count(b"\n") + 1):
                            raise ValueError(row)
                        writer.writerow((compiler, sample, slot, hwy, layout, kernel, index, row["total"],
                                         row["validate"], row["eol"], row["insert"]))


if __name__ == "__main__":
    output, baseline = map(Path, sys.argv[1:3])
    output.mkdir(parents=True, exist_ok=False)
    with (output / "storage.csv").open("w", newline="") as storage_file, (
            output / "reads.csv").open("w", newline="") as read_file:
        op, read = csv.writer(storage_file), csv.writer(read_file)
        op.writerow("compiler,round,slot,hwy,layout,operation,bytes,iterations,us".split(","))
        read.writerow("compiler,round,slot,hwy,layout,kernel,sample,total_ms,validate_ms,eol_ms,insert_ms".split(","))
        for compiler in ("clang-cl", "oneapi"):
            folder = f"cmake-{compiler}-build"
            exe = Path(__file__).parent / folder / "compare.exe"
            with (output / f"{compiler}.csv").open("wb") as raw:
                subprocess.run([exe], stdout=raw, check=True)
            with (output / f"{compiler}-layout.csv").open("wb") as raw:
                subprocess.run([ROOT / folder / "layout.exe"], stdout=raw, check=True)
            storage(op, compiler, baseline / f"before-{compiler}", ROOT / folder)
            storage_file.flush()
        for compiler in ("clang-cl", "oneapi"):
            with tempfile.TemporaryDirectory(dir=ROOT / "tmp") as tmp:
                reads(read, compiler, ROOT / f"cmake-{compiler}-build", Path(tmp))
            read_file.flush()
