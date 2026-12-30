#!/usr/bin/env bash
set -euo pipefail

# Git Bash normally exposes the Windows interpreter as python. Homebrew
# exposes python3 without requiring the optional unversioned symlinks.
interpreters=(python python3)
if [[ $OSTYPE == darwin* ]]; then
    interpreters=(python3 python)
fi
for interpreter in "${interpreters[@]}"; do
    if command -v "$interpreter" >/dev/null; then
        exec "$interpreter" "${BASH_SOURCE[0]%/*}/../.claude/hooks/cpp-hooks.py" codex "$1"
    fi
done
printf '%s\n' 'MultiPad4 hooks require Python 3.10+ (python3 or python) on PATH.' >&2
exit 127
