#!/usr/bin/env python3
"""ULin Hub 代码行数统计。

跨平台（CI 的 ubuntu job 与本地 Windows 用的是同一份），只读，不修改文件。

默认统计产品代码：`source/`、`misc/tests/`、`misc/CI/`，跳过构建产物与第三方库。
输出「文件数 / 总行 / 非空行 / 空行」，按目录与扩展名分组；
在 GitHub Actions 里会自动追加到 job summary（读 `GITHUB_STEP_SUMMARY`），
所以 CI 不需要额外参数。

用法：
  python misc/CI/line_stats.py                      # 默认三个目录
  python misc/CI/line_stats.py source               # 指定目录/文件
  python misc/CI/line_stats.py --docs               # 一并统计 .md
  python misc/CI/line_stats.py --include-vendor     # 连 source/3rdparty 一起算
  python misc/CI/line_stats.py --json               # 机器可读，便于做前后对比
  python misc/CI/line_stats.py --top 10             # 顺便列出最大的文件

口径说明：
  * 「总行」按 `splitlines()` 计，文件末尾没有换行也算一行；
  * 「非空行」= 去掉纯空白行，注释行仍计入（不做逐语言注释解析，避免把
    `#`、`//`、块注释混在字符串里的情况算错）；
  * `.ts` 不统计 —— 本仓库里它指的是 Qt 翻译文件（XML），不是 TypeScript。
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import unicodedata
from dataclasses import dataclass, field
from pathlib import Path

# 按「语言族」分组，输出时合并成一张表。
SOURCE_EXTS = {
    # C / C++
    ".h", ".hpp", ".hxx", ".c", ".cc", ".cpp", ".cxx",
    # QML / JS
    ".qml", ".js", ".mjs",
    # 脚本
    ".py", ".ps1", ".sh", ".cmd", ".bat",
    # 构建
    ".cmake", ".pro", ".pri",
}

DOC_EXTS = {".md", ".markdown", ".txt", ".rst"}

# 没有扩展名但属于源码的文件。
EXTRA_NAMES = {"CMakeLists.txt"}

# 与 check_style.py 保持一致的排除口径，另加产物与归档目录。
EXCLUDED_DIRS = {
    ".git", ".vs", ".vscode", ".idea", "__pycache__",
    "build", "x64", "obj", "bin", "Debug", "Release",
    "node_modules", "temp", "out", "dist",
    "release-package", "release-build",
    "archive", "legacy-tests",
}

VENDOR_DIR = "3rdparty"

DEFAULT_ROOTS = ("source", "misc/tests", "misc/CI")


@dataclass
class Stats:
    files: int = 0
    lines: int = 0
    blank: int = 0

    @property
    def code(self) -> int:
        return self.lines - self.blank

    def add(self, lines: int, blank: int) -> None:
        self.files += 1
        self.lines += lines
        self.blank += blank


@dataclass
class Report:
    total: Stats = field(default_factory=Stats)
    by_dir: dict[str, Stats] = field(default_factory=dict)
    by_ext: dict[str, Stats] = field(default_factory=dict)
    largest: list[tuple[int, str]] = field(default_factory=list)


def repo_root() -> Path:
    here = Path(__file__).resolve()
    return here.parents[2]


def relative(path: Path, root: Path) -> str:
    try:
        return path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return path.resolve().as_posix()


def group_of(rel: str) -> str:
    """目录分组取前两层（source/qml、misc/tests），根目录文件记 (root)。"""
    parts = rel.split("/")
    if len(parts) == 1:
        return "(root)"
    if len(parts) == 2:
        return parts[0] if parts[1].count(".") else f"{parts[0]}/{parts[1]}"
    return f"{parts[0]}/{parts[1]}"


def is_excluded(path: Path, root: Path) -> bool:
    try:
        parts = path.resolve().relative_to(root.resolve()).parts
    except ValueError:
        parts = path.resolve().parts
    return any(part in EXCLUDED_DIRS for part in parts)


def wanted(path: Path, exts: set[str]) -> bool:
    if path.name in EXTRA_NAMES:
        return True
    return path.suffix.lower() in exts


def iter_files(paths: list[Path], root: Path, exts: set[str],
               include_vendor: bool) -> list[Path]:
    found: dict[str, Path] = {}
    for path in paths:
        if not path.exists():
            print(f"跳过不存在的路径：{path}", file=sys.stderr)
            continue
        if path.is_file():
            if wanted(path, exts) and not is_excluded(path, root):
                found[str(path.resolve())] = path
            continue
        for item in path.rglob("*"):
            if not item.is_file() or not wanted(item, exts):
                continue
            if is_excluded(item, root):
                continue
            if not include_vendor and VENDOR_DIR in item.parts:
                continue
            found[str(item.resolve())] = item
    return sorted(found.values(), key=lambda item: relative(item, root))


def scan_file(path: Path) -> tuple[int, int]:
    text = path.read_bytes().decode("utf-8", errors="replace")
    lines = text.splitlines()
    blank = sum(1 for line in lines if not line.strip())
    return len(lines), blank


def collect(files: list[Path], root: Path) -> Report:
    report = Report()
    for path in files:
        try:
            lines, blank = scan_file(path)
        except OSError as error:
            print(f"读取失败：{path}（{error}）", file=sys.stderr)
            continue

        rel = relative(path, root)
        report.total.add(lines, blank)
        report.by_dir.setdefault(group_of(rel), Stats()).add(lines, blank)
        # CMakeLists.txt 这类没有扩展名的文件按文件名归类，否则会被算成 .txt
        ext = path.name if path.name in EXTRA_NAMES else (path.suffix.lower() or path.name)
        report.by_ext.setdefault(ext, Stats()).add(lines, blank)
        report.largest.append((lines, rel))
    report.largest.sort(reverse=True)
    return report


def display_width(text: str) -> int:
    """终端/CJK 下的显示宽度：全角字符占 2 列。"""
    return sum(2 if unicodedata.east_asian_width(ch) in ("W", "F") else 1
               for ch in text)


def pad(text: str, width: int, align_left: bool) -> str:
    fill = " " * max(0, width - display_width(text))
    return text + fill if align_left else fill + text


def table(headers: list[str], rows: list[list[str]]) -> str:
    widths = [display_width(header) for header in headers]
    for row in rows:
        for index, cell in enumerate(row):
            widths[index] = max(widths[index], display_width(cell))

    def fmt(row: list[str]) -> str:
        return "  ".join(
            pad(cell, widths[index], index == 0)
            for index, cell in enumerate(row)).rstrip()

    lines = [fmt(headers), fmt(["-" * width for width in widths])]
    lines.extend(fmt(row) for row in rows)
    return "\n".join(lines)


def summary_row(name: str, stats: Stats) -> list[str]:
    return [name, f"{stats.files:,}", f"{stats.lines:,}",
            f"{stats.code:,}", f"{stats.blank:,}"]


def render_text(report: Report, top: int) -> str:
    total = report.total
    out = [
        f"代码行数：{total.lines:,} 行 / {total.files:,} 个文件"
        f"（非空 {total.code:,}，空行 {total.blank:,}）",
        "",
        "按目录：",
        table(["目录", "文件", "总行", "非空", "空行"],
              [summary_row(name, stats)
               for name, stats in sorted(report.by_dir.items(),
                                         key=lambda item: -item[1].lines)]),
        "",
        "按扩展名：",
        table(["扩展名", "文件", "总行", "非空", "空行"],
              [summary_row(name, stats)
               for name, stats in sorted(report.by_ext.items(),
                                         key=lambda item: -item[1].lines)]),
    ]

    if top > 0 and report.largest:
        out.extend(["", f"最大的 {min(top, len(report.largest))} 个文件："])
        out.append(table(
            ["文件", "行数"],
            [[rel, f"{lines:,}"] for lines, rel in report.largest[:top]]))
    return "\n".join(out)


def render_markdown(report: Report, top: int) -> str:
    total = report.total
    out = [
        "### 代码行数",
        "",
        f"**{total.lines:,}** 行 / **{total.files:,}** 个文件"
        f"（非空 {total.code:,}，空行 {total.blank:,}）",
        "",
        "| 目录 | 文件 | 总行 | 非空 | 空行 |",
        "|---|---:|---:|---:|---:|",
    ]
    for name, stats in sorted(report.by_dir.items(), key=lambda item: -item[1].lines):
        out.append(f"| `{name}` | {stats.files:,} | {stats.lines:,} "
                   f"| {stats.code:,} | {stats.blank:,} |")

    out.extend(["", "| 扩展名 | 文件 | 总行 | 非空 | 空行 |", "|---|---:|---:|---:|---:|"])
    for name, stats in sorted(report.by_ext.items(), key=lambda item: -item[1].lines):
        out.append(f"| `{name}` | {stats.files:,} | {stats.lines:,} "
                   f"| {stats.code:,} | {stats.blank:,} |")

    if top > 0 and report.largest:
        out.extend(["", f"**最大的 {min(top, len(report.largest))} 个文件**", "",
                    "| 文件 | 行数 |", "|---|---:|"])
        for lines, rel in report.largest[:top]:
            out.append(f"| `{rel}` | {lines:,} |")
    return "\n".join(out)


def render_json(report: Report) -> str:
    def as_dict(stats: Stats) -> dict[str, int]:
        return {"files": stats.files, "lines": stats.lines,
                "code": stats.code, "blank": stats.blank}

    return json.dumps({
        "total": as_dict(report.total),
        "by_dir": {name: as_dict(stats) for name, stats in report.by_dir.items()},
        "by_ext": {name: as_dict(stats) for name, stats in report.by_ext.items()},
        "largest": [{"path": rel, "lines": lines}
                    for lines, rel in report.largest],
    }, ensure_ascii=False, indent=2)


def write_step_summary(content: str) -> bool:
    """GitHub Actions 会把 job summary 的落盘路径放在这个变量里。"""
    target = os.environ.get("GITHUB_STEP_SUMMARY")
    if not target:
        return False
    try:
        with open(target, "a", encoding="utf-8") as handle:
            handle.write(content + "\n")
    except OSError as error:
        print(f"写 job summary 失败：{error}", file=sys.stderr)
        return False
    return True


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="ULin Hub 代码行数统计（只读）")
    parser.add_argument("paths", nargs="*",
                        help="文件或目录；默认 " + "、".join(DEFAULT_ROOTS))
    parser.add_argument("--docs", action="store_true",
                        help="一并统计 .md/.txt 等文档")
    parser.add_argument("--include-vendor", action="store_true",
                        help="把 source/3rdparty 也算进去（默认排除）")
    parser.add_argument("--json", action="store_true",
                        help="输出 JSON，便于和基线版本对比")
    parser.add_argument("--markdown", action="store_true",
                        help="输出 Markdown（CI 里会自动写 job summary）")
    parser.add_argument("--top", type=int, default=0, metavar="N",
                        help="额外列出最大的 N 个文件")
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    root = repo_root()

    exts = set(SOURCE_EXTS)
    if args.docs:
        exts |= DOC_EXTS

    if args.paths:
        paths = [Path(item) if Path(item).is_absolute() else root / item
                 for item in args.paths]
    else:
        paths = [root / item for item in DEFAULT_ROOTS]

    files = iter_files(paths, root, exts, args.include_vendor)
    if not files:
        print("没有匹配的源文件。")
        return 0

    report = collect(files, root)

    if args.json:
        print(render_json(report))
    elif args.markdown:
        print(render_text(report, args.top))
        write_step_summary(render_markdown(report, args.top))
    else:
        print(render_text(report, args.top))
        if write_step_summary(render_markdown(report, args.top)):
            print("\n（已写入 GitHub job summary）")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
