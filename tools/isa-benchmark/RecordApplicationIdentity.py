"""Record admission evidence after the candidate build and dispatch regression pass."""
import hashlib
import json
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def main():
    if not __debug__:
        raise RuntimeError('Run without Python -O so freshness checks remain active')
    source = 'src/win32/SimdText.cpp'
    product_object = 'cmake-msvc-build/CMakeFiles/multipad_files.dir/src/win32/SimdText.cpp.obj'
    test_object = 'cmake-msvc-build/CMakeFiles/multipad_files_tests.dir/src/win32/SimdText.cpp.obj'
    product_library = 'cmake-msvc-build/multipad_files.lib'
    test_library = 'cmake-msvc-build/multipad_files_tests.lib'
    product = 'cmake-msvc-build/multipad4.exe'
    test_host = 'cmake-msvc-build/multipad4-tests.exe'
    fileio = 'cmake-msvc-build/fileio_tests.exe'
    names = [source, product_object, test_object, product_library, test_library, product, test_host, fileio,
             'src/SimdEolAvx2.cpp', 'src/SimdEol.h', 'src/SimdUtf8.h', 'src/SimdUtf8Avx2.cpp',
             'tests/LargeFileTests.h']
    files = {name: dict(sha256=hashlib.sha256((ROOT / name).read_bytes()).hexdigest(),
                       mtime_ns=(ROOT / name).stat().st_mtime_ns) for name in names}
    order = [(source, product_object), (source, test_object), (product_object, product_library),
             (test_object, test_library), (product_library, product), (test_library, test_host),
             (test_library, fileio)]
    for older, newer in order:
        assert files[older]['mtime_ns'] <= files[newer]['mtime_ns'], (older, newer)
    candidate_hash = hashlib.sha256((ROOT / 'tmp/ui-eol-on/multipad4-tests.exe').read_bytes()).hexdigest()
    assert candidate_hash == files[test_host]['sha256']
    identity = dict(current_files=files, dependency_order=order, candidate_test_host=candidate_hash)
    destination = ROOT / 'tmp/application-benchmarks'
    destination.mkdir(exist_ok=True)
    (destination / 'build-identity.json').write_text(json.dumps(identity, indent=2))


if __name__ == '__main__':
    main()
