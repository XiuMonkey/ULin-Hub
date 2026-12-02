#!/usr/bin/env bash
# ==================================================================
# misc/CI/run-style.sh —— 代码规范检查（本地与 GitHub Actions 共用）
# ==================================================================
# 工作流里只有一行 `bash misc/CI/run-style.sh`；
# 基线怎么选、要不要只报告，全部由 check_style.py --ci 决定：
#
#   * 有 BASE_SHA / GITHUB_BASE_REF → 只查相对该基线的改动；
#   * 本地（无 GITHUB_ACTIONS、无 BASE_SHA）→ 只查工作区 / 索引里的改动；
#   * CI 里没有基线 → 退到 HEAD^；连 HEAD^ 都没有就全量报告但不阻断。
#
# 额外参数原样透传给 check_style.py，例如：
#     bash misc/CI/run-style.sh --strict --layout
# ==================================================================
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"

py="${PYTHON:-}"
if [ -z "$py" ]; then
	if command -v python3 >/dev/null 2>&1; then
		py=python3
	elif command -v python >/dev/null 2>&1; then
		py=python
	else
		echo "找不到 python3/python，无法运行规范检查。" >&2
		exit 1
	fi
fi

exec "$py" "$root/misc/CI/check_style.py" --ci "$@"
