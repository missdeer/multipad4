"""Negative checks with the real CI package pair."""

from pathlib import Path
import shutil
import sys
import tempfile
from zipfile import ZipFile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from release_packages import prepare


def reject(source):
    with tempfile.TemporaryDirectory() as scratch:
        try:
            prepare(source, Path(scratch) / "release")
        except (ValueError, FileNotFoundError):
            return
        raise RuntimeError("Accepted invalid release inputs")


with tempfile.TemporaryDirectory() as workspace:
    inputs = Path(workspace)
    general = inputs / "channel-clang-cl"
    intel = inputs / "channel-oneapi"
    shutil.copytree(Path(sys.argv[1]) / general.name, general)
    reject(inputs)
    shutil.copytree(Path(sys.argv[1]) / intel.name, intel)
    extra = inputs / "multipad4-msvc-x64-SSE4.2"
    extra.mkdir()
    reject(inputs)
    extra.rmdir()
    package = general / "multipad4-x64.zip"
    digest = package.with_suffix(".sha256")
    checksum = digest.read_bytes()
    digest.write_text("0" * 64)
    reject(inputs)
    digest.write_bytes(checksum)
    with ZipFile(package, "a") as archive:
        archive.writestr("Highway.License.txt", "forbidden root file")
    reject(inputs)
    shutil.copyfile(intel / "multipad4-x64-intel.zip", package)
    shutil.copyfile(intel / "multipad4-x64-intel.sha256", digest)
    reject(inputs)
