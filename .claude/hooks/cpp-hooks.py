"""Shared repository hooks for Claude Code, Codex and Antigravity."""
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = pathlib.Path(__file__).resolve().parents[2]
SOURCE_SUFFIXES = {'.cpp', '.cc', '.cxx', '.mm'}
HEADER_SUFFIXES = {'.h', '.hpp', '.hxx'}
SUFFIXES = SOURCE_SUFFIXES | HEADER_SUFFIXES


def native_path(value):
    value = value.replace('\\', '/')
    if sys.platform == 'win32':
        value = re.sub(r'^/([A-Za-z])/', r'\1:/', value)
    return pathlib.Path(value)


def source_path(value, cwd):
    path = native_path(value)
    path = (path if path.is_absolute() else cwd / path).resolve()
    relative = path.relative_to(ROOT) if path.is_relative_to(ROOT) else None
    if relative and relative.parts and relative.parts[0] in ('src', 'plugins'):
        other_platform = 'win32' if sys.platform == 'darwin' else 'macOS'
        if path.is_relative_to(ROOT / 'src' / other_platform):
            return None
        if path.suffix.lower() in SUFFIXES and path.is_file():
            return path
    return None


def changed_files():
    names = set()
    for args in (['diff', '--name-only', '-z'], ['diff', '--cached', '--name-only', '-z'],
                 ['ls-files', '--others', '--exclude-standard', '-z']):
        output = subprocess.check_output(['git', *args, '--', 'src', 'plugins'], cwd=ROOT)
        names.update(output.decode('utf-8').split('\0'))
    return sorted({path for name in names if name and (path := source_path(name, ROOT))})


def tool_args(payload):
    args = payload.get('tool_input', payload.get('toolCall', {}).get('args', {}))
    # Codex can pass the raw apply_patch body instead of a JSON argument object.
    if isinstance(args, str):
        return {'command': args}
    return args if isinstance(args, dict) else {}


def edited_files(payload):
    args = tool_args(payload)
    response = payload.get('tool_response') or {}
    cwd = native_path(str(payload.get('cwd') or ROOT))
    values = [args.get(key) for key in ('file_path', 'TargetFile', 'AbsolutePath', 'path')]
    if isinstance(response, dict):
        values.append(response.get('filePath'))
    patch = args.get('command') or args.get('patch') or args.get('input')
    if isinstance(patch, str):
        values.extend(re.findall(r'^\*\*\* (?:Add File|Update File|Move to): ([^\r\n]+)', patch, re.M))
    return sorted({path for value in values if isinstance(value, str) and (path := source_path(value, cwd))})


def legacy_reason(payload):
    args = tool_args(payload)
    command = args.get('command') or args.get('CommandLine') or args.get('cmd') or ''
    if not isinstance(command, str):
        return ''
    command = command.replace('\\\n', ' ')
    for old, new in (('find', 'fd'), ('grep', 'rg'), ('cat', 'bat'), ('ls', 'eza'), ('diff', 'delta')):
        if re.search(r'(^|[;&|]|\$\()\s*(?:[A-Za-z_]\w*=\S+\s+)*' + old + r'($|[^\w])', command):
            return f'Repository CLI policy: use {new} instead of {old}. Git subcommands are allowed.'
    if re.search(r'\bpython[\d.]*\b', command) and re.search(r'\bimport\s+json\b|\bjson\.(load|dump)', command):
        return 'Repository CLI policy: use jq for shell JSON queries instead of inline Python.'
    return ''


def compile_database():
    if sys.platform == 'darwin':
        for build in ('cmake-macos-build', 'cmake-build'):
            database = ROOT / build / 'compile_commands.json'
            if database.is_file():
                return database
        raise RuntimeError('Missing cmake-macos-build/compile_commands.json; run cmake --preset macos first.')
    database = ROOT / 'cmake-msvc-build/compile_commands.json'
    if not database.is_file():
        raise RuntimeError('Missing cmake-msvc-build/compile_commands.json; run cmake-reconfigure first.')
    return database


def tidy(files):
    database = compile_database()
    entries = {}
    for entry in json.loads(database.read_text(encoding='utf-8')):
        path = source_path(entry['file'], ROOT)
        if path and path.suffix.lower() in SOURCE_SUFFIXES:
            entries.setdefault(path, entry)
    (ROOT / 'tmp').mkdir(exist_ok=True)
    # Each invocation gets its own database and header wrappers, including concurrent clients.
    with tempfile.TemporaryDirectory(prefix='cpp-hooks-', dir=ROOT / 'tmp') as directory:
        commands, inputs = [], []
        for index, path in enumerate(files):
            owner = path
            if path.suffix.lower() in HEADER_SUFFIXES:
                owner = path.with_suffix('.cpp')
                if owner not in entries:
                    owner = path.with_suffix('.mm')
                if owner not in entries and entries:
                    owner = max(entries, key=lambda p: (path.name in p.read_text(encoding='utf-8'),
                                                        p.parent == path.parent, p.name == 'MainFrame.cpp'))
            if owner not in entries:
                raise RuntimeError(f'No compile command for {path.relative_to(ROOT)}; reconfigure the build.')
            entry = dict(entries[owner])
            # Parse the forced PCH header as source; Clang cannot read an MSVC binary PCH.
            entry['command'] = re.sub(r'\s/(?:Yu|Fp)(?:"[^"]*"|\S+)', '', entry['command'])
            target = path
            if owner != path:
                target = pathlib.Path(directory) / f'header-{index}{owner.suffix}'
                target.write_text('// NOLINTBEGIN(bugprone-suspicious-include)\n'
                                  f'#include "{owner.as_posix()}"\n#include "{path.as_posix()}"\n'
                                  '// NOLINTEND(bugprone-suspicious-include)\n', encoding='utf-8')
                entry['command'] = entry['command'].replace(str(owner), str(target))
            entry['file'] = str(target)
            commands.append(entry)
            inputs.append(target)
        pathlib.Path(directory, 'compile_commands.json').write_text(json.dumps(commands), encoding='utf-8')

        def run_tidy(path):
            result = subprocess.run(['clang-tidy', str(path), '-p', directory, '--quiet'],
                                    cwd=ROOT, capture_output=True, encoding='utf-8', errors='replace', timeout=120)
            output = result.stdout + result.stderr
            if result.returncode or re.search(r'\b(?:warning|error):', output):
                return output

        with ThreadPoolExecutor(max_workers=6) as pool:
            return '\n'.join(output for output in pool.map(run_tidy, inputs) if output is not None)


def check(files, event):
    if not files:
        return '', False
    for tool in (('clang-format',) if event == 'format' else ('clang-format', 'clang-tidy')):
        if not shutil.which(tool):
            raise RuntimeError(f'{tool} is not on PATH.')
    changed = []
    if event != 'tidy':
        for path in files:
            before = path.read_bytes()
            subprocess.run(['clang-format', '-i', str(path)], check=True, timeout=30)
            if before != path.read_bytes():
                changed.append(str(path.relative_to(ROOT)))
    diagnostics = tidy(files) if event != 'format' else ''
    text = ('clang-format updated ' + ', '.join(changed) + '. Re-read these files before further edits.\n') if changed else ''
    return text + diagnostics, bool(diagnostics)


def result(client, event, text, failed):
    if event == 'pre' and client == 'antigravity':
        return {'decision': 'deny', 'reason': text} if text else {'decision': 'ask'}
    if not text:
        return {}
    if event == 'pre':
        return {'hookSpecificOutput': {'hookEventName': 'PreToolUse', 'permissionDecision': 'deny',
                                       'permissionDecisionReason': text}}
    if event == 'stop':
        return {'decision': 'continue' if client == 'antigravity' else 'block', 'reason': text} if failed else {}
    if client == 'antigravity':
        return {'injectSteps': [{'systemMessage': {'systemMessage': text}}]} if event == 'feedback' else {}
    return {'hookSpecificOutput': {'hookEventName': 'PostToolUse', 'additionalContext': text}}


def main():
    client, event = sys.argv[1:]
    payload = json.load(sys.stdin)
    pending = ROOT / 'tmp/antigravity-cpp-hook-feedback.txt'
    if event == 'pre':
        text, failed = legacy_reason(payload), False
    elif event == 'feedback':
        text = pending.read_text(encoding='utf-8') if pending.exists() else ''
        if pending.exists():
            pending.unlink()
        failed = False
    elif event == 'stop' and (payload.get('stop_hook_active') or payload.get('continuationActive') or
                              payload.get('terminationReason') in ('USER_CANCELED', 'ERROR')):
        text, failed = '', False
    else:
        try:
            files = changed_files() if event == 'stop' else edited_files(payload)
            text, failed = check(files, event)
        except (OSError, RuntimeError, ValueError, subprocess.SubprocessError) as error:
            text, failed = f'C++ hook failed: {error}', True
        if client == 'antigravity' and event != 'stop' and text:
            pending.parent.mkdir(exist_ok=True)
            with pending.open('a', encoding='utf-8') as stream:
                stream.write(text + '\n')
    print(json.dumps(result(client, event, text, failed), ensure_ascii=False))


if __name__ == '__main__':
    main()
