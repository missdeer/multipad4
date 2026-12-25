"""Pack the two baseline channels and prepare byte-identical legacy aliases."""

import argparse
from hashlib import sha256
from pathlib import Path
import shutil
from zipfile import ZipFile, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]
CHANNELS = {"clang-cl": "multipad4-x64.zip", "oneapi": "multipad4-x64-intel.zip"}
LEGACY = "msvc clang-cl oneapi mingw64 mingw64-clang ucrt64 ucrt64-clang clang64".split()
PLUGINS = "Base64 SelectionActions TextTransliteration WebTools Matepath OpenDocuments Project LSPClient GitBlame".split()


def members(toolchain):
    paths = {"multipad4.exe", "multipad4-registry.exe", "Miniz.License.txt",
             "plugins/Matepath/Matepath.License.txt", "plugins/Matepath/THIRD_PARTY.md",
             "plugins/OpenDocuments/THIRD_PARTY.md", "plugins/LSPClient/servers.example.json",
             "plugins/LSPClient/Kate.License.txt", "plugins/GitBlame/Kate.License.txt"}
    paths.update(f"plugins/{name}/Notepad4.License.txt" for name in PLUGINS[:4])
    paths.update(f"plugins/{name}/{name}.dll" for name in PLUGINS)
    paths.update(path.relative_to(ROOT).as_posix() for path in (ROOT / "config").rglob("*") if path.is_file())
    if toolchain == "oneapi":
        paths.update(("libmmd.dll", "svml_dispmd.dll"))
    return paths


def check(path, toolchain):
    if path.name != CHANNELS[toolchain]:
        raise ValueError(f"Wrong package name: {path}")
    with ZipFile(path) as archive:
        if sorted(archive.namelist()) != sorted(members(toolchain)):
            raise ValueError(f"Unexpected, missing or duplicate files: {path}")
        for item in archive.infolist():
            data = archive.read(item)
            if not data or (item.filename.endswith((".dll", ".exe")) and not data.startswith(b"MZ")):
                raise ValueError(f"Invalid member: {item.filename}")
            # The publishing runner has an LF checkout. The Windows build verified exact bytes.
            if item.filename.startswith("config/") and data.replace(b"\r\n", b"\n") != (
                    ROOT / item.filename).read_bytes().replace(b"\r\n", b"\n"):
                raise ValueError(f"Configuration mismatch: {item.filename}")
        exe = archive.read("multipad4.exe")
        if [name for name in CHANNELS.values() if name.encode() + b"\0" in exe] != [path.name]:
            raise ValueError(f"Wrong or absent update channel: {path}")
    digest = sha256(path.read_bytes()).hexdigest()
    print(digest, path.name, path.stat().st_size)
    return digest


def pack(toolchain, build, output):
    output.mkdir(parents=True, exist_ok=False)
    path = output / CHANNELS[toolchain]
    with ZipFile(path, "x", ZIP_DEFLATED) as archive:
        for name in sorted(members(toolchain)):
            archive.write(build / name, name)
    path.with_suffix(".sha256").write_text(check(path, toolchain), encoding="ascii")


def prepare(source, output):
    expected = {CHANNELS[tool] for tool in CHANNELS}
    if {item.name for item in source.iterdir()} != {"channel-" + tool for tool in CHANNELS}:
        raise ValueError("Expected exactly the two channel artifacts")
    output.mkdir(parents=True, exist_ok=False)
    for tool, name in CHANNELS.items():
        path = source / ("channel-" + tool) / name
        checksum = path.with_suffix(".sha256")
        if set(path.parent.iterdir()) != {path, checksum}:
            raise ValueError(f"Unexpected artifact contents: {path.parent}")
        digest = check(path, tool)
        if checksum.read_text(encoding="ascii") != digest:
            raise ValueError(f"Digest mismatch: {path}")
        aliases = {f"multipad4-{old}-x64-{isa}.zip" for old in LEGACY
                   if (old == "oneapi") == (tool == "oneapi") for isa in ("SSE4.2", "AVX2", "AVX512")}
        for filename in sorted(aliases | {name}):
            target = output / filename
            shutil.copyfile(path, target)
            if sha256(target.read_bytes()).hexdigest() != digest:
                raise ValueError(f"Copy mismatch: {target}")
        expected.update(aliases)
    if len(expected) != 26 or {item.name for item in output.iterdir()} != expected:
        raise ValueError("Incomplete release assets")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pack", choices=CHANNELS, help="Stage a single channel from a build directory")
    args = parser.parse_args()
    if args.pack:
        pack(args.pack, args.source, args.output)
    else:
        prepare(args.source, args.output)
