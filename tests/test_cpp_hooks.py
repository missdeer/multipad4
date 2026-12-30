"""Run with python -m unittest discover -s tests -p test_cpp_hooks.py."""
import importlib.util
import json
import os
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

    def database(self, command=None):
        directory = self.root / ('cmake-macos-build' if sys.platform == 'darwin' else 'cmake-msvc-build')
        directory.mkdir()
        entry = {'directory': str(self.root), 'file': str(self.cpp),
                 'command': command or f'cl.exe /TP /std:c++20 /Yuold.pch /Fpold.pch /FI"{self.header}" /c "{self.cpp}"'}
        (directory / 'compile_commands.json').write_text(json.dumps([entry, entry]))

    def test_paths_and_patch_payloads(self):
        for key in ('file_path', 'TargetFile', 'AbsolutePath', 'path'):
            payload = {'cwd': str(self.root), 'tool_input': {key: 'src/Example.cpp'}}
            self.assertEqual(hooks.edited_files(payload), [self.cpp])
        self.assertEqual(hooks.edited_files({'toolCall': {'args': {'TargetFile': str(self.cpp)}}}), [self.cpp])
        payload = {'cwd': str(self.root), 'tool_input': {
            'command': '*** Update File: src/Example.cpp\n*** Add File: src/Example.h\n'}}
        self.assertEqual(set(hooks.edited_files(payload)), {self.cpp, self.header})
        body = '*** Begin Patch\r\n*** Update File: src/Example.cpp\r\n*** End Patch'
        for args in (body, {'input': body}, {'patch': body}):
            self.assertEqual(hooks.edited_files({'tool_input': args}), [self.cpp])
        self.assertIsNone(hooks.source_path(str(ROOT / 'src/win32/main.cpp'), self.root))
        self.assertIsNone(hooks.source_path('.', self.root))
        self.assertIsNone(hooks.source_path('../src/win32/main.cpp', self.root))
        if sys.platform == 'win32':
            posix = self.cpp.as_posix()
            self.assertEqual(hooks.source_path('/' + posix[0].lower() + posix[2:], self.root), self.cpp)

    def test_platform_sources(self):
        for platform, folder in [('win32', 'win32'), ('darwin', 'macOS')]:
            path = self.root / 'src' / folder / 'Example.cpp'
            path.parent.mkdir()
            path.touch()
            for host in ('win32', 'darwin'):
                with patch.object(hooks.sys, 'platform', host):
                    self.assertEqual(hooks.source_path(str(path), self.root), path if host == platform else None)
                    self.assertEqual(hooks.source_path(str(self.cpp), self.root), self.cpp)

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

    def test_resource_compiler_cannot_own_header(self):
        self.database()
        resource = self.root / 'src/Dialog.rc'
        resource.write_text('#include "Resources.h"\n')
        header = self.root / 'src/Resources.h'
        header.touch()
        database = hooks.compile_database()
        entries = json.loads(database.read_text())
        entries.append({'file': str(resource), 'command': f'rc /fo Dialog.res "{resource}"'})
        database.write_text(json.dumps(entries))
        with patch.object(hooks.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, '', '')) as run:
            self.assertEqual(hooks.tidy([header]), '')
            self.assertEqual(pathlib.Path(run.call_args.args[0][1]).suffix, '.cpp')

    def test_objective_cpp_source_and_header(self):
        source = self.root / 'src/macOS/View.mm'
        source.parent.mkdir()
        source.write_text('#import "View.h"\n')
        header = source.with_suffix('.h')
        header.write_text('@class View;\n')
        with patch.object(hooks.sys, 'platform', 'darwin'):
            self.assertEqual(hooks.edited_files({'tool_input': {'path': 'src/macOS/View.mm'}}), [source])
            self.cpp = source
            self.database(f'clang++ -fobjc-arc -c "{source}"')
            with patch.object(hooks.subprocess, 'run', return_value=subprocess.CompletedProcess([], 0, '', '')) as run:
                self.assertEqual(hooks.tidy([source, header]), '')
            self.assertEqual({pathlib.Path(call.args[0][1]).name for call in run.call_args_list},
                             {'View.mm', 'header-1.mm'})

    def test_macos_database_selection(self):
        with patch.object(hooks.sys, 'platform', 'darwin'):
            with self.assertRaisesRegex(RuntimeError, 'cmake --preset macos'):
                hooks.compile_database()
            for name in ('cmake-build', 'cmake-macos-build'):
                database = self.root / name / 'compile_commands.json'
                database.parent.mkdir()
                database.write_text('[]')
                self.assertEqual(hooks.compile_database(), database)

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
        compiler = 'cl.exe /TP /std:c++20 /c' if sys.platform == 'win32' else 'clang++ -std=c++20 -c'
        self.database(f'{compiler} "{self.cpp}"')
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
    @unittest.skipIf(sys.platform == 'win32', 'Uses POSIX executable symlinks')
    def test_launcher_with_one_interpreter(self):
        launcher = str(ROOT / '.claude/hooks/cpp-hook.sh')
        standalone = sorted(path for path in (ROOT / '.claude/hooks').glob('*.sh')
                            if path.name != 'cpp-hook.sh')
        payload = {'tool_input': {'command': 'grep word'}, 'stop_hook_active': True}
        with tempfile.TemporaryDirectory() as directory:
            for name in ('python3', 'python'):
                executable = pathlib.Path(directory) / name
                executable.symlink_to(sys.executable)
                for client in ('claude', 'codex', 'antigravity'):
                    for event in ('pre', 'post', 'stop'):
                        result = subprocess.run([shutil.which('bash'), launcher, client, event],
                                                cwd=ROOT / 'src', env={**os.environ, 'PATH': directory},
                                                input=json.dumps(payload), capture_output=True, text=True, timeout=10)
                        self.assertEqual(result.returncode, 0, result.stderr)
                        output = json.loads(result.stdout)
                        if event == 'pre':
                            if client == 'antigravity':
                                self.assertEqual(output['decision'], 'deny')
                            else:
                                self.assertEqual(output['hookSpecificOutput']['permissionDecision'], 'deny')
                        else:
                            self.assertEqual(output, {})
                for script in standalone:
                    result = subprocess.run([shutil.which('bash'), str(script)],
                                            cwd=ROOT / 'src', env={**os.environ, 'PATH': directory},
                                            input=json.dumps(payload), capture_output=True, text=True, timeout=10)
                    self.assertEqual(result.returncode, 0, result.stderr)
                    output = json.loads(result.stdout)
                    if script.name == 'legacy-cli-pretool.sh':
                        self.assertEqual(output['hookSpecificOutput']['permissionDecision'], 'deny')
                    else:
                        self.assertEqual(output, {})
                executable.unlink()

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
                expected = {'decision': 'ask'} if client == 'antigravity' and event == 'PreToolUse' else {}
                self.assertEqual(json.loads(completed.stdout), expected)

    @unittest.skipUnless((ROOT / 'cmake-msvc-build/compile_commands.json').is_file(), 'Configure the MSVC build first')
    def test_real_project_header_through_each_client_command(self):
        for client, file in (('claude', '.claude/settings.json'), ('codex', '.codex/hooks.json'),
                             ('antigravity', '.agents/hooks.json')):
            config = json.loads((ROOT / file).read_text())
            events = config['multipad4-cpp'] if client == 'antigravity' else config['hooks']
            handler = events['PostToolUse'][0]['hooks'][0]
            target = str(ROOT / 'src/win32/EditNumbers.h')
            payload = {'cwd': str(ROOT), 'tool_input': {'file_path': target},
                       'toolCall': {'args': {'TargetFile': target}}}
            cwd = ROOT / '.agents' if client == 'antigravity' else ROOT / 'plugins'
            completed = subprocess.run(handler['command'], shell=True, cwd=cwd,
                                       input=json.dumps(payload), capture_output=True, text=True, timeout=120)
            self.assertEqual(completed.returncode, 0, completed.stderr)
            self.assertEqual(json.loads(completed.stdout), {}, completed.stdout)


if __name__ == '__main__':
    unittest.main()
