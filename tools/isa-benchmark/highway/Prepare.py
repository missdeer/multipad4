"""Build the optional comparison artifacts on an existing Windows Build worker."""
from pathlib import Path
import shutil
import subprocess
import sys

REFERENCE = "ea5d10f46c7b13ddb8a2124242654d8d7ab52096"
TOOLS = Path(__file__).resolve().parent


def run(*args):
    subprocess.run(args, check=True)


def build(folder, *targets):
    run("cmake", "--build", folder, "--parallel", "3", "--target", *targets)


def settings(folder):
    metadata, = (folder / "CMakeFiles").glob("*/CMakeCXXCompiler.cmake")
    fields = ("set(CMAKE_CXX_COMPILER_ID ", "set(CMAKE_CXX_COMPILER_VERSION ", "CMAKE_BUILD_TYPE:",
              "CMAKE_CXX_FLAGS_RELEASE:")
    text = metadata.read_text(encoding="utf-8") + "\n" + (folder / "CMakeCache.txt").read_text(encoding="utf-8")
    selected = [line for line in text.splitlines() if line.startswith(fields)]
    if len(selected) != len(fields) or "CMAKE_BUILD_TYPE:STRING=Release" not in selected:
        raise RuntimeError(f"Incomplete Release build settings in {folder}: {selected}")
    return selected


def main(compiler, isa):
    folder = Path(f"cmake-{compiler}-build")
    output = Path("highway-tools")
    output.mkdir()
    targets = ("multipad4-tests", "simd_tests", "scintilla_portability_tests", "literal_search_tests", "fileio_tests")
    build(folder, "multipad4-registry", *targets)
    for name in targets:
        shutil.copyfile(folder / f"{name}.exe", output / f"{name}.exe")
    shutil.copyfile(folder / "Highway.License.txt", output / "Highway.License.txt")
    current = settings(folder)
    cache = (folder / "CMakeCache.txt").read_text(encoding="utf-8").splitlines()
    options = ["MULTIPAD4_ENABLE_IPO:BOOL=OFF", f"MULTIPAD4_SIMD:STRING={isa}"]
    if not all(option in cache for option in options):
        raise RuntimeError(f"Wrong ISA or IPO settings in {folder}")
    (output / "settings.txt").write_text("\n".join(current + options) + "\n", encoding="utf-8")
    if isa == "AVX512":
        return

    # The historical editor provides the real insert and brace operations.
    run("git", "fetch", "--depth=1", "origin", REFERENCE)
    before = Path(".worktree/before")
    run("git", "worktree", "add", "--detach", before, REFERENCE)
    cc, rc = ("clang-cl", "llvm-rc") if compiler == "clang-cl" else ("icx", "rc")
    flags = ("-G", "Ninja", "-DCMAKE_BUILD_TYPE=Release", f"-DCMAKE_CXX_COMPILER={cc}",
             f"-DCMAKE_C_COMPILER={cc}", f"-DCMAKE_RC_COMPILER={rc}")
    previous = before / folder
    run("cmake", "-S", before, "-B", previous, *flags, "-DBUILD_TESTING=ON", "-DMULTIPAD4_SIMD=SSE4.2")
    build(previous, "literal_search_tests")
    shutil.copyfile(previous / "literal_search_tests.exe", output / "original.exe")

    comparison = TOOLS / folder
    highway = (folder / "_deps/highway-src").resolve()
    run("cmake", "-S", TOOLS, "-B", comparison, *flags, f"-DFETCHCONTENT_SOURCE_DIR_HIGHWAY={highway}")
    for other in (previous, comparison):
        if settings(other) != current:
            raise RuntimeError(f"Unmatched toolchain or flags: {settings(other)} versus {current}")
    build(comparison, "compare")
    shutil.copyfile(comparison / "compare.exe", output / "compare.exe")
    # The normal archive and all production-side tests have already been copied.
    run("cmake", "-S", ".", "-B", folder, f"-DCMAKE_PROJECT_MultiPad4_INCLUDE={TOOLS / 'ReadProbe.cmake'}")
    build(folder, "multipad4-tests", "layout", "brace-original")
    shutil.copyfile(folder / "brace-original.exe", output / "brace-original.exe")
    shutil.copyfile(folder / "layout.exe", output / "layout.exe")
    shutil.copyfile(folder / "multipad4-tests.exe", output / "reader.exe")


if __name__ == "__main__":
    main(*sys.argv[1:])
