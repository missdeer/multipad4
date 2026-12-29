#!/bin/bash

set -euo pipefail

cd "$(dirname "${BASH_SOURCE[0]}")"

# Universal.cmake 使用 macos Release 预设，合并并校验 arm64 和 x86_64，
# 再做本地临时签名。发行签名和公证由 package-macos.sh 负责。
cmake -P cmake/macOS/Universal.cmake

echo "Universal Release (arm64 + x86_64): $PWD/out/universal/MultiPad4.app"
