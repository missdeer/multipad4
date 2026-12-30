#!/usr/bin/env bash
set -euo pipefail
hook_dir="${BASH_SOURCE[0]%/*}"
if [[ $hook_dir == "${BASH_SOURCE[0]}" ]]; then
    hook_dir=.
fi
source "$hook_dir/cpp-hook.sh" "${1:-claude}" format
