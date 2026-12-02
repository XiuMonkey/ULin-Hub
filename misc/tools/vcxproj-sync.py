#!/usr/bin/env python3
"""让 .vcxproj 与磁盘上的源文件保持一致。

为什么需要这个：
  CMake 侧用 GLOB_RECURSE 自动收集（source/CMake/CMakeLists.txt），新增 .cpp 不用改
  任何构建文件；.vcxproj 侧是手工列举。忘补一边的后果不对称 —— CMake 构建照常通过，
  VS 构建要么链接期缺符号，要么静默少编一个实现，排查成本远高于加一行。

因此事实源定为磁盘，工具的方向固定为「磁盘 → vcxproj」：
  --check  只比对，CI 用；
  --fix    补齐 / 删除条目，顺带同步 .filters（Filter 就是文件所在目录）。

检查项（cited = 引用完整性，i.e. 该有的都列了）：
  MISSING-UNIT   磁盘上的 .cpp/.c 没进 ClCompile             error    VS 少编一个单元
  MISSING-MOC    带 Q_OBJECT/Q_GADGET/Q_NAMESPACE 的头没进 QtMoc  error 缺 moc，链接期炸
  UNLISTED-HDR   头文件没进 ClInclude                       error   （--allow-unlisted-headers 降为 warning）
  UNREFERENCED   头文件既不在 ClInclude 也不在 QtMoc         error   完全没被工程引用

反向检查（引用了不该引的）：
  STALE          工程里引用的文件在磁盘上不存在              error   直接编不过
  EXTRA-UNIT     列进 ClCompile 但不在本项目扫描范围内        error   VS 会多编，与 CMake 产物不一致
  KIND-MISMATCH  ClCompile 指向 .h / ClInclude 指向 .cpp     error   item 类型与文件种类不符

重复与写法：
  DUPLICATE      同一文件在同一 item 类型里出现多次           error
  DUPLICATE-KIND 同一文件挂在两种以上 item 类型上            error   例外：.cpp 的 ClCompile+QtMoc 只告警
  PATH-STYLE     用 `/` 分隔或含 `..\\` 相对段               warning 工程约定用 `\\`
  CASE-MISMATCH  大小写与磁盘不一致                          warning Windows 能过，跨平台工具会炸
  FILTERS-*      .filters 缺条目 / 孤儿 / 重复 / 缺分组定义   warning 只影响 VS 里的分组显示
  ROOTS-DRIFT    工具的 roots 与 CMake glob 不一致           error   扫描范围本身漂移了

用法：
  python misc/tools/vcxproj-sync.py                       # 检查两个工程
  python misc/tools/vcxproj-sync.py --fix                 # 修 error 项
  python misc/tools/vcxproj-sync.py --fix --fix-headers   # 连未列的头也补上
  python misc/tools/vcxproj-sync.py --project tests       # 只查测试工程
"""

from __future__ import annotations

import argparse
import re
import sys
import uuid
from collections import Counter
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# Qt/moc 认的元对象宏。少了对应头的 QtMoc 条目，VS 构建会在链接期缺 vtable / staticMetaObject。
META_OBJECT = re.compile(r"\b(Q_OBJECT|Q_GADGET|Q_NAMESPACE)\b")
UNIT_EXTS = {".cpp", ".c"}
HEADER_EXTS = {".h", ".hpp"}

# 同一文件挂在多种 item 上时保留谁：能编的优先于只能 moc 的，权重在最后。
KIND_ORDER = ["ClCompile", "QtMoc", "ClInclude"]

ENTRY_RE = re.compile(
    r'^(?P<indent>\s*)<(?!Filter)(?P<kind>ClCompile|ClInclude|QtMoc|ResourceCompile|None'
    r'|QtRcc|QtTranslation)'
    r'\s+Include="(?P<include>[^"]+)"(?P<selfclose>\s*/)?>(?P<rest>.*)$'
)
FILTER_DEF_RE = re.compile(r'^\s*<Filter Include="(?P<name>[^"]+)">')
FILTER_REF_RE = re.compile(r"<Filter>(?P<name>[^<]+)</Filter>")


@dataclass
class Entry:
    kind: str
    include: str          # 原样保留反斜杠
    start: int            # 起始行（0 基）
    end: int              # 结束行（自闭合时 == start）
    # `.filters` 里该条目真实的分组名。这是手写分类（如 `测试用例\跨平台`），
    # 与文件所在目录无关 —— 只有新建条目时才用目录兜底。
    filter: str | None = None


@dataclass
class Project:
    name: str
    vcxproj: Path
    filters: Path
    # (仓库内的目录, vcxproj 内的路径前缀)；一律递归
    roots: list[tuple[str, str]]
    # 允许的额外引用前缀（测试工程会把 source 的编译单元拉进来，它们不属于自己的 roots）
    extra_allow: tuple[str, ...] = ()
    fix_headers: bool = False
    allow_unlisted_headers: bool = False


PROJECTS = [
    Project(
        name="main",
        vcxproj=ROOT / "source" / "ULin Hub.vcxproj",
        filters=ROOT / "source" / "ULin Hub.vcxproj.filters",
        roots=[
            ("source/src/shared", "src\\shared"),
            ("source/src/windows-64", "src\\windows-64"),
            ("source/include/shared", "include\\shared"),
            ("source/include/windows-64", "include\\windows-64"),
            ("source/3rdparty/libvterm/src", "3rdparty\\libvterm\\src"),
            ("source/3rdparty/libvterm/include", "3rdparty\\libvterm\\include"),
        ],
    ),
    Project(
        name="tests",
        vcxproj=ROOT / "misc" / "tests" / "ULin Hub.Tests.vcxproj",
        filters=ROOT / "misc" / "tests" / "ULin Hub.Tests.vcxproj.filters",
        # 只覆盖测试自己的源；它额外引用的 ..\..\source 属于主工程，由主工程那侧负责。
        roots=[
            ("misc/tests/src", "src"),
            ("misc/tests/include", "include"),
        ],
        extra_allow=("..\\..\\source\\",),
    ),
]


@dataclass
class Issue:
    path: str
    kind: str
    severity: str
    include: str
    detail: str


@dataclass
class Report:
    project: Project
    issues: list[Issue] = field(default_factory=list)
    # 待插入 / 待删除，供 --fix 使用
    add: dict[str, list[str]] = field(default_factory=dict)

    def error(self, kind: str, include: str, detail: str) -> None:
        self.issues.append(Issue(self.project.vcxproj.name, kind, "error", include, detail))

    def warn(self, kind: str, include: str, detail: str) -> None:
        self.issues.append(Issue(self.project.vcxproj.name, kind, "warning", include, detail))


# ------------------------------------------------------------------
# 读取工程
# ------------------------------------------------------------------
def read_lines(path: Path) -> list[str]:
    return path.read_text(encoding="utf-8-sig").splitlines()


def write_lines(path: Path, lines: list[str]) -> None:
    """按原文件的 BOM 有无写回 —— 主工程没 BOM、测试工程有，别互相传染。"""
    bom = path.read_bytes().startswith(b"\xef\xbb\xbf")
    body = "\r\n".join(lines)
    if body:
        body += "\r\n"
    path.write_bytes((b"\xef\xbb\xbf" if bom else b"") + body.encode("utf-8"))


def parse_entries(lines: list[str]) -> list[Entry]:
    """解析文件条目。

    两种写法都要认：自闭合的 `<ClCompile Include="x" />`，以及
    `.filters` 里常见的**单行内联** `<ClInclude Include="x"><Filter>d</Filter></ClInclude>`。
    后者闭合标签就在同一行，按"往后找闭合"处理会一路吞掉后面的条目。
    """
    entries: list[Entry] = []
    index = 0
    while index < len(lines):
        match = ENTRY_RE.match(lines[index])
        if not match:
            index += 1
            continue
        kind = match.group("kind")
        closing = f"</{kind}>"
        if match.group("selfclose") or closing in lines[index]:
            end = index
        else:
            end = index + 1
            while end < len(lines) and closing not in lines[end]:
                end += 1
            end = min(end, len(lines) - 1)
        entries.append(Entry(kind=kind, include=match.group("include"), start=index, end=end,
                             filter=entry_filter_of(lines, index, end)))
        index = end + 1
    return entries


def entry_filter_of(lines: list[str], start: int, end: int) -> str | None:
    """取出条目区间内 `<Filter>...</Filter>` 的文本；自闭合条目没有分组，返回 None。"""
    for line in lines[start:end + 1]:
        match = FILTER_REF_RE.search(line)
        if match:
            return match.group("name").strip()
    return None


def scan_disk(project: Project) -> tuple[set[str], set[str]]:
    """返回（相对 vcxproj 的编译单元集合，头文件集合），键用反斜杠。"""
    units: set[str] = set()
    headers: set[str] = set()
    for rel_dir, prefix in project.roots:
        base = ROOT / rel_dir
        if not base.is_dir():
            continue
        for path in base.rglob("*"):
            if path.suffix.lower() in UNIT_EXTS:
                target = units
            elif path.suffix.lower() in HEADER_EXTS:
                target = headers
            else:
                continue
            forward = path.relative_to(base).as_posix()
            target.add(prefix + "\\" + forward.replace("/", "\\"))
    return units, headers


def exists_in_project(project: Project, include: str) -> bool:
    return (project.vcxproj.parent / include.replace("\\", "/")).exists()


def has_meta_object(project: Project, include: str) -> bool:
    path = project.vcxproj.parent / include.replace("\\", "/")
    try:
        return bool(META_OBJECT.search(path.read_text(encoding="utf-8", errors="ignore")))
    except OSError:
        return False


def norm_path(include: str) -> str:
    """归一化用于「是不是同一个文件」的判定。

    统一反斜杠、吃掉 `.`/`..` 段、折叠大小写 —— Windows 的文件系统不区分大小写，
    `src/foo.cpp`、`src\\Foo.cpp`、`src\\..\\src\\foo.cpp` 指向的都是同一个文件。
    真实大小写另由 CASE-MISMATCH 单独比对，避免归一化把这类问题吃掉。
    """
    parts: list[str] = []
    for part in include.replace("/", "\\").split("\\"):
        if part in ("", "."):
            continue
        if part == ".." and parts and parts[-1] != "..":
            parts.pop()
            continue
        parts.append(part.lower())
    return "\\".join(parts)


def disk_case(project: Project, include: str) -> str | None:
    """返回磁盘上的真实相对路径（反斜杠）；文件不存在返回 None。

    `Path.resolve()` 在 Windows 上会返回文件系统的真实大小写，所以拿它比对即可。
    """
    base = project.vcxproj.parent
    path = base / include.replace("\\", "/")
    try:
        return path.resolve().relative_to(base.resolve()).as_posix().replace("/", "\\")
    except (OSError, ValueError):
        return None


def in_scope(project: Project, include: str) -> bool:
    """该引用是否属于本项目的扫描范围（含显式允许的额外前缀）。"""
    # 必须按字符串前缀判定，反复成的绝对路径：include 可能是 `..\..\source\...`
    normalized = include.replace("/", "\\")
    return any(normalized.startswith(prefix) for prefix in project.extra_allow) or any(
        normalized.startswith(prefix + "\\") for _, prefix in project.roots
    )


CMAKE_GLOB_RE = re.compile(
    r'"\$\{ULINHUB_ROOT\}/(?P<dir>[^"*]+)/\*\.(?P<ext>[A-Za-z]+)"')


def cmake_unit_dirs() -> set[str] | None:
    """从 source/CMake/CMakeLists.txt 里解出会被当成编译单元 glob 的目录。

    roots 与 CMake 的 glob 是同一事实源的两种写法，任何一侧单独改动都会让检查失真。
    """
    path = ROOT / "source" / "CMake" / "CMakeLists.txt"
    if not path.exists():
        return None
    text = path.read_text(encoding="utf-8", errors="ignore")
    dirs: set[str] = set()
    for match in CMAKE_GLOB_RE.finditer(text):
        if match.group("ext").lower() not in {"cpp", "c"}:
            continue
        rel = match.group("dir").replace("${ULINHUB_PLATFORM}", "windows-64")
        dirs.add("source/" + rel)
    return dirs


# ------------------------------------------------------------------
# 检查
# ------------------------------------------------------------------
def suffix_of(include: str) -> str:
    """取扩展名。不用 Path —— CI 跑在 Linux 上，posixpath 不认反斜杠。"""
    tail = include.replace("/", "\\").rsplit("\\", 1)[-1]
    dot = tail.rfind(".")
    return tail[dot:].lower() if dot > 0 else ""


def check(project: Project) -> Report:
    report = Report(project=project)
    lines = read_lines(project.vcxproj)
    entries = parse_entries(lines)
    units, headers = scan_disk(project)

    by_kind: dict[str, list[Entry]] = {}
    for entry in entries:
        if entry.kind in SYNC_KINDS:
            by_kind.setdefault(entry.kind, []).append(entry)

    listed_units = {e.include for e in by_kind.get("ClCompile", [])}
    moc = {e.include for e in by_kind.get("QtMoc", [])}
    clinclude = {e.include for e in by_kind.get("ClInclude", [])}

    # 1) 引用完整性：磁盘上该编却没编的
    for include in sorted(units - listed_units):
        report.error("MISSING-UNIT", include, "磁盘有，工程没编（VS 会少一个编译单元）")
        report.add.setdefault("ClCompile", []).append(include)

    # 2) 引用完整性：头文件该挂却没挂的
    for include in sorted(headers):
        if include in moc:
            continue
        meta = has_meta_object(project, include)
        if meta:
            if include in clinclude:
                report.error("MISSING-MOC", include, "带 Q_OBJECT/Q_GADGET，却只进了 ClInclude（缺 moc）")
            else:
                report.error("MISSING-MOC", include, "带 Q_OBJECT/Q_GADGET，工程里没有对应的 QtMoc 条目")
            report.add.setdefault("QtMoc", []).append(include)
            continue
        if include in clinclude:
            continue
        # 既不参与 moc、也没列进 ClInclude：工程完全不知道这个文件存在
        if project.allow_unlisted_headers:
            report.warn("UNREFERENCED", include, "头文件未被工程引用（只影响 VS 中的可见性）")
        else:
            report.error("UNREFERENCED", include,
                         "头文件未被工程引用；确实只是内部头就加 --allow-unlisted-headers")
        if project.fix_headers:
            report.add.setdefault("ClInclude", []).append(include)

    # 3) 反向：引用了不存在 / 超出范围 / 类型不符 / 写法不规范
    seen: dict[tuple[str, str], int] = {}
    by_norm: dict[str, dict[str, list[Entry]]] = {}
    for entry in entries:
        if entry.kind not in SYNC_KINDS:
            continue
        key = (entry.kind, entry.include)
        if key in seen:
            report.error("DUPLICATE", entry.include,
                         f"{entry.kind} 重复列举（第 {seen[key] + 1} 行与第 {entry.start + 1} 行）")
            # 按行号去重时保留第一条，不能走「按路径删」——那会把两条都删掉
            report.add.setdefault("__dup__", []).append(entry.include)
            continue
        seen[key] = entry.start
        by_norm.setdefault(norm_path(entry.include), {}).setdefault(entry.kind, []).append(entry)

        suffix = suffix_of(entry.include)

        # item 类型要和文件种类对得上
        if entry.kind == "ClCompile" and suffix in HEADER_EXTS:
            report.error("KIND-MISMATCH", entry.include, "ClCompile 指向头文件（不会被编译）")
        elif entry.kind == "ClInclude" and suffix in UNIT_EXTS:
            report.error("KIND-MISMATCH", entry.include, "ClInclude 指向编译单元（不会被编译）")

        if not exists_in_project(project, entry.include):
            report.error("STALE", entry.include, "工程里引用了不存在的文件")
            report.add.setdefault("__stale__", []).append(entry.include)
            continue

        # 在本工程扫描范围之外：CMake 不会编它，VS 编了 → 两边产物不一致
        if entry.kind == "ClCompile" and not in_scope(project, entry.include):
            report.error("EXTRA-UNIT", entry.include,
                         "不在本工程的扫描范围内（CMake 不会编它，两套构建会分叉）")

        actual = disk_case(project, entry.include)
        if actual and actual != entry.include:
            report.warn("CASE-MISMATCH", entry.include, f"磁盘上的实际写法是 {actual}")

        # 工程约定：反斜杠分隔；除显式允许的前缀（测试工程引用 source）外不写 `..` 相对段。
        # 超范围的引用已经由 EXTRA-UNIT 报过，这里不再叠一条写法告警。
        if in_scope(project, entry.include):
            exempt = any(entry.include.startswith(p) for p in project.extra_allow)
            if "/" in entry.include:
                report.warn("PATH-STYLE", entry.include, "用 `/` 分隔，工程约定是 `\\`")
            elif not exempt and any(part == ".." for part in entry.include.split("\\")):
                report.warn("PATH-STYLE", entry.include, "含 `..` 相对段，建议用工程内相对路径")

    # 4) 同一文件挂在多种 item 类型上（归一化后判定，斜杠/大小写/相对段都能识别）
    for norm, kinds in sorted(by_norm.items()):
        if len(kinds) < 2:
            continue
        include = kinds[sorted(kinds)[0]][0].include
        combo = set(kinds)
        suffix = suffix_of(include)
        if combo == {"ClCompile", "QtMoc"} and suffix in UNIT_EXTS:
            # Q_OBJECT 写在 .cpp 里是合法用法：既要编，也要 moc
            report.warn("DUPLICATE-KIND", include,
                        "同一 .cpp 同时挂 ClCompile 与 QtMoc（仅 Q_OBJECT 写在实现里时需要）")
            continue
        # 头文件优先保 QtMoc（它才产生 moc 产物），编译单元优先保 ClCompile
        order = ["QtMoc", "ClInclude", "ClCompile"] if suffix in HEADER_EXTS else KIND_ORDER
        keep = min(combo, key=lambda kind: order.index(kind))
        report.error("DUPLICATE-KIND", include,
                     f"同一文件同时挂在 {'、'.join(sorted(combo))} 上（应只保留 {keep}）")
        for kind in combo - {keep}:
            report.add.setdefault("__dedupe__", []).append(f"{kind}\t{include}")

    # 5) .filters 的条目集合与分组定义（只影响 VS 里的分组显示，不阻断构建）
    if project.filters.exists():
        flines = read_lines(project.filters)
        fentries = parse_entries(flines)
        wanted = {(e.kind, e.include) for e in entries if e.kind in SYNC_KINDS}
        have_list = [(e.kind, e.include) for e in fentries if e.kind in SYNC_KINDS]
        have = set(have_list)
        for kind, include in sorted(wanted - have):
            report.warn("FILTERS-MISS", include, f"{kind} 没有 filters 条目（VS 里会落到根节点）")
        for kind, include in sorted(have - wanted):
            report.warn("FILTERS-ORPHAN", include, f"filters 里的 {kind} 在工程里已不存在")
        for (kind, include), count in sorted(Counter(have_list).items()):
            if count > 1:
                report.warn("FILTERS-DUP", include, f"{kind} 在 filters 里重复 {count} 次")

        defined = {
            match.group("name")
            for line in flines
            if (match := FILTER_DEF_RE.match(line))
        }
        # 分组名以条目里真实写的 <Filter> 为准（手写分类，不等于所在目录）
        used = {entry.filter for entry in fentries if entry.filter}
        for name in sorted(used - defined):
            report.warn("FILTERS-NODEF", name, "有分组引用但没有 <Filter Include> 定义")
        # 定义过但没有任何条目落在里面的分组（父路径要留着，它撑着子树）
        for name in sorted(defined - with_parents(used)):
            report.warn("FILTERS-EMPTY", name, "分组定义了但没有任何条目使用")

    # 6) 扫描范围本身与 CMake 的 glob 对齐（roots 漂移会让上面所有检查失真）
    if project.name == "main":
        expected = cmake_unit_dirs()
        if expected is not None:
            declared = {rel for rel, _ in project.roots}
            for rel in sorted(expected - declared):
                report.error("ROOTS-DRIFT", rel, "CMake 会 glob 这个目录，工具却没扫 → 其中的文件不会被检查")
            for rel in sorted(declared - expected):
                base = ROOT / rel
                has_units = base.is_dir() and any(
                    p.suffix.lower() in UNIT_EXTS for p in base.rglob("*") if p.is_file())
                if has_units:
                    report.error("ROOTS-DRIFT", rel, "工具扫这个目录的编译单元，CMake 却没 glob → CMake 会漏编")

    return report


# ------------------------------------------------------------------
# 修复
# ------------------------------------------------------------------
def filter_guid(name: str) -> str:
    """同一路径永远得到同一个 GUID，重复跑 --fix 不会改动 filters。"""
    digest = uuid.uuid5(uuid.NAMESPACE_URL, "ulinhub/filter/" + name)
    return "{" + str(digest).upper() + "}"


def entry_filter(include: str) -> str:
    """filters 的分组就是文件所在目录（与现有工程一致）。"""
    return include.rsplit("\\", 1)[0] if "\\" in include else "."


SYNC_KINDS = ("ClCompile", "ClInclude", "QtMoc")


def insert_entries(lines: list[str], kind: str, new_entries: list[str]) -> list[str]:
    """插到同类型最后一条之后；该类型一条都没有时，退到最后一个 </ItemGroup> 之前。"""
    block = [f'    <{kind} Include="{item}" />' for item in new_entries]
    entries = [e for e in parse_entries(lines) if e.kind == kind]
    if entries:
        at = entries[-1].end + 1
    else:
        at = next((index for index, line in enumerate(lines)
                   if "</ItemGroup>" in line), len(lines) - 1)
    return lines[:at] + block + lines[at:]


def dedupe_entries(lines: list[str]) -> list[str]:
    """同一 (item 类型, 归一化路径) 只保留第一条，其余整块删掉。"""
    seen: set[tuple[str, str]] = set()
    drop: set[int] = set()
    for entry in parse_entries(lines):
        key = (entry.kind, norm_path(entry.include))
        if key in seen:
            drop.update(range(entry.start, entry.end + 1))
            continue
        seen.add(key)
    if not drop:
        return lines
    return [line for index, line in enumerate(lines) if index not in drop]


def delete_entries(lines: list[str], pairs: set[tuple[str, str]]) -> list[str]:
    """按归一化路径删除条目 —— 同一文件写成 `src/Foo.cpp` 或 `src\\foo.cpp` 都要能删到。"""
    targets = {(kind, norm_path(include)) for kind, include in pairs}
    drop: set[int] = set()
    for entry in parse_entries(lines):
        if (entry.kind, norm_path(entry.include)) in targets:
            drop.update(range(entry.start, entry.end + 1))
    return [line for index, line in enumerate(lines) if index not in drop]


def ensure_filter_defs(lines: list[str], names: set[str]) -> list[str]:
    """补齐 <Filter Include="目录"> 定义；已存在的原样保留。"""
    existing = {
        match.group("name")
        for line in lines
        if (match := FILTER_DEF_RE.match(line))
    }
    missing = sorted(names - existing)
    if not missing:
        return lines

    block = []
    for name in missing:
        block.extend([
            f'    <Filter Include="{name}">',
            f"      <UniqueIdentifier>{filter_guid(name)}</UniqueIdentifier>",
            "    </Filter>",
        ])

    last = max(
        (index for index, line in enumerate(lines)
         if FILTER_DEF_RE.match(line)),
        default=None,
    )
    if last is None:
        # 没有任何现成定义：放到最后一个 </ItemGroup> 之前。
        at = next((index for index, line in enumerate(lines)
                   if "</ItemGroup>" in line), len(lines) - 1)
        return lines[:at] + block + lines[at:]
    # 找到该 <Filter> 定义的 </Filter> 之后再插
    end = last
    while end < len(lines) and "</Filter>" not in lines[end]:
        end += 1
    return lines[:end + 1] + block + lines[end + 1:]


def with_parents(groups: set[str]) -> set[str]:
    """把 `a\\b\\c` 展开成 a、a\\b、a\\b\\c —— VS 的 filter 是树，父节点不能先删。"""
    out: set[str] = set()
    for group in groups:
        parts = group.split("\\")
        for stop in range(1, len(parts) + 1):
            out.add("\\".join(parts[:stop]))
    return out


def prune_filter_defs(lines: list[str], used: set[str]) -> list[str]:
    """删掉没有任何条目引用的 <Filter Include="..."> 定义（含其实体块）。"""
    keep = with_parents(used)
    drop: set[int] = set()
    for index, line in enumerate(lines):
        match = FILTER_DEF_RE.match(line)
        if not match or match.group("name") in keep:
            continue
        end = index
        while end < len(lines) and "</Filter>" not in lines[end]:
            end += 1
        drop.update(range(index, end + 1))
    return [line for index, line in enumerate(lines) if index not in drop]


def sync_filters(project: Project) -> list[str]:
    """让 .filters 与 vcxproj 的条目集合一致：多余的删、缺的补、分组缺定义就建。

    以 vcxproj 为准而不是以「本轮新增了什么」为准 —— 这样即使上一次同步只跑了一半，
    再跑一次也能收敛，不会留下"vcxproj 有、filters 没有"的中间态。
    """
    if not project.filters.exists():
        return []

    wanted = {
        (entry.kind, entry.include)
        for entry in parse_entries(read_lines(project.vcxproj))
        if entry.kind in SYNC_KINDS
    }
    lines = read_lines(project.filters)

    notes: list[str] = []
    before = len(lines)
    lines = dedupe_entries(lines)
    if len(lines) != before:
        notes.append(f"filters 去重 {before - len(lines)} 行")

    have = {
        (entry.kind, entry.include)
        for entry in parse_entries(lines)
        if entry.kind in SYNC_KINDS
    }

    extra = have - wanted
    if extra:
        lines = delete_entries(lines, extra)
        notes.append(f"filters 删 {len(extra)} 条")

    missing = sorted(wanted - have)
    for kind in SYNC_KINDS:
        items = [include for k, include in missing if k == kind]
        if not items:
            continue
        block = []
        for include in items:
            group = entry_filter(include)
            # 与工程里多数条目一致的单行写法，避免文件被撑长一倍。
            block.append(
                f'    <{kind} Include="{include}"><Filter>{group}</Filter></{kind}>')
        entries = [e for e in parse_entries(lines) if e.kind == kind]
        at = entries[-1].end + 1 if entries else next(
            (index for index, line in enumerate(lines) if "</ItemGroup>" in line), len(lines) - 1)
        lines = lines[:at] + block + lines[at:]
        notes.append(f"filters 补 {len(items)} 条 {kind}")

    # 分组定义按「条目里真实写的 <Filter>」补齐，而不是只看本轮新增了哪些条目，
    # 也不按目录推断 —— 分组是手写分类（`测试用例\跨平台`），和所在目录不是一回事。
    used = {entry.filter for entry in parse_entries(lines) if entry.filter}
    before = len(lines)
    lines = ensure_filter_defs(lines, used)
    if len(lines) != before:
        notes.append(f"新建 {(len(lines) - before) // 3} 个分组")

    # 条目删掉后，它用过的分组定义可能就空了。父路径靠 with_parents 保留，别把子树拆散。
    pruned = prune_filter_defs(lines, used)
    if len(pruned) != len(lines):
        notes.append(f"清理 {len(lines) - len(pruned)} 行空分组")
        lines = pruned
    if len(pruned) != len(lines):
        notes.append(f"清理 {len(lines) - len(pruned)} 行空分组")
        lines = pruned

    if notes:
        write_lines(project.filters, lines)
    return notes


def apply_fix(project: Project, report: Report) -> list[str]:
    touched: list[str] = []
    added = {
        kind: sorted(items)
        for kind, items in report.add.items()
        if not kind.startswith("__") and items
    }
    # 待删除：引用了不存在的文件 + 同一文件挂在多种 item 类型上的多余那条
    doomed: set[tuple[str, str]] = {
        ("ClCompile", include) for include in report.add.get("__stale__", [])
    } | {("ClInclude", include) for include in report.add.get("__stale__", [])} | {
        ("QtMoc", include) for include in report.add.get("__stale__", [])
    }
    for item in report.add.get("__dedupe__", []):
        kind, _, include = item.partition("\t")
        doomed.add((kind, include))

    lines = read_lines(project.vcxproj)
    if report.add.get("__dup__"):
        before = len(lines)
        lines = dedupe_entries(lines)
        touched.append(f"去重 {before - len(lines)} 行")
    if doomed:
        lines = delete_entries(lines, doomed)
        touched.append(f"删除 {len(doomed)} 条无效/重复引用")
    # 补 QtMoc 的头如果原本挂在 ClInclude 上，同类型双挂，一并去掉
    promoted = set(added.get("QtMoc", []))
    if promoted:
        lines = delete_entries(lines, {("ClInclude", include) for include in promoted})
    for kind in SYNC_KINDS:
        items = added.get(kind)
        if items:
            lines = insert_entries(lines, kind, items)
            touched.append(f"补 {len(items)} 条 {kind}")
    if touched:
        write_lines(project.vcxproj, lines)
    filters_notes = sync_filters(project)
    return touched + filters_notes


# ------------------------------------------------------------------
# 入口
# ------------------------------------------------------------------
def parse_args(argv: list[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="对齐 .vcxproj 与磁盘源文件（CMake 侧已是 GLOB，无需维护）"
    )
    parser.add_argument("--project", default="all", choices=["all", "main", "tests"],
                        help="只处理某个工程，默认两个都查")
    parser.add_argument("--fix", action="store_true", help="补齐/删除条目并同步 filters")
    parser.add_argument("--fix-headers", action="store_true",
                        help="连未列入 ClInclude 的头也补上（仅影响 VS 可见性）")
    parser.add_argument("--allow-unlisted-headers", action="store_true",
                        help="未引用的头文件只告警；默认按错误处理，要求工程完整列出")
    parser.add_argument("--summary", action="store_true", help="只输出按规则汇总")
    return parser.parse_args(argv)


def main(argv: list[str]) -> int:
    args = parse_args(argv)
    projects = [p for p in PROJECTS if args.project in ("all", p.name)]
    for project in projects:
        project.fix_headers = args.fix_headers
        project.allow_unlisted_headers = args.allow_unlisted_headers

    errors = 0
    warnings = 0
    for project in projects:
        report = check(project)
        if args.fix and report.issues:
            touched = apply_fix(project, report)
            if touched:
                print(f"{project.vcxproj.name}：{'；'.join(touched)}")
            report = check(project)

        if not report.issues:
            print(f"{project.vcxproj.name}：与磁盘一致（{len(read_lines(project.vcxproj))} 行）")
            continue

        print(f"\n{project.vcxproj.name}")
        if args.summary:
            counts: dict[str, int] = {}
            for issue in report.issues:
                counts[issue.kind] = counts.get(issue.kind, 0) + 1
            for kind in sorted(counts):
                print(f"  {kind:<14} {counts[kind]} 条")
        else:
            for issue in sorted(report.issues, key=lambda i: (i.severity, i.kind, i.include)):
                print(f"  {issue.severity:<7} {issue.kind:<13} {issue.include}")
                print(f"          {issue.detail}")
        errors += sum(1 for i in report.issues if i.severity == "error")
        warnings += sum(1 for i in report.issues if i.severity == "warning")

    if len(projects) > 1:
        print(f"\n检查 {len(projects)} 个工程：{errors} 个错误，{warnings} 个警告。")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
