"""Run with python -m unittest discover -s tests -p test_cpp_hooks.py."""
import importlib.util
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import patch

ROOT = pathlib.Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('cpp_hooks', ROOT / '.claude/hooks/cpp-hooks.py')
hooks = importlib.util.module_from_spec(spec)
spec.loader.exec_module(hooks)


class HookTests(unittest.TestCase):
    def setUp(self):
        (ROOT / 'tmp').mkdir(exist_ok=True)
        self.temp = tempfile.TemporaryDirectory(dir=ROOT / 'tmp')
        self.root = pathlib.Path(self.temp.name).resolve()
        (self.root / 'src').mkdir()
        (self.root / 'plugins').mkdir()
        self.cpp = self.root / 'src/Example.cpp'
        self.header = self.cpp.with_suffix('.h')
        self.header.write_text('#pragma once\nint Example();\n')
        self.cpp.write_text('#include "Example.h"\nint Example(){return 1;}\n')
        self.root_patch = patch.object(hooks, 'ROOT', self.root)
        self.root_patch.start()

    def tearDown(self):
        self.root_patch.stop()
        self.temp.cleanup()

    def database(self):
        directory = self.root / 'cmake-msvc-build'
        directory.mkdir()
        entry = {'directory': str(self.root), 'file': str(self.cpp),
                 'command': f'cl.exe /TP /std:c++20 /Yuold.pch /Fpold.pch /FI"{self.header}" /c "{self.cpp}"'}
        (directory / 'compile_commands.json').write_text(json.dumps([entry, entry]))

    def test_paths_and_patch_payloads(self):
        for key in ('file_path', 'TargetFile', 'AbsolutePath', 'path'):
            payload = {'cwd': str(self.root), 'tool_input': {key: 'src/Example.cpp'}}
            self.assertEqual(hooks.edited_files(payload), [self.cpp])
        self.assertEqual(hooks.edited_files({'toolCall': {'args': {'TargetFile': str(self.cpp)}}}), [self.cpp])
        payload = {'cwd': str(self.root), 'tool_input': {
            'command': '*** Update File: src/Example.cpp\n*** Add File: src/Example.h\n'}}
        self.assertEqual(set(hooks.edited_files(payload)), {self.cpp, self.header})
        self.assertIsNone(hooks.source_path(str(ROOT / 'src/main.cpp'), self.root))
        self.assertIsNone(hooks.source_path('.', self.root))
        self.assertIsNone(hooks.source_path('../src/main.cpp', self.root))
        if sys.platform == 'win32':
            posix = self.cpp.as_posix()
            self.assertEqual(hooks.source_path('/' + posix[0].lower() + posix[2:], self.root), self.cpp)

    def test_git_staged_untracked_and_spaces(self):
        spaced = self.root / 'src/space name.h'
        spaced.write_text('#pragma once\n')
        outputs = [b'src/Example.cpp\0', b'src/Example.h\0src/Example.cpp\0',
                   b'src/space name.h\0tools/ignore.cpp\0']
        with patch.object(hooks.subprocess, 'check_output', side_effect=outputs):
            self.assertEqual(set(hooks.changed_files()), {self.cpp, self.header, spaced})

    def test_msvc_pch_and_header_context(self):
        self.database()

        def run(args, **kwargs):
            database = json.loads(pathlib.Path(args[3], 'compile_commands.json').read_text())
            self.assertEqual(len(database), 2)
            for entry in database:
                self.assertNotIn('/Yu', entry['command'])
                self.assertNotIn('/Fp', entry['command'])
                self.assertIn('/FI', entry['command'])
            wrapper = pathlib.Path(database[1]['file']).read_text()
            self.assertIn(self.cpp.as_posix(), wrapper)
            self.assertIn(self.header.as_posix(), wrapper)
            return subprocess.CompletedProcess(args, 0, '', '')

        with patch.object(hooks.subprocess, 'run', side_effect=run):
            self.assertEqual(hooks.tidy([self.cpp, self.header]), '')

    def test_tidy_runs_six_at_a_time_and_preserves_order(self):
        self.database()
        batch = threading.Barrier(6, timeout=5)
        workers = set()

        def run(args, **kwargs):
            workers.add(threading.get_ident())
            batch.wait()
            return subprocess.CompletedProcess(args, 0, f'warning: {pathlib.Path(args[1]).name}', '')

        with patch.object(hooks.subprocess, 'run', side_effect=run):
            diagnostics = hooks.tidy([self.header] * 12)
        self.assertEqual(len(workers), 6)
        self.assertEqual(diagnostics.splitlines(), [f'warning: header-{i}.cpp' for i in range(12)])

    def test_failures_are_reported(self):
        with self.assertRaisesRegex(RuntimeError, 'Missing .*compile_commands'):
            hooks.tidy([self.cpp])
        with patch.object(hooks.shutil, 'which', return_value=None):
            with self.assertRaisesRegex(RuntimeError, 'clang-format is not on PATH'):
                hooks.check([self.cpp], 'post')
        self.database()
        with patch.object(hooks.subprocess, 'run', return_value=subprocess.CompletedProcess([], 1, '', 'parser failed')):
            self.assertIn('parser failed', hooks.tidy([self.cpp]))

    def test_native_protocols_and_legacy_guard(self):
        for client in ('claude', 'codex', 'antigravity'):
            output = hooks.result(client, 'stop', 'diagnostic', True)
            self.assertEqual(output['decision'], 'continue' if client == 'antigravity' else 'block')
            self.assertEqual(hooks.result(client, 'stop', 'formatted', False), {})
        self.assertIn('hookSpecificOutput', hooks.result('codex', 'post', 'diagnostic', True))
        self.assertEqual(hooks.result('antigravity', 'post', 'diagnostic', True), {})
        self.assertIn('injectSteps', hooks.result('antigravity', 'feedback', 'diagnostic', True))
        self.assertEqual(hooks.legacy_reason({'tool_input': {'command': 'git grep word'}}), '')
        self.assertEqual(hooks.legacy_reason({'tool_input': {'command': 'rg word src'}}), '')
        self.assertIn('use rg', hooks.legacy_reason({'toolCall': {'args': {'CommandLine': 'git status && grep word'}}}))
        self.assertIn('use jq', hooks.legacy_reason({'tool_input': {'command': 'python -c "import json"'}}))

    @unittest.skipUnless(shutil.which('clang-format') and shutil.which('clang-tidy'), 'Clang tools unavailable')
    def test_real_format_and_analyzer(self):
        directory = self.root / 'cmake-msvc-build'
        directory.mkdir()
        entry = {'directory': str(self.root), 'file': str(self.cpp),
                 'command': f'cl.exe /TP /std:c++20 /c "{self.cpp}"'}
        (directory / 'compile_commands.json').write_text(json.dumps([entry]))
        (self.root / '.clang-tidy').write_text("Checks: '-*,clang-analyzer-core.DivideZero'\n")
        before = self.cpp.read_bytes()
        text, failed = hooks.check([self.cpp], 'post')
        self.assertFalse(failed, text)
        self.assertNotEqual(before, self.cpp.read_bytes())
        self.assertIn('Re-read', text)
        self.cpp.write_text('int Example(){int divisor=0;return 1/divisor;}\n')
        text, failed = hooks.check([self.cpp], 'stop')
        self.assertTrue(failed)
        self.assertIn('Division by zero', text)


class RegistrationTests(unittest.TestCase):
    def test_registered_commands_from_client_working_directories(self):
        for client, file in (('claude', '.claude/settings.json'), ('codex', '.codex/hooks.json'),
                             ('antigravity', '.agents/hooks.json')):
            config = json.loads((ROOT / file).read_text())
            events = config['multipad4-cpp'] if client == 'antigravity' else config['hooks']
            for event in ('PreToolUse', 'PostToolUse', 'Stop'):
                group = events[event][0]
                handler = group if client == 'antigravity' and event == 'Stop' else group['hooks'][0]
                payload = {'cwd': str(ROOT / 'src'), 'tool_input': {'file_path': str(ROOT / 'README.md')},
                           'toolCall': {'args': {'TargetFile': str(ROOT / 'README.md')}}}
                cwd = ROOT / '.agents' if client == 'antigravity' else ROOT / 'src'
                completed = subprocess.run(handler['command'], shell=True, cwd=cwd,
                                           input=json.dumps(payload), capture_output=True, text=True, timeout=30)
                self.assertEqual(completed.returncode, 0, completed.stderr)
                self.assertEqual(json.loads(completed.stdout), {})

    @unittest.skipUnless((ROOT / 'cmake-msvc-build/compile_commands.json').is_file(), 'Configure the MSVC build first')
    def test_real_project_header_through_each_client_command(self):
        for client, file in (('claude', '.claude/settings.json'), ('codex', '.codex/hooks.json'),
                             ('antigravity', '.agents/hooks.json')):
            config = json.loads((ROOT / file).read_text())
            events = config['multipad4-cpp'] if client == 'antigravity' else config['hooks']
            handler = events['PostToolUse'][0]['hooks'][0]
            target = str(ROOT / 'src/EditNumbers.h')
            payload = {'cwd': str(ROOT), 'tool_input': {'file_path': target},
                       'toolCall': {'args': {'TargetFile': target}}}
            cwd = ROOT / '.agents' if client == 'antigravity' else ROOT / 'plugins'
            completed = subprocess.run(handler['command'], shell=True, cwd=cwd,
                                       input=json.dumps(payload), capture_output=True, text=True, timeout=120)
            self.assertEqual(completed.returncode, 0, completed.stderr)
            self.assertEqual(json.loads(completed.stdout), {}, completed.stdout)


if __name__ == '__main__':
    unittest.main()
