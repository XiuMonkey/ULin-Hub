#!/usr/bin/env python3
"""ULin Hub 代码规范静态检查。

规则来源：misc/docs/Regulation/CODE-STYLE.md 第 6 节。
默认只报告；加 --fix 时只修「改完不可能改变语义」的规则（F-2 / F-4 / EOL）。

默认检查：
  F-1  函数签名 / 调用跨行（'(' 在行尾，')' 在后续行）
  F-2  连续空行超过 1 行
  C-4  单文件注释密度超出 [10%, 30%]
  C-3  纯注释行夹在连续代码行之间
  F-4  注释符号后缺少空格（//说明）
  EOL  源码行尾与 .gitattributes 不一致

可选：
  F-3  行宽 > 140、C++ 用空格缩进、QML 用 Tab 缩进（--layout）

用法：
  python misc/CI/check_style.py                         # 检查 source/
  python misc/CI/check_style.py source/qml              # 检查目录
  python misc/CI/check_style.py --changed-only          # 只检查本次改动
  python misc/CI/check_style.py --ci                    # 本地提交前 / CI 通用入口
  python misc/CI/check_style.py --fix --changed-only     # 先修再报，修完的样子就是会入库的样子
  python misc/CI/check_style.py --strict --layout       # 告警也当失败
"""

from __future__ import annotations

import argparse
import os
import re
import subprocess
import sys
from dataclasses import dataclass
from pathlib import Path

SOURCE_EXTS = {".h", ".hpp", ".c", ".cc", ".cpp", ".qml"}
EXCLUDED_DIRS = {
    "3rdparty", ".git", "build", "x64", "node_modules", "temp",
    "release-package", "release-build",
}

# .gitattributes 钉成 eol=lf 的扩展名；批处理单独要求 CRLF。
LF_EXTS = {
    ".h", ".hpp", ".c", ".cc", ".cpp",
    ".qml", ".qrc", ".qss", ".ts", ".ui",
    ".json", ".json5", ".md", ".txt",
    ".sh", ".ps1", ".js", ".mjs", ".py",
}
CRLF_EXTS = {".cmd", ".bat"}

# 这些关键字后面的 '(' 属于控制语句，不是函数签名/调用。
CONTROL_KEYWORDS = {
    "if", "for", "while", "switch", "catch", "return",
    "sizeof", "alignof", "decltype", "static_assert",
    "static_cast", "dynamic_cast", "reinterpret_cast", "const_cast",
}

# 这些是"包一个字符串字面量"的调用；长文本按 C++ 相邻字面量续行是常态，
# 不是 F-1 要禁止的参数换行。
STRING_WRAPPER_CALLS = {
    "QStringLiteral", "QLatin1String", "fromUtf8", "fromLatin1",
    "tr", "QT_TR_NOOP", "QT_TRANSLATE_NOOP",
}

# 工具指令按惯例不留空格，不按 F-4 报。
COMMENT_DIRECTIVE = re.compile(
    r"^(NOLINT|clang-format|IWYU|noqa|fallthrough|LINT|lint)\b"
)

# JS/QML 正则字面量的起始位置：这些符号后面出现 '/' 时它是正则，不是注释。
REGEX_PREFIX = frozenset("=([{,:;!?&|+-*%^~<>")
REGEX_KEYWORDS = re.compile(r"\b(?:return|throw|case|typeof|instanceof|in|of|new|delete|void|yield|await)\s*$")

DEFAULT_MIN_DENSITY = 0.10
DEFAULT_MAX_DENSITY = 0.30
DEFAULT_MAX_LINE = 140


@dataclass(frozen=True)
class Issue:
    path: str
    line: int
    rule: str
    severity: str
    message: str


@dataclass
class LineInfo:
    kind: str          # blank / comment / code
    code: str          # 去掉注释与字符串内容后的代码
    comments: list[tuple[int, str]]  # (列号, '//' 后的原文)


class LineScanner:
    """逐行扫描注释与字符串边界，状态跨行保存。"""

    def __init__(self, ext: str):
        self.ext = ext
        self.in_block = False
        self.in_template = False

    def scan(self, line: str) -> LineInfo:
        code_chars: list[str] = []
        comments: list[tuple[int, str]] = []
        code_seen = False
        i = 0
        length = len(line)

        while i < length:
            if self.in_block:
                end = line.find("*/", i)
                if end == -1:
                    code_chars.append(" " * (length - i))
                    i = length
                    break
                code_chars.append(" " * (end + 2 - i))
                self.in_block = False
                i = end + 2
                continue

            if self.in_template:
                code_seen = True
                j = i
                while j < length:
                    if line[j] == "\\":
                        j += 2
                        continue
                    if line[j] == "`":
                        self.in_template = False
                        j += 1
                        break
                    j += 1
                code_chars.append(" " * (j - i))
                i = min(j, length)
                continue

            ch = line[i]

            # JS/QML 正则里的 '//' 是模式的一部分（如 /^https?:\/\//i），不是注释。
            if ch == "/" and self.ext in (".qml", ".js", ".mjs"):
                prefix = "".join(code_chars[:i])
                prev = next((c for c in reversed(prefix) if not c.isspace()), "")
                if prev in REGEX_PREFIX or REGEX_KEYWORDS.search(prefix):
                    j = i + 1
                    in_class = False
                    while j < length:
                        c = line[j]
                        if c == "\\":
                            j += 2
                            continue
                        if c == "[":
                            in_class = True
                        elif c == "]":
                            in_class = False
                        elif c == "/" and not in_class:
                            j += 1
                            while j < length and line[j].isalpha():
                                j += 1
                            break
                        j += 1
                    code_seen = True
                    code_chars.append(" " * (min(j, length) - i))
                    i = min(j, length)
                    continue

            if ch == "/" and i + 1 < length and line[i + 1] == "/":
                comments.append((i, line[i + 2:]))
                code_chars.append(" " * (length - i))
                i = length
                break

            if ch == "/" and i + 1 < length and line[i + 1] == "*":
                end = line.find("*/", i + 2)
                if end == -1:
                    self.in_block = True
                    code_chars.append(" " * (length - i))
                    i = length
                    break
                code_chars.append(" " * (end + 2 - i))
                i = end + 2
                continue

            if ch in ('"', "'"):
                code_seen = True
                j = i + 1
                while j < length:
                    if line[j] == "\\":
                        j += 2
                        continue
                    if line[j] == ch:
                        j += 1
                        break
                    j += 1
                code_chars.append(" " * (j - i))
                i = j
                continue

            if ch == "`" and self.ext in (".qml", ".js", ".mjs"):
                code_seen = True
                self.in_template = True
                code_chars.append(" ")
                i += 1
                continue

            if not ch.isspace():
                code_seen = True
            code_chars.append(ch)
            i += 1

        if not line.strip():
            kind = "blank"
        elif code_seen:
            kind = "code"
        else:
            kind = "comment"

        return LineInfo(kind=kind, code="".join(code_chars), comments=comments)


def repo_root() -> Path:
    here = Path(__file__).resolve()
    try:
        out = subprocess.run(
            ["git", "-C", str(here.parents[2]), "rev-parse", "--show-toplevel"],
            capture_output=True, text=True, check=False,
        )
        if out.returncode == 0 and out.stdout.strip():
            return Path(out.stdout.strip())
    except OSError:
        pass
    return here.parents[2]


def relative(path: Path, root: Path) -> str:
    try:
        return path.resolve().relative_to(root.resolve()).as_posix()
    except ValueError:
        return path.resolve().as_posix()


def is_excluded(path: Path) -> bool:
    return any(part in EXCLUDED_DIRS for part in path.parts)


def iter_files(paths: list[Path], root: Path) -> list[Path]:
    found: dict[str, Path] = {}
    for path in paths:
        if path.is_file():
            if path.suffix.lower() in SOURCE_EXTS and not is_excluded(path):
                found[str(path.resolve())] = path
            continue
        if not path.is_dir():
            print(f"跳过不存在的路径：{path}", file=sys.stderr)
            continue
        for item in path.rglob("*"):
            if not item.is_file():
                continue
            if item.suffix.lower() not in SOURCE_EXTS:
                continue
            if is_excluded(item):
                continue
            found[str(item.resolve())] = item
    return sorted(found.values(), key=lambda p: relative(p, root))


def git(root: Path, *args: str) -> str | None:
    try:
        out = subprocess.run(
            ["git", "-C", str(root), *args],
            capture_output=True, text=True, check=False,
        )
    except OSError:
        return None
    if out.returncode != 0:
        return None
    return out.stdout


def resolve_base(root: Path, explicit: str | None) -> str | None:
    candidates: list[str] = []
    if explicit and set(explicit) != {"0"}:
        candidates.append(explicit)
    base_ref = os.environ.get("GITHUB_BASE_REF")
    if base_ref:
        candidates.extend([f"origin/{base_ref}", base_ref])
    for candidate in candidates:
        if candidate and git(root, "rev-parse", "--verify", "--quiet", candidate):
            return candidate
    return None


def apply_ci_defaults(args: argparse.Namespace, root: Path) -> None:
    """把 --ci 展开成具体的基线选择。

    一条命令在本地和 CI 上都成立：
      * CI（有 BASE_SHA / GITHUB_ACTIONS）→ 比较本次推送 / PR 的改动；
      * 本地 → 比较工作区与索引里的改动（提交前就该看这些）；
      * 两边都取不到基线时 → 全量检查，但只报告不阻断。
    """
    args.summary = True

    explicit = args.base or os.environ.get("BASE_SHA", "")
    in_ci = bool(os.environ.get("GITHUB_ACTIONS")) or bool(os.environ.get("BASE_SHA"))
    base = resolve_base(root, explicit or None)

    if args.base and not base:
        print(f"指定的基线不存在：{args.base}", file=sys.stderr)

    if base:
        args.changed_only = True
        args.base = base
        print(f"规范检查基线：{base}")
        return
    if not in_ci:
        args.changed_only = True
        print("规范检查基线：工作区 / 索引改动")
        return
    if git(root, "rev-parse", "--verify", "--quiet", "HEAD^"):
        args.changed_only = True
        args.base = "HEAD^"
        print("规范检查基线：HEAD^（未取到 BASE_SHA）")
        return
    args.report_only = True
    print("没有可用的 git 基线：退回全量检查，只报告不阻断。")


def changed_files(root: Path, base: str | None) -> list[Path] | None:
    names: set[str] = set()

    if base:
        diff = git(root, "diff", "--name-only", "--diff-filter=ACMR", f"{base}...HEAD")
        if diff is None:
            diff = git(root, "diff", "--name-only", "--diff-filter=ACMR", base, "HEAD")
        if diff is None:
            # 浅克隆 / base 不在本地时的兜底：PR 的 HEAD 通常是 merge commit。
            diff = git(root, "diff", "--name-only", "--diff-filter=ACMR", "HEAD^", "HEAD")
        if diff:
            names.update(line.strip() for line in diff.splitlines() if line.strip())
    else:
        for args in (
            ("diff", "--name-only", "--diff-filter=ACMR"),
            ("diff", "--cached", "--name-only", "--diff-filter=ACMR"),
            ("ls-files", "--others", "--exclude-standard"),
        ):
            out = git(root, *args)
            if out:
                names.update(line.strip() for line in out.splitlines() if line.strip())

    result = []
    for name in sorted(names):
        path = root / name
        if path.is_file() and path.suffix.lower() in SOURCE_EXTS and not is_excluded(path):
            result.append(path)
    return result


HUNK_RE = re.compile(r"^@@ -\d+(?:,\d+)? \+(\d+)(?:,(\d+))? @@")


def added_ranges(root: Path, base: str | None, rel: str) -> set[tuple[int, int]] | None:
    """返回改动新增的行区间；None 表示无法按行过滤（新文件/无 diff）。"""
    diffs: list[str] = []
    if base:
        out = git(root, "diff", "--unified=0", "--no-color", f"{base}...HEAD", "--", rel)
        if out is None:
            out = git(root, "diff", "--unified=0", "--no-color", base, "HEAD", "--", rel)
        if out:
            diffs.append(out)
    else:
        for args in (
            ("diff", "--unified=0", "--no-color", "--", rel),
            ("diff", "--cached", "--unified=0", "--no-color", "--", rel),
        ):
            out = git(root, *args)
            if out:
                diffs.append(out)

    if not diffs:
        return None

    ranges: set[tuple[int, int]] = set()
    for text in diffs:
        for line in text.splitlines():
            match = HUNK_RE.match(line)
            if not match:
                continue
            start = int(match.group(1))
            count = int(match.group(2) or "1")
            if count > 0:
                ranges.add((start, start + count - 1))
    return ranges


def read_text(path: Path) -> str | None:
    data = path.read_bytes()
    if data.startswith(b"\xef\xbb\xbf"):
        data = data[3:]
    try:
        return data.decode("utf-8")
    except UnicodeDecodeError:
        return None


def eol_bytes(path: Path, root: Path, rel: str) -> bytes | None:
    """优先读 git 索引内容：CI 校验的是将入库的字节，不是本地 checkout 的换行。

    未跟踪文件返回 None —— Git 会在 add 时按 .gitattributes 归一，不应按工作区报错。
    """
    try:
        out = subprocess.run(
            ["git", "-C", str(root), "show", f":{rel}"],
            capture_output=True, check=False,
        )
    except OSError:
        return None
    if out.returncode == 0:
        return out.stdout
    return None


def check_eol(path: Path, data: bytes, rel: str) -> list[Issue]:
    ext = path.suffix.lower()
    issues: list[Issue] = []

    if ext in LF_EXTS:
        index = data.find(b"\r")
        if index != -1:
            line = data[:index].count(b"\n") + 1
            issues.append(Issue(rel, line, "EOL", "error",
                                "行尾应为 LF（.gitattributes 已钉 eol=lf），发现 CR"))
    elif ext in CRLF_EXTS:
        for match in re.finditer(rb"(?<!\r)\n", data):
            line = data[:match.start()].count(b"\n") + 1
            issues.append(Issue(rel, line, "EOL", "error",
                                "批处理文件行尾应为 CRLF，发现单独的 LF"))
            break
        for match in re.finditer(rb"\r(?!\n)", data):
            line = data[:match.start()].count(b"\n") + 1
            issues.append(Issue(rel, line, "EOL", "error",
                                "批处理文件行尾应为 CRLF，发现单独的 CR"))
            break

    return issues


def check_f1(infos: list[LineInfo], lines: list[str], rel: str) -> list[Issue]:
    issues: list[Issue] = []
    for index, info in enumerate(infos):
        code = info.code.rstrip()
        if not code or code.startswith("#") or not code.endswith("("):
            continue
        match = re.search(r"([A-Za-z_]\w*)\s*\($", code)
        if not match:
            continue
        token = match.group(1)
        if token in CONTROL_KEYWORDS or token in STRING_WRAPPER_CALLS:
            continue
        # 首个参数是跨行字符串字面量：长文本续行不是参数换行，放行。
        following = next((lines[j] for j in range(index + 1, len(lines))
                          if lines[j].strip()), "")
        if following.lstrip().startswith(('"', "'")):
            continue
        issues.append(Issue(rel, index + 1, "F-1", "error",
                            "函数签名/调用跨行：'(' 在行尾，')' 未在同一行"))
    return issues


def check_f2(infos: list[LineInfo], rel: str) -> list[Issue]:
    issues: list[Issue] = []
    run_start: int | None = None
    for index, info in enumerate(infos):
        if info.kind == "blank":
            if run_start is None:
                run_start = index
            elif index - run_start + 1 == 2:
                issues.append(Issue(rel, index + 1, "F-2", "error",
                                    "连续空行超过 1 行"))
        else:
            run_start = None
    return issues


def check_c4(infos: list[LineInfo], rel: str, ext: str,
             min_density: float, max_density: float) -> list[Issue]:
    comments = sum(1 for info in infos if info.kind == "comment")
    code = sum(1 for info in infos if info.kind == "code")
    total = comments + code
    if total == 0:
        return []
    density = comments / total
    if density < min_density:
        # 纯声明头文件允许低于下限（CODE-STYLE.md C-4 豁免）。
        if ext == ".h":
            return []
        return [Issue(rel, 1, "C-4", "warning",
                      f"注释密度 {density:.1%}（{comments} 注释 / {code} 代码），低于 {min_density:.0%}")]
    if density > max_density:
        return [Issue(rel, 1, "C-4", "warning",
                      f"注释密度 {density:.1%}（{comments} 注释 / {code} 代码），高于 {max_density:.0%}")]
    return []


def is_structural(info: LineInfo) -> bool:
    code = info.code.strip()
    if not code:
        return True
    if code in {"{", "}", "};", ");", ",", "public:", "private:", "protected:",
                "signals:", "slots:", "Q_SIGNALS:", "Q_SLOTS:"}:
        return True
    if re.fullmatch(r"[{}();,]+", code):
        return True
    if code.endswith("{"):
        return True
    return False


def check_c3(infos: list[LineInfo], rel: str) -> list[Issue]:
    issues: list[Issue] = []
    total = len(infos)
    index = 0
    while index < total:
        if infos[index].kind != "comment":
            index += 1
            continue
        start = index
        while index < total and infos[index].kind == "comment":
            index += 1
        end = index - 1
        if start == 0 or end + 1 >= total:
            continue
        before = infos[start - 1]
        after = infos[end + 1]
        if before.kind != "code" or after.kind != "code":
            continue
        if is_structural(before) or is_structural(after):
            continue
        issues.append(Issue(rel, start + 1, "C-3", "warning",
                            "纯注释行夹在连续代码行之间（应上移为块首注释或删除）"))
    return issues


def check_f3(path: Path, lines: list[str], rel: str, max_line: int) -> list[Issue]:
    issues: list[Issue] = []
    ext = path.suffix.lower()
    for index, line in enumerate(lines):
        if len(line.expandtabs(4)) > max_line:
            issues.append(Issue(rel, index + 1, "F-3", "warning",
                                f"行宽 {len(line.expandtabs(4))} > {max_line}"))
        leading = re.match(r"^([ \t]+)\S", line)
        if not leading:
            continue
        prefix = leading.group(1)
        if ext in {".h", ".hpp", ".c", ".cc", ".cpp"}:
            if " " in prefix and "\t" not in prefix:
                issues.append(Issue(rel, index + 1, "F-3", "warning",
                                    "C++ 缩进应使用 Tab，发现空格缩进"))
        elif ext == ".qml":
            if "\t" in prefix:
                issues.append(Issue(rel, index + 1, "F-3", "warning",
                                    "QML 缩进应使用 4 空格，发现 Tab"))
    return issues


def comment_needs_space(body: str) -> bool:
    """`//` 之后是否缺那 1 个空格。

    check_f4 与 --fix 共用同一判定，避免"报告说缺、修的时候判成不缺"。
    """
    if not body:
        return False
    if body[0] in (" ", "\t"):
        return False
    if body.startswith(("/", "!", "<")):
        return False
    return not COMMENT_DIRECTIVE.match(body)


def check_f4(infos: list[LineInfo], rel: str) -> list[Issue]:
    issues: list[Issue] = []
    for index, info in enumerate(infos):
        for _column, body in info.comments:
            if comment_needs_space(body):
                issues.append(Issue(rel, index + 1, "F-4", "warning",
                                    "注释符号后应保留 1 个空格：// 说明"))
    return issues


def check_file(path: Path, root: Path, args: argparse.Namespace,
               ranges: set[tuple[int, int]] | None = None) -> list[Issue]:
    rel = relative(path, root)
    issues: list[Issue] = []

    if args.eol:
        eol_data = eol_bytes(path, root, rel)
        if eol_data is not None:
            issues.extend(check_eol(path, eol_data, rel))

    text = read_text(path)
    if text is None:
        issues.append(Issue(rel, 1, "IO", "error", "文件不是有效的 UTF-8"))
        return issues

    lines = text.splitlines()
    scanner = LineScanner(path.suffix.lower())
    infos = [scanner.scan(line) for line in lines]

    issues.extend(check_f1(infos, lines, rel))
    issues.extend(check_f2(infos, rel))
    issues.extend(check_c4(infos, rel, path.suffix.lower(),
                           args.min_density, args.max_density))
    issues.extend(check_c3(infos, rel))
    issues.extend(check_f4(infos, rel))
    if args.layout:
        issues.extend(check_f3(path, lines, rel, args.max_line))

    if ranges is not None:
        file_level = {"C-4", "EOL", "IO"}
        issues = [
            issue for issue in issues
            if issue.rule in file_level
            or any(start <= issue.line <= end for start, end in ranges)
        ]

    return issues


# ------------------------------------------------------------------
# 自动修复
# ------------------------------------------------------------------
# 只收"改完不可能改变语义"的规则：
#   F-2  连续空行 → 折叠成 1 行
#   F-4  //说明   → // 说明
#   EOL  行尾     → 按 .gitattributes 归一
# 其余规则（F-1 跨行签名、F-3 行宽/缩进、C-3 注释位置、C-4 注释密度）
# 要么需要重新排版、要么需要判断"注释该不该留"，交给人和格式化工具。
FIXABLE_RULES = {"F-2", "F-4", "EOL"}
MAX_FIX_PASSES = 5


def desired_newline(path: Path, data: bytes) -> str:
    ext = path.suffix.lower()
    if ext in CRLF_EXTS:
        return "\r\n"
    if ext in LF_EXTS:
        return "\n"
    return "\r\n" if data.count(b"\r\n") else "\n"


def split_for_fix(text: str) -> tuple[list[str], bool]:
    """切行并记住"原文是否以换行结尾"，写回时原样保留。"""
    return text.splitlines(), text.endswith(("\n", "\r"))


def apply_line_fixes(lines: list[str], infos: list[LineInfo],
                     issues: list[Issue]) -> tuple[list[str], set[str]]:
    """按报告的行号修 F-2 / F-4；返回新行与命中过的规则。

    行号来自本轮扫描，所以一轮只动一类问题，多轮由调用方循环。
    """
    applied: set[str] = set()
    drop: set[int] = set()
    spacing: set[int] = set()
    for issue in issues:
        index = issue.line - 1
        if not 0 <= index < len(lines):
            continue
        if issue.rule == "F-2":
            drop.add(index)
            applied.add("F-2")
        elif issue.rule == "F-4":
            spacing.add(index)
            applied.add("F-4")

    for index in spacing:
        line = lines[index]
        inserts = [
            column + 2
            for column, body in infos[index].comments
            if comment_needs_space(body)
        ]
        # 从右往左插，避免前面的插入把后面的列号挤偏。
        for column in sorted(inserts, reverse=True):
            line = line[:column] + " " + line[column:]
        lines[index] = line

    if drop:
        lines = [line for index, line in enumerate(lines) if index not in drop]
    return lines, applied


def fix_file(path: Path, root: Path, args: argparse.Namespace,
             ranges: set[tuple[int, int]] | None = None) -> tuple[list[Issue], set[str]]:
    """就地修复能修的，返回（修完后仍存在的问题，修过的规则集合）。"""
    applied: set[str] = set()

    for _ in range(MAX_FIX_PASSES):
        issues = check_file(path, root, args, ranges)
        fixable = [issue for issue in issues if issue.rule in FIXABLE_RULES]
        if not fixable:
            break

        data = path.read_bytes()
        bom = data.startswith(b"\xef\xbb\xbf")
        text = read_text(path)
        if text is None:
            break

        lines, trailing = split_for_fix(text)
        scanner = LineScanner(path.suffix.lower())
        infos = [scanner.scan(line) for line in lines]

        eol = any(issue.rule == "EOL" for issue in fixable)
        lines, line_rules = apply_line_fixes(lines, infos, fixable)
        applied |= line_rules

        newline = desired_newline(path, data)
        body = newline.join(lines) + (newline if trailing and lines else "")
        out = body.encode("utf-8")
        if bom:
            out = b"\xef\xbb\xbf" + out
        # 工作区已经是对的（比如 EOL 只是索引里的旧字节）时不再写，避免空转。
        if out == data:
            if eol:
                applied.add("EOL")
                print(f"{relative(path, root)}：EOL 问题在 git 索引里，"
                      f"跑一次 `git add --renormalize .` 再复查")
            break
        path.write_bytes(out)
        if eol:
            applied.add("EOL")

    return check_file(path, root, args, ranges), applied


def print_report(issues: list[Issue], files: int, summary: bool = False) -> tuple[int, int]:
    issues = sorted(issues, key=lambda item: (item.path, item.line, item.rule))
    errors = [item for item in issues if item.severity == "error"]
    warnings = [item for item in issues if item.severity == "warning"]

    if summary:
        if errors:
            print("错误：")
            current = None
            for item in errors:
                if item.path != current:
                    current = item.path
                    print(current)
                print(f"  {item.line:>5}  {item.rule:<4}  {item.message}")
            print()
        if warnings:
            counts: dict[str, int] = {}
            for item in warnings:
                counts[item.rule] = counts.get(item.rule, 0) + 1
            print("警告汇总：")
            for rule in sorted(counts):
                print(f"  {rule:<4}  {counts[rule]} 条")
            print()
    else:
        by_file: dict[str, list[Issue]] = {}
        for issue in issues:
            by_file.setdefault(issue.path, []).append(issue)
        for path, items in by_file.items():
            print(path)
            for item in items:
                print(f"  {item.line:>5}  {item.severity:<7}  {item.rule:<4}  {item.message}")
        if issues:
            print()

    print(f"检查 {files} 个文件：{len(errors)} 个错误，{len(warnings)} 个警告。")
    return len(errors), len(warnings)


def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="ULin Hub 代码规范静态检查（CODE-STYLE.md）"
    )
    parser.add_argument("paths", nargs="*", help="文件或目录；默认 source/")
    parser.add_argument("--changed-only", action="store_true",
                        help="只检查相对基线改动的文件")
    parser.add_argument("--base", default=None,
                        help="git 基线（默认读 BASE_SHA / GITHUB_BASE_REF，其次 HEAD^）")
    parser.add_argument("--ci", action="store_true",
                        help="本地提交前 / CI 通用入口：自动选基线并启用 --summary")
    parser.add_argument("--strict", action="store_true",
                        help="警告也返回非零退出码")
    parser.add_argument("--report-only", action="store_true",
                        help="只报告，始终返回 0")
    parser.add_argument("--summary", action="store_true",
                        help="错误逐条列出，警告只输出按规则汇总")
    parser.add_argument("--fix", action="store_true",
                        help="就地修复可机械修的规则（F-2 连续空行、F-4 注释空格、EOL 行尾）")
    parser.add_argument("--layout", action="store_true",
                        help="同时检查 F-3 行宽/缩进")
    parser.add_argument("--no-eol", dest="eol", action="store_false",
                        help="跳过行尾检查")
    parser.add_argument("--min-density", type=float, default=DEFAULT_MIN_DENSITY,
                        help="注释密度下限，默认 0.10")
    parser.add_argument("--max-density", type=float, default=DEFAULT_MAX_DENSITY,
                        help="注释密度上限，默认 0.30")
    parser.add_argument("--max-line", type=int, default=DEFAULT_MAX_LINE,
                        help="F-3 行宽上限，默认 140")
    parser.set_defaults(eol=True)
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    root = repo_root()
    ranges_by_file: dict[Path, set[tuple[int, int]] | None] = {}

    if args.ci:
        apply_ci_defaults(args, root)

    if args.changed_only:
        base = resolve_base(root, args.base)
        files = changed_files(root, base) or []
        if not files:
            print("没有需要检查的变更文件。")
            return 0
        for path in files:
            ranges_by_file[path] = added_ranges(root, base, relative(path, root))
    else:
        paths = [Path(item) for item in args.paths] if args.paths else [root / "source"]
        files = iter_files(paths, root)

    if not files:
        print("没有匹配的源文件。")
        return 0

    all_issues: list[Issue] = []
    fixed: list[tuple[str, set[str]]] = []
    for path in files:
        if args.fix:
            remaining, applied = fix_file(path, root, args, ranges_by_file.get(path))
            if applied:
                fixed.append((relative(path, root), applied))
            all_issues.extend(remaining)
        else:
            all_issues.extend(check_file(path, root, args, ranges_by_file.get(path)))

    if fixed:
        print(f"已自动修复 {len(fixed)} 个文件：")
        for rel, rules in sorted(fixed):
            print(f"  {rel}  ({'、'.join(sorted(rules))})")
        print()

    errors, warnings = print_report(all_issues, len(files), args.summary)

    if errors:
        if not args.fix:
            auto = sorted({issue.rule for issue in all_issues
                           if issue.severity == "error" and issue.rule in FIXABLE_RULES})
            if auto:
                print(f"可自动修复：{'、'.join(auto)} —— 重跑时加 --fix")
        manual = sorted({issue.rule for issue in all_issues
                         if issue.severity == "error" and issue.rule not in FIXABLE_RULES})
        if manual:
            print(f"需人工处理（--fix 不覆盖）：{'、'.join(manual)}")
    if args.report_only:
        return 0
    if errors:
        return 1
    if args.strict and warnings:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
