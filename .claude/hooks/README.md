# Repository hooks

Project registration:

- Claude Code: `.claude/settings.json`.
- Codex: `.codex/hooks.json` (requires project trust and hook trust).
- Antigravity CLI / 2.0 / IDE: `.agents/hooks.json`.

All three call `cpp-hooks.py`. File edits under `src/` and `plugins/` run
clang-format followed by clang-tidy. Stop checks cover all modified, staged,
and untracked C++ and Objective-C++ (`.mm`) files, including edits made through shell commands.
Windows checks shared sources and `src/win32/`, while macOS checks shared
sources and `src/macOS/`. Each platform skips the other platform's source tree.
Unchanged files and third-party sources are outside this hook's scope.

On macOS, run `cmake --preset macos` to generate
`cmake-macos-build/compile_commands.json`. The checker also recognizes
`cmake-build/compile_commands.json` for local macOS builds. On Windows it
reads `cmake-msvc-build/compile_commands.json`. It uses one compile
command per source, and removes MSVC binary PCH flags while keeping the forced
header. Headers are checked in an owning source's compilation context.
Missing tools, missing compile commands, and diagnostics are reported instead
of silently skipping checks. A failed Stop check requests one continuation;
the continuation guard prevents an endless loop if the agent cannot fix it.

Antigravity's PostToolUse event accepts no context output, so its feedback is
delivered at the next PreInvocation. Temporary wrappers and feedback live in
the ignored `tmp/` directory.

The PreToolUse policy preserves the supplied legacy CLI guard: use fd, rg,
bat, eza, delta and jq for shell queries. Git subcommands remain allowed.
The supplied clazy scripts are not registered because this project uses
Win32 and Scintilla, without Qt.

Requirements: Python 3.10+, Git, clang-format, clang-tidy; Git Bash for the
client launch commands and the standalone `.sh` entry points. Tools must
be available on the client process's PATH. The shared `.claude/hooks/cpp-hook.sh`
launcher prefers `python3` on macOS and `python` on Windows, falling back to
the other name.
Start a new client session after
installing or changing registration files. Accept native project/hook trust
when the client requests it; these files do not bypass that review.

Validation: `python3 -m unittest discover -s tests -p test_cpp_hooks.py`
(use `python` on Windows).
