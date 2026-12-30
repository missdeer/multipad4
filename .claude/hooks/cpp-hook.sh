#!/usr/bin/env bash
set -euo pipefail

# Git Bash normally exposes the Windows interpreter as python. Homebrew
# exposes python3 without requiring the optional unversioned symlinks.
interpreters=(python python3)
if [[ $OSTYPE == darwin* ]]; then
    interpreters=(python3 python)
fi
hook_dir="${BASH_SOURCE[0]%/*}"
for interpreter in "${interpreters[@]}"; do
    if command -v "$interpreter" >/dev/null; then
        exec "$interpreter" "$hook_dir/cpp-hooks.py" "$@"
    fi
done
printf '%s\n' 'MultiPad4 hooks require Python 3.10+ (python3 or python) on PATH.' >&2
exit 127
