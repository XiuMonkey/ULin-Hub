#!/usr/bin/env python3
"""注释与格式静态检查（对应 CODE-STYLE.md 第 6 节）。

检查项：F-1 多行函数签名/调用、F-2 连续空行、C-4 注释密度、C-3 注释切断代码。
只报告，不修改。退出码：0 无问题，1 有问题。

用法：
    python check_comments.py <文件或目录> [更多路径...]
    python check_comments.py --density source/src
"""
import os
import re
import sys

EXT = ('.h', '.cpp', '.qml')
SKIP_DIRS = {'3rdparty', 'build', 'x64', 'Debug', 'Release', '.git', 'temp'}


def collect(paths):
    files = []
    for p in paths:
        if os.path.isfile(p):
            files.append(p)
        elif os.path.isdir(p):
            for dp, dn, fn in os.walk(p):
                dn[:] = [d for d in dn if d not in SKIP_DIRS]
                for f in fn:
                    if f.endswith(EXT):
                        files.append(os.path.join(dp, f))
    return files


def is_comment(line):
    s = line.strip()
    return s.startswith('//') or s.startswith('/*') or s.startswith('*')


def check(path, density_only=False):
    issues = []
    with open(path, encoding='utf-8', errors='replace', newline='') as fh:
        raw = fh.read()
    lines = raw.splitlines()

    # C-4 注释密度（纯声明头文件豁免）
    pure = sum(1 for l in lines if l.strip() and is_comment(l))
    code = sum(1 for l in lines if l.strip() and not is_comment(l))
    total = pure + code
    if total >= 20:
        d = pure / total
        decl_only = path.endswith('.h') and code < 20
        if not decl_only and not (0.10 <= d <= 0.30):
            issues.append(f'C-4 注释密度 {d:.1%} ({pure}/{total}) 超出 [10%,30%]')

    if density_only:
        return issues

    # F-1 括号行尾（多行签名/调用）
    for i, line in enumerate(lines, 1):
        s = line.rstrip()
        if s.endswith('(') and not s.lstrip().startswith('//'):
            issues.append(f'F-1 多行签名/调用：第 {i} 行括号行尾')

    # F-2 连续空行 > 1
    run = 0
    for i, line in enumerate(lines, 1):
        if not line.strip():
            run += 1
            if run > 1:
                issues.append(f'F-2 连续空行：第 {i} 行')
        else:
            run = 0

    # C-3 纯注释行夹在同缩进的连续声明/赋值之间（块首说明不算）
    def stmt(line):
        s = line.strip()
        return (s.startswith('property ') or re.match(r'\w+(?:\.\w+)*\s*[:=]', s)) and not s.startswith('//')

    for i in range(1, len(lines) - 1):
        if not is_comment(lines[i]):
            continue
        prev, nxt = lines[i - 1], lines[i + 1]
        if not (stmt(prev) and stmt(nxt)):
            continue
        if len(prev) - len(prev.lstrip()) != len(nxt) - len(nxt.lstrip()):
            continue
        issues.append(f'C-3 注释切断连续声明：第 {i + 1} 行')
    return issues


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__)
        return 2
    density_only = '--density' in args
    args = [a for a in args if a != '--density']
    files = collect(args)
    bad = 0
    for p in files:
        issues = check(p, density_only)
        if issues:
            bad += 1
            print(p)
            for it in issues:
                print(f'  {it}')
    print(f'\n检查 {len(files)} 个文件，{bad} 个有问题。')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main())
