"""Run inside the private desktop helper published with issue #182's recipe.

Artifacts under tmp: ui-eol-off (UTF8 on/EOL off), ui-both-off, ui-eol-on.
The command argument selects fileio, loader, or ui; every run checks its corpus.
"""
import csv
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tmp/previous-probes'))
import ui_probe

OUT = ROOT / 'tmp/application-benchmarks'
OUT.mkdir(exist_ok=True)
ARTIFACTS = {name: ROOT / 'tmp' / name for name in ('ui-eol-off', 'ui-both-off', 'ui-eol-on')}


def corpus(name, size, pattern):
    data = pattern * (size // len(pattern)) + b'x' * (size % len(pattern))
    assert data.decode('utf-8').encode('utf-8') == data and b'needle' in data
    path = OUT / name
    if path.exists():
        assert path.read_bytes() == data, 'Existing corpus differs from this recipe'
    else:
        path.write_bytes(data)
    return path


def measured_process(arguments, log, environment):
    peak_ws = peak_commit = 0
    with log.open('w') as stream:
        process = subprocess.Popen(arguments, stdout=stream, stderr=subprocess.STDOUT,
                                   cwd=ROOT, env=environment)
        deadline = time.monotonic() + 300
        try:
            while process.poll() is None:
                memory = ui_probe.Memory()
                memory.cb = ui_probe.c.sizeof(memory)
                if ui_probe.psapi.GetProcessMemoryInfo(ui_probe.w.HANDLE(int(process._handle)),
                                                       ui_probe.c.byref(memory), memory.cb):
                    peak_ws = max(peak_ws, memory.peak_ws)
                    peak_commit = max(peak_commit, memory.peak_pagefile)
                if time.monotonic() > deadline:
                    raise TimeoutError(f'Benchmark did not finish: {log}')
                time.sleep(0.001)
            assert process.returncode == 0, f'Failed benchmark; see {log}'
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()
    assert peak_ws > 0 and peak_commit > 0, 'Process memory counters were not captured'
    return peak_ws, peak_commit


def main():
    if not __debug__:
        raise RuntimeError('Run without Python -O: benchmark admission checks must remain active')
    assert len(sys.argv) == 2 and sys.argv[1] in ('fileio', 'loader', 'ui')
    mode = sys.argv[1]
    identity = json.loads((OUT / 'build-identity.json').read_text())
    for name, expected in identity['current_files'].items():
        path = ROOT / name
        assert hashlib.sha256(path.read_bytes()).hexdigest() == expected['sha256'], name
        assert path.stat().st_mtime_ns == expected['mtime_ns'], f'File changed since build verification: {name}'
    times = identity['dependency_order']
    for older, newer in times:
        assert identity['current_files'][older]['mtime_ns'] <= identity['current_files'][newer]['mtime_ns']
    variants = ('ui-both-off', 'ui-eol-off') if mode == 'fileio' else ('ui-eol-off', 'ui-eol-on')
    if mode == 'ui':
        variants = tuple(ARTIFACTS)
    if mode == 'ui':
        corpora = (
            corpus('ordinary.cpp', 1024 * 1024, '// needle 中国 🌍 é\r\nint value = 123;\r\n'.encode()),
            corpus('ordinary.html', 1024 * 1024, '<p>needle 中国 🌍 &amp; text</p>\r\n'.encode()),
        )
    else:
        corpora = (
            corpus('ascii.txt', 32 * 1024 * 1024, b'    needle plain ASCII text\r\n'),
            corpus('mixed.txt', 32 * 1024 * 1024, '    needle 中国 🌍 é text\r\n'.encode()),
        )
    image_hashes = {}
    for variant in variants:
        image_hashes[variant] = json.loads((ARTIFACTS[variant] / 'images.json').read_text())
        for name, digest in image_hashes[variant].items():
            assert hashlib.sha256((ARTIFACTS[variant] / name).read_bytes()).hexdigest() == digest
    assert len({image_hashes[name]['multipad4.exe'] for name in variants}) == len(variants), 'Variants reused an image'
    assert len({image_hashes[name]['multipad4-tests.exe'] for name in variants}) == len(variants), 'Variants reused a test host'
    if 'ui-eol-on' in variants:
        assert image_hashes['ui-eol-on']['multipad4-tests.exe'] == identity['candidate_test_host']
    rows = []
    for path in corpora:
        data = path.read_bytes()
        digest = hashlib.sha256(data).hexdigest()
        for sample in range(9):
            order = list(variants)
            if len(variants) > 2:
                order = list(variants[sample % len(variants):] + variants[:sample % len(variants)])
            if sample % 2:
                order.reverse()
            for variant in order:
                log = OUT / f'{mode}-{path.name}-{sample}-{variant}.log'
                if mode == 'ui':
                    # Command IDs come from the pinned resource.h; discard persisted history between runs.
                    (OUT / 'probe-settings.ini').write_text(
                        '[Options]\nCommand40040=0\nCommand40404=0\nCommand40423=0\nCommand40443=0\n', encoding='utf-8')
                    ui_probe.probe(ARTIFACTS[variant] / 'multipad4.exe', path, 1, log)
                    with log.open(newline='') as stream:
                        result = next(csv.DictReader(stream))
                    assert result['sha256'] == digest and int(result['bytes']) == len(data)
                    rows.append(dict(variant=variant, corpus=path.name, sample=sample, **result))
                else:
                    environment = dict(os.environ, MULTIPAD4_SETTINGS=str(OUT / 'isolated-process-settings.ini'))
                    if mode == 'loader':
                        environment.update(MULTIPAD4_LARGE_TEST_SOURCE=str(path), MULTIPAD4_LARGE_TEST_E2E='1')
                        arguments = [str(ARTIFACTS[variant] / 'multipad4-tests.exe'), '--large-file-test']
                        prefix = 'e2e,'
                    else:
                        arguments = [str(ARTIFACTS[variant] / 'fileio_tests.exe'), '--benchmark-read-paired', str(path)]
                        prefix = 'paired,'
                    peak_ws, peak_commit = measured_process(arguments, log, environment)
                    checked = 0
                    for line in log.read_text(errors='replace').splitlines():
                        if not line.startswith(prefix):
                            continue
                        _, implementation, inner, *fields = line.split(',')
                        values = dict(field.split('=', 1) for field in fields)
                        assert int(values['delivered']) == len(data)
                        if mode == 'loader':
                            assert int(values['length']) == len(data)
                            assert int(values['lines']) == data.count(b'\n') + 1
                        rows.append(dict(variant=variant, corpus=path.name, sample=sample,
                                         implementation=implementation, inner_sample=inner, sha256=digest,
                                         peak_working_set_bytes=peak_ws, peak_commit_bytes=peak_commit, **values))
                        checked += 1
                    assert checked == 10, f'Unexpected benchmark rows in {log}'
                assert path.read_bytes() == data
                print(mode, path.name, sample, variant, 'checked', flush=True)
        assert hashlib.sha256(path.read_bytes()).hexdigest() == digest
    for variant in variants:
        for name, digest in image_hashes[variant].items():
            assert hashlib.sha256((ARTIFACTS[variant] / name).read_bytes()).hexdigest() == digest
    assert len(rows) == (54 if mode == 'ui' else 360)
    with (OUT / f'{mode}.csv').open('w', newline='') as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)


if __name__ == '__main__':
    main()
