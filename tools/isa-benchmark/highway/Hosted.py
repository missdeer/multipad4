"""Run only on the AVX-512 AMD worker, after both toolchains have finished building."""
import csv
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from zipfile import ZipFile, ZIP_DEFLATED

from Measure import ROOT, reads, storage
from release_packages import members
from Summary import summarize
from smoke_package import smoke

OUTPUT = ROOT / "timings"
INPUT = ROOT / "tmp/inputs"


def checked(program, log, *args):
    with log.open("ab") as stream:
        print(program.name, *args, flush=True)
        subprocess.run([program, *args], stdout=stream, stderr=subprocess.STDOUT, check=True)


def prepare(compiler, isa, images):
    package = INPUT / f"multipad4-{compiler}-x64-{isa}"
    tools = INPUT / f"highway-{compiler}-{isa}"
    identity = f"{compiler}-{isa}"
    dest = ROOT / "tmp" / identity
    settings = tools / "settings.txt"
    metadata = settings.read_text(encoding="utf-8")
    for setting in ("CMAKE_BUILD_TYPE:STRING=Release", "MULTIPAD4_ENABLE_IPO:BOOL=OFF", f"MULTIPAD4_SIMD:STRING={isa}"):
        if setting not in metadata:
            raise RuntimeError(f"Unexpected {identity} settings: {metadata}")
    shutil.copyfile(settings, OUTPUT / f"{identity}-settings.txt")
    expected = members(compiler)
    actual = {path.relative_to(package).as_posix() for path in package.rglob("*") if path.is_file()}
    if actual != expected:
        raise ValueError(f"{identity} archive differs: {actual ^ expected}")
    shutil.copytree(package, dest)
    shutil.copytree(tools, dest, dirs_exist_ok=True)
    with ZipFile(dest / "package.zip", "x", ZIP_DEFLATED) as archive:
        for name in sorted(expected):
            archive.write(package / name, name)
    for exe in sorted(dest.glob("*.exe")):
        images.writerow((identity, exe.name, exe.stat().st_size, hashlib.sha256(exe.read_bytes()).hexdigest()))
    log = OUTPUT / f"{identity}-tests.txt"
    for name in ("simd_tests.exe", "literal_search_tests.exe", "scintilla_portability_tests.exe"):
        checked(dest / name, log)
    checked(Path(sys.executable), log, ROOT / "tools/smoke_package.py", dest / "package.zip")
    report = subprocess.check_output([dest / "simd_tests.exe", "--benchmark-scans"], text=True)
    first = report.splitlines()[1]
    if not first.startswith("AVX3"):
        raise RuntimeError(f"{identity} did not select AVX-512: {first}")
    with log.open("a", encoding="utf-8") as stream:
        print(first, file=stream)
    print(identity, first, flush=True)
    return dest


def controls(compiler, baseline, dedicated):
    # Use adjacent AB/BA pairs so each variant occupies each process slot equally often.
    with (OUTPUT / f"{compiler}-startup.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow(("round", "slot", "dedicated", "ms"))
        for sample in range(20):
            for slot in range(2):
                variant = (sample + slot) % 2
                folder = dedicated if variant else baseline
                writer.writerow((sample, slot, variant, smoke(folder / "package.zip")))
    with (OUTPUT / f"{compiler}-controls.csv").open("w", newline="") as stream:
        writer = csv.writer(stream)
        writer.writerow("compiler,round,slot,candidate,layout,kernel,sample,total_ms,validate_ms,eol_ms,insert_ms".split(","))
        with tempfile.TemporaryDirectory(dir=ROOT / "tmp") as tmp:
            reads(writer, compiler, baseline, Path(tmp), dedicated)


def main():
    compilers = ("clang-cl", "oneapi")
    builds = {}
    with (OUTPUT / "images.csv").open("w", newline="") as stream:
        images = csv.writer(stream)
        images.writerow(("build", "image", "bytes", "sha256"))
        for compiler in compilers:
            for isa in ("SSE4.2", "AVX512"):
                builds[compiler, isa] = prepare(compiler, isa, images)

        for compiler in compilers:
            def common(isa):
                return (builds[compiler, isa] / "settings.txt").read_text(encoding="utf-8").splitlines()[:-1]
            if common("SSE4.2") != common("AVX512"):
                raise RuntimeError(f"Compiler or optimization mismatch for {compiler}")

    # This invokes the packaged-editor smoke test in every round, with only Windows on PATH.
    variants = [str(path.relative_to(ROOT)) for path in builds.values()]
    with (OUTPUT / "channels.txt").open("w", encoding="utf-8") as log:
        subprocess.run([sys.executable, ROOT / "tools/isa-benchmark/MeasureChannels.py",
                        OUTPUT / "channels.csv", *variants], check=True, stdout=log)
    with (OUTPUT / "storage.csv").open("w", newline="") as storage_file, (
            OUTPUT / "reads.csv").open("w", newline="") as read_file:
        op, read = csv.writer(storage_file), csv.writer(read_file)
        op.writerow("compiler,round,slot,hwy,layout,operation,bytes,iterations,us".split(","))
        read.writerow("compiler,round,slot,hwy,layout,kernel,sample,total_ms,validate_ms,eol_ms,insert_ms".split(","))
        for compiler in compilers:
            print("Comparing", compiler, flush=True)
            folder = builds[compiler, "SSE4.2"]
            with (OUTPUT / f"{compiler}.csv").open("wb") as raw:
                selected = subprocess.run([folder / "compare.exe"], check=True, stdout=raw, stderr=subprocess.PIPE)
            (OUTPUT / f"{compiler}-target.txt").write_bytes(selected.stderr)
            if not selected.stderr.strip().startswith(b"AVX3"):
                raise RuntimeError(f"Unexpected target: {selected.stderr!r}")
            with (OUTPUT / f"{compiler}-layout.csv").open("wb") as layout:
                subprocess.run([folder / "layout.exe"], check=True, stdout=layout)
            before = ROOT / f"tmp/before-{compiler}"
            before.mkdir()
            shutil.copyfile(folder / "original.exe", before / "literal_search_tests.exe")
            for dll in folder.glob("*.dll"):
                shutil.copyfile(dll, before / dll.name)
            storage(op, compiler, before, folder)
            storage_file.flush()
            with tempfile.TemporaryDirectory(dir=ROOT / "tmp") as tmp:
                reads(read, compiler, folder, Path(tmp))
            read_file.flush()
            controls(compiler, folder, builds[compiler, "AVX512"])
    summarize(OUTPUT)


if __name__ == "__main__":
    main()
