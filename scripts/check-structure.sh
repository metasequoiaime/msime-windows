#!/usr/bin/env bash
set -euo pipefail
script="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/ci/check-structure.py"
for python in python3 python; do
    if "$python" -c '' >/dev/null 2>&1; then
        exec "$python" "$script" "$@"
    fi
done
echo "结构检查需要 Python 3.11 或更新版本，PATH 上没有找到 python3 或 python" >&2
exit 1
