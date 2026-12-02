#!/usr/bin/env python3
"""生成 assets/resources/config/highlight-rules.json（语法高亮规则）。

为什么用生成器而不是手改 JSON：
  * 规则结构高度重复（注释 / 字符串 / 常量 / 关键字 / 类型 / 内置 / 函数调用 / 成员 / 数字），
    每个语言只是"词表不同"；手写 40 个语言 × 12 条要改 500 次，生成器只写词表。
  * 角色（不是颜色）统一走 PALETTE，具体色值由主题包按亮暗分别给，规则文件与配色解耦。
  * 引擎是"最早匹配、同位置最长者胜"的单层贪心扫描（见 CodeHighlighter.cpp），
    规则的相对顺序不影响结果（只影响同起点时的长度比较），所以按类别排序即可。

用法（只需 Python 3.8+，无第三方依赖）：
  python misc/tools/gen-highlight-rules.py            # 重新生成
  python misc/tools/gen-highlight-rules.py --check    # 只校验产物是否与脚本一致（CI 用）
产物：assets/resources/config/highlight-rules.json（编进 qrc，改完要重编）

⚠️ 正则用 PCRE2 语法（QRegularExpression）。避免 `^`（默认不 multiline，只会命中整串开头），
   需要行首语义时用 `(?:^|\\n)`。也避免任何可能导致灾难性回溯的嵌套量词 —— 代码是流式到达的，
   规则每帧都会在"半截代码"上重跑一次。
"""

from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
TARGET = ROOT / "assets" / "resources" / "config" / "highlight-rules.json"

# ── 角色（不是颜色！）────────────────────────────────────────────────────────
# 规则里只写"这一段是什么"（角色），具体色值由**主题包**给：
#   theme-light.json / theme-dark.json 的 syntaxKeyword / syntaxString / … 八个键。
# 这样亮暗各一套、风格包可覆盖、换肤立刻生效，规则文件本身与配色完全解耦。
#
# 角色 -> 官方 Shiki token（本版取的值见主题包，来源见右侧注释）：
#   keyword  --shiki-token-keyword        （light #d6336c / dark #faa2c1）
#   string   --shiki-token-string         （light #2f9e44 / dark #69db7c）
#   comment  --shiki-token-comment        （light #868e96 / dark #adb5bd）
#   constant --shiki-token-constant（数字/常量/类型；light #1c7ed6 / dark #4dabf7）
#   function --shiki-token-function（函数/调用/内建；light #6741d9 / dark #b197fc）
#   variable --shiki-token-parameter 家族（变量/成员/键名；light #e8590c / dark #ffa94d）
#   attr     --dsw-static-amber（装饰器/注解/预处理/指令；light #dd8629 / dark #f7ad31）
#   punct    --shiki-token-punctuation    （行首记号/标点；light #495057 / dark #ced4da）
PALETTE = {
    "keyword": "keyword",
    "string": "string",
    "comment": "comment",
    "constant": "constant",
    "function": "function",
    "variable": "variable",
    # 装饰器 / 注解 / 预处理 / 指令归到 keyword：官方没有独立的装饰器色，
    # 而 amber 与 variable 的橙太近（light #dd8629 vs #e8590c），拆开反而分不清。
    "attr": "keyword",
    "punct": "punct",
}

# ── 复用片段 ────────────────────────────────────────────────────────────────
# 一律用 raw string：这里写的就是最终落进 JSON 的正则文本，不存在二次转义。
DQ = r'(?:[^"\\\n]|\\.)*'          # 双引号字符串体（不跨行）
SQ = r"(?:[^'\\\n]|\\.)*"          # 单引号字符串体
BT = r'(?:[^`\\]|\\[\s\S])*'       # 反引号字符串体（可跨行，模板字符串）

# 字面量里的正则元字符要转义；集合与 JS 里那条 replace 完全一致（不额外转义，保持字节一致）
_LITERAL_SPECIAL = frozenset(".*+?^${}()|[]\\")


def _literal(text: str) -> str:
    return "".join("\\" + ch if ch in _LITERAL_SPECIAL else ch for ch in text)


def line_comment(prefix: str) -> str:
    return _literal(prefix) + r"[^\n]*"


def block_comment(open_token: str, close_token: str) -> str:
    return _literal(open_token) + r"[\s\S]*?(?:" + _literal(close_token) + r"|$)"


# 数字：整数 / 小数 / 指数 / 0x 0b 0o / 分隔下划线 / 结尾类型后缀（1.0f, 10n）
NUMBER = (r"\b(?:0[xX][0-9a-fA-F_]+|0[bB][01_]+|0[oO][0-7_]+"
          r"|\d[\d_]*(?:\.\d[\d_]*)?(?:[eE][+-]?\d+)?)(?:[uUlLfFnNiIjJ]+)?\b")
# 函数调用：标识符 + 左括号（负向断言排除关键字后面的括号由关键字规则先手覆盖）
CALL = r"\b([A-Za-z_][A-Za-z0-9_]*)\s*(?=\()"
# 成员访问：.name
MEMBER = r"(?<=\.)[A-Za-z_][A-Za-z0-9_]*"


def words(text: str) -> str:
    return r"\b(?:" + "|".join(text.split()) + r")\b"


# 规则里只写角色（keyword/string/…），不写色值：色值由主题包按亮暗分别给
def rule(pattern: str, role: str, *_ignored) -> dict:
    return {"pattern": pattern, "role": role}


def kw(text: str) -> dict:
    return rule(words(text), PALETTE["keyword"])


def type_rule(text: str) -> dict:
    return rule(words(text), PALETTE["constant"])


def const_rule(text: str) -> dict:
    return rule(words(text), PALETTE["constant"])


def builtin_rule(text: str) -> dict:
    return rule(words(text), PALETTE["function"])


# ── 语言定义 ────────────────────────────────────────────────────────────────
# 每个语言给：行注释 / 块注释 / 字符串集合 / 词表 / 额外规则开关。
# 字典保持插入顺序 = 产物里 languages 的键顺序。
LANGS: dict[str, callable] = {}


def def_lang(lang_id: str, spec) -> None:
    LANGS[lang_id] = spec


# ---- 通用 C 家族骨架 -------------------------------------------------------
def c_family(opts: dict) -> list[dict]:
    r: list[dict] = []
    if opts.get("preprocessor"):
        # 整条预处理指令一起吃掉：`<...>` 只在 include 这一行里才是头文件名，
        # 单独一条 `<[A-Za-z0-9_.]+>` 会误伤 `std::vector<int>` 这种模板实参（实测踩过）。
        r.append(rule(r'#\s*include\s*(?:<[^>\n]+>|"[^"\n]+")', PALETTE["attr"]))
        r.append(rule(
            r"#\s*(?:define|ifdef|ifndef|endif|pragma|error|warning|undef|include_next|elif|else)\b[^\n]*",
            PALETTE["attr"]))
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    if opts.get("attributes"):
        r.append(rule(r"\[\[[^\]\n]*\]\]|\b__attribute__\s*\(\([^)\n]*\)\)", PALETTE["attr"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"'(?:[^'\\\n]|\\.)*'", PALETTE["string"]))
    if opts.get("consts"):
        r.append(const_rule(opts["consts"]))
    if opts.get("types"):
        r.append(type_rule(opts["types"]))
    if opts.get("kws"):
        r.append(kw(opts["kws"]))
    if opts.get("builtins"):
        r.append(builtin_rule(opts["builtins"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    if opts.get("call"):
        r.append(rule(CALL, PALETTE["function"]))
    if opts.get("member"):
        r.append(rule(MEMBER, PALETTE["variable"]))
    return r


# ---- Python ----------------------------------------------------------------
def _python() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule(r"'''[\s\S]*?(?:'''|$)", PALETTE["string"]))
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('[rbfuRBFU]{1,2}(?="|\')', PALETTE["attr"]))  # 字符串前缀 r"" f"" b""
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("True False None NotImplemented Ellipsis __name__ __file__ __main__ self cls"))
    r.append(type_rule("int float str bool bytes bytearray list dict set frozenset tuple complex "
                       "object type range slice memoryview"))
    r.append(kw("and as assert async await break class continue def del elif else except finally "
                "for from global if import in is lambda match case nonlocal not or pass raise "
                "return try while with yield"))
    r.append(builtin_rule("abs all any bin bool callable chr dict dir divmod enumerate eval exec "
                          "filter float format frozenset getattr globals hasattr hash help hex id "
                          "input int isinstance issubclass iter len list locals map max min next "
                          "object oct open ord pow print property range repr reversed round set "
                          "setattr slice sorted staticmethod str sum super tuple type vars zip"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"(?<=\.)[A-Za-z_][A-Za-z0-9_]*", PALETTE["variable"]))
    return r


def_lang("python", _python)


# ---- TypeScript / JavaScript（官方把 js/ts/tsx/jsx 全映射到 TS 语法）--------
def _typescript() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/**", "*/"), PALETTE["comment"]))  # 先吃掉 jsdoc，避免 /**/ 内层冲突
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule("`" + BT + "`", PALETTE["string"]))              # 模板字符串（可跨行）
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))   # 装饰器
    r.append(const_rule("true false null undefined NaN Infinity this super"))
    r.append(type_rule("string number boolean any unknown never void object symbol bigint Array "
                       "Record Partial Readonly Promise Map Set Date RegExp Error"))
    r.append(kw("abstract as async await break case catch class const constructor continue "
                "debugger declare default delete do else enum export extends finally for from "
                "function get if implements import in instanceof interface is keyof let namespace "
                "new of private protected public readonly return satisfies set static switch throw "
                "try type typeof var while yield"))
    r.append(builtin_rule("console window document require module exports process globalThis JSON "
                          "Math Object Array String Number Boolean Promise Symbol Reflect Proxy Map "
                          "Set WeakMap WeakSet Date RegExp Error parseInt parseFloat isNaN setTimeout "
                          "setInterval clearTimeout clearInterval fetch"))
    r.append(rule(r"\b[A-Za-z_$][A-Za-z0-9_$]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"(?<=\.)[A-Za-z_$][A-Za-z0-9_$]*", PALETTE["variable"]))
    return r


def_lang("typescript", _typescript)


# ---- Shell（官方 shellscript：bash/sh/zsh 共用）----------------------------
def _shellscript() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"\$\{[^}\n]*\}", PALETTE["variable"]))
    r.append(rule(r"\$[A-Za-z_][A-Za-z0-9_]*|\$[0-9@#?$!*]", PALETTE["variable"]))
    r.append(rule(r"(?:^|\n)\s*[A-Za-z_][A-Za-z0-9_]*(?==)", PALETTE["variable"]))  # VAR= 赋值
    r.append(kw("if then else elif fi for while until do done case esac in function return exit "
                "break continue local export readonly declare typeset unset shift source alias set "
                "trap select time coproc"))
    r.append(builtin_rule("echo printf read cd pwd ls cp mv rm mkdir rmdir touch cat head tail grep "
                          "sed awk find xargs sort uniq wc cut tr chmod chown chgrp ps kill killall "
                          "sleep test true false env which command type eval exec sudo curl wget tar "
                          "gzip gunzip ssh scp rsync git node npm pnpm python pip docker make cmake"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("shellscript", _shellscript)


# ---- PowerShell ------------------------------------------------------------
def _powershell() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"<#[\s\S]*?(?:#>|$)", PALETTE["comment"]))
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"\$\{[^}\n]*\}|\$[A-Za-z_][A-Za-z0-9_:]*", PALETTE["variable"]))
    r.append(rule(r"-\[?[A-Za-z][A-Za-z0-9]*\]?", PALETTE["attr"]))        # -Parameter / -[switch]
    r.append(rule(r"\[[A-Za-z][A-Za-z0-9_.]*\]", PALETTE["constant"]))      # [string] / [System.IO.Path]
    r.append(const_rule("$true $false $null $_ $PSItem $args $input $this $HOME $PWD"))
    r.append(kw("begin break catch class continue data define do dynamicparam else elseif end enum "
                "exit filter finally for foreach from function if in param process return switch "
                "throw trap try until using var while workflow"))
    r.append(builtin_rule("Write-Host Write-Output Write-Error Get-Item Get-ChildItem Set-Item "
                          "Remove-Item New-Item Copy-Item Move-Item Test-Path Join-Path Split-Path "
                          "Get-Content Set-Content Add-Content Select-Object Where-Object "
                          "ForEach-Object Sort-Object Measure-Object Get-Process Start-Process "
                          "Stop-Process Invoke-Expression Invoke-WebRequest Start-Sleep "
                          "ConvertTo-Json ConvertFrom-Json Out-String Out-File Import-Module "
                          "Select-String"))
    r.append(rule(r"\b[A-Z][A-Za-z0-9]*-[A-Z][A-Za-z0-9]*\b", PALETTE["function"]))  # Verb-Noun
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("powershell", _powershell)


# ---- JSON / JSONC ----------------------------------------------------------
def _json() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r'''"(?:[^"\\\n]|\\.)*"(?=\s*:)''', PALETTE["variable"]))  # 键
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(const_rule("true false null"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("json", _json)


# ---- YAML ------------------------------------------------------------------
def _yaml() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r"(?:^|\n)---[^\n]*|(?:^|\n)\.\.\.[^\n]*", PALETTE["punct"]))
    r.append(rule(r"(?:^|\n)\s*-\s", PALETTE["punct"]))                        # 列表前缀
    r.append(rule(r"(?:^|\n)\s*[A-Za-z_][A-Za-z0-9_.-]*(?=\s*:)", PALETTE["variable"]))  # 键
    r.append(rule(r"&[A-Za-z0-9_-]+|\*[A-Za-z0-9_-]+|![A-Za-z0-9_!-]+", PALETTE["attr"]))  # 锚点/引用/标签
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("true false null yes no on off ~ True False Null NULL YES NO"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"\$\([^)\n]*\)|\$\{[^}\n]*\}", PALETTE["function"]))
    return r


def_lang("yaml", _yaml)


# ---- TOML ------------------------------------------------------------------
def _toml() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule(r"'''[\s\S]*?(?:'''|$)", PALETTE["string"]))
    r.append(rule(r"(?:^|\n)\s*\[\[?[^\]\n]+\]\]?", PALETTE["attr"]))   # [table] / [[array]]
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"(?:^|\n)\s*[A-Za-z_][A-Za-z0-9_.-]*(?=\s*=)", PALETTE["variable"]))
    r.append(const_rule("true false"))
    r.append(rule(r"\b\d{4}-\d{2}-\d{2}(?:[T ]\d{2}:\d{2}(?::\d{2})?)?\b", PALETTE["constant"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("toml", _toml)


# ---- INI / .properties / .env ---------------------------------------------
def _ini() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"[;#][^\n]*", PALETTE["comment"]))
    r.append(rule(r"(?:^|\n)\s*\[[^\]\n]+\]", PALETTE["attr"]))
    r.append(rule(r"(?:^|\n)\s*(?:export\s+)?[A-Za-z_][A-Za-z0-9_.-]*(?=\s*[=:])", PALETTE["variable"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("true false null"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"\$\{[^}\n]*\}", PALETTE["function"]))
    return r


def_lang("ini", _ini)


# ---- SQL（不区分大小写）---------------------------------------------------
def _sql() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"--[^\n]*", PALETTE["comment"]))
    r.append(rule(r"/\*[\s\S]*?(?:\*/|$)", PALETTE["comment"]))
    r.append(rule(r"'(?:[^'\\\n]|'')*'", PALETTE["string"]))
    r.append(rule(r'"(?:[^"\\\n]|"")*"', PALETTE["string"]))
    r.append(rule("`[^`\\n]*`", PALETTE["variable"]))                     # mysql 标识符
    r.append(rule(
        r"\b(?:SELECT|FROM|WHERE|INSERT|INTO|VALUES|UPDATE|SET|DELETE|CREATE|ALTER|DROP|TABLE|VIEW|"
        r"INDEX|JOIN|LEFT|RIGHT|INNER|OUTER|FULL|CROSS|ON|GROUP|BY|ORDER|HAVING|LIMIT|OFFSET|UNION|"
        r"ALL|DISTINCT|AS|AND|OR|NOT|NULL|IS|IN|EXISTS|LIKE|BETWEEN|CASE|WHEN|THEN|ELSE|END|WITH|"
        r"RECURSIVE|RETURNING|PRIMARY|KEY|FOREIGN|REFERENCES|CONSTRAINT|UNIQUE|DEFAULT|CHECK|"
        r"AUTO_INCREMENT|BEGIN|COMMIT|ROLLBACK|TRANSACTION|IF|EXPLAIN|ANALYZE|VACUUM|TRUNCATE|GRANT|"
        r"REVOKE|OVER|PARTITION|WINDOW|USING|NATURAL|ASC|DESC)\b", PALETTE["keyword"]))
    r.append(rule(
        r"\b(?:select|from|where|insert|into|values|update|set|delete|create|alter|drop|table|view|"
        r"index|join|left|right|inner|outer|full|cross|on|group|by|order|having|limit|offset|union|"
        r"all|distinct|as|and|or|not|null|is|in|exists|like|between|case|when|then|else|end|with|"
        r"recursive|returning|primary|key|foreign|references|constraint|unique|default|check|begin|"
        r"commit|rollback|transaction|if|explain|analyze|vacuum|truncate|grant|revoke|over|partition|"
        r"window|using|natural|asc|desc)\b", PALETTE["keyword"]))
    r.append(rule(  # 类型：大写
        r"\b(?:INT|INTEGER|BIGINT|SMALLINT|TINYINT|DECIMAL|NUMERIC|FLOAT|DOUBLE|REAL|BOOLEAN|BOOL|"
        r"CHAR|VARCHAR|TEXT|BLOB|DATE|TIME|TIMESTAMP|DATETIME|INTERVAL|JSON|JSONB|UUID|SERIAL|"
        r"BIGSERIAL|BYTEA|ARRAY)\b", PALETTE["constant"]))
    r.append(rule(
        r"\b(?:int|integer|bigint|smallint|tinyint|decimal|numeric|float|double|real|boolean|bool|"
        r"char|varchar|text|blob|date|time|timestamp|datetime|interval|json|jsonb|uuid|serial|"
        r"bigserial|bytea|array)\b", PALETTE["constant"]))
    r.append(builtin_rule("COUNT SUM AVG MIN MAX COALESCE NULLIF CAST CONVERT NOW CURRENT_DATE "
                          "CURRENT_TIMESTAMP LOWER UPPER LENGTH SUBSTRING TRIM ROUND ABS ROW_NUMBER "
                          "RANK DENSE_RANK LAG LEAD string_agg jsonb_agg array_agg count sum avg min "
                          "max coalesce now lower upper length substring trim round abs"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("sql", _sql)


# ---- HTML ------------------------------------------------------------------
def _html() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"<!--[\s\S]*?(?:-->|$)", PALETTE["comment"]))
    r.append(rule(r"<!\[CDATA\[[\s\S]*?(?:\]\]>|$)", PALETTE["string"]))
    r.append(rule(r"<!DOCTYPE[^>\n]*>|<!doctype[^>\n]*>", PALETTE["attr"]))
    r.append(rule(r"(?:^|\n)#[^\n]*", PALETTE["comment"]))                  # 仅模板场景
    r.append(rule(r"<(?:/)?([A-Za-z][A-Za-z0-9:-]*)", PALETTE["keyword"]))  # 标签名
    r.append(rule(r"\b[A-Za-z_:][-A-Za-z0-9_:.]*(?==)", PALETTE["variable"]))  # 属性名
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"&[A-Za-z][A-Za-z0-9]*;|&#\d+;|&#x[0-9a-fA-F]+;", PALETTE["constant"]))
    r.append(rule(r"@[A-Za-z-]+|v-[A-Za-z-]+|:[A-Za-z-]+", PALETTE["attr"]))  # Vue/Angular 指令
    return r


def_lang("html", _html)


# ---- XML -------------------------------------------------------------------
def _xml() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"<!--[\s\S]*?(?:-->|$)", PALETTE["comment"]))
    r.append(rule(r"<!\[CDATA\[[\s\S]*?(?:\]\]>|$)", PALETTE["string"]))
    r.append(rule(r"<\?[\s\S]*?(?:\?>|$)", PALETTE["attr"]))               # <?xml ... ?>
    r.append(rule(r"<!DOCTYPE[^>\n]*>", PALETTE["attr"]))
    r.append(rule(r"<(?:/)?([A-Za-z_:][A-Za-z0-9:._-]*)", PALETTE["keyword"]))
    r.append(rule(r"\b[A-Za-z_:][-A-Za-z0-9_:.]*(?==)", PALETTE["variable"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"&[A-Za-z][A-Za-z0-9]*;|&#\d+;|&#x[0-9a-fA-F]+;", PALETTE["constant"]))
    return r


def_lang("xml", _xml)


# ---- CSS / SCSS / Less -----------------------------------------------------
def css_family(opts: dict) -> list[dict]:
    r: list[dict] = []
    if opts.get("lineComment"):
        r.append(rule(r"//[^\n]*", PALETTE["comment"]))
    r.append(rule(r"/\*[\s\S]*?(?:\*/|$)", PALETTE["comment"]))
    r.append(rule(r"#[0-9a-fA-F]{3,8}\b", PALETTE["constant"]))            # 色值
    r.append(rule(r"@[A-Za-z-]+", PALETTE["attr"]))                        # @media / @import
    r.append(rule('"' + DQ + '"|\'' + SQ + "'", PALETTE["string"]))
    r.append(rule(r"-{0,2}[A-Za-z-]+\s*(?=:(?!:))", PALETTE["variable"]))  # 属性名（含 --vars）
    r.append(rule(  # 选择器
        r"(?:^|\n)\s*[.#&][A-Za-z_][A-Za-z0-9_-]*|(?:^|\n)\s*[A-Za-z][A-Za-z0-9-]*(?=\s*\{)",
        PALETTE["keyword"]))
    r.append(rule(
        r"\.\d+|\b\d+(?:\.\d+)?(?:px|em|rem|vh|vw|vmin|vmax|%|s|ms|deg|fr|ch|ex|pt|cm|mm|in|dpi)?\b",
        PALETTE["constant"]))
    if opts.get("vars"):
        r.append(rule(r"\$[A-Za-z_][A-Za-z0-9_-]*", PALETTE["function"]))
    r.append(rule(r"var\(--[A-Za-z0-9_-]+\)|calc\([^)\n]*\)", PALETTE["function"]))
    return r


def_lang("css", lambda: css_family({}))
def_lang("scss", lambda: css_family({"lineComment": True, "vars": True}))
def_lang("less", lambda: css_family({"lineComment": True, "vars": True}))


# ---- Markdown --------------------------------------------------------------
def _markdown() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"```[\s\S]*?(?:```|$)", PALETTE["string"]))              # 围栏块整体
    r.append(rule(r"`[^`\n]+`", PALETTE["string"]))
    r.append(rule(r"(?:^|\n)\s{0,3}#{1,6}[^\n]*", PALETTE["keyword"]))     # 标题
    r.append(rule(r"\*\*[^*\n]+\*\*|__[^_\n]+__", PALETTE["attr"]))        # 加粗
    r.append(rule(r"(?:^|\n)\s{0,3}>[^\n]*", PALETTE["comment"]))          # 引用
    r.append(rule(r"(?:^|\n)\s{0,3}(?:[-*+]|\d+\.)\s", PALETTE["punct"]))  # 列表
    r.append(rule(r"!?\[[^\]\n]*\]\([^)\n]*\)", PALETTE["function"]))      # 链接/图片
    r.append(rule(r"(?:^|\n)\s{0,3}(?:---+|\*\*\*+|___+)\s*(?=\n|$)", PALETTE["punct"]))  # 分割线
    return r


def_lang("markdown", _markdown)


# ---- Diff / Patch ----------------------------------------------------------
def _diff() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"(?:^|\n)(?:diff --git|index |new file|deleted file|similarity index|rename )[^\n]*",
                  PALETTE["comment"]))
    r.append(rule(r"(?:^|\n)@@[^\n]*", PALETTE["attr"]))
    r.append(rule(r"(?:^|\n)\+[^\n]*", PALETTE["string"]))
    r.append(rule(r"(?:^|\n)-[^\n]*", PALETTE["keyword"]))
    return r


def_lang("diff", _diff)


# ---- Go --------------------------------------------------------------------
def _go() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule("`[^`]*`", PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("true false nil iota"))
    r.append(type_rule("bool byte complex64 complex128 error float32 float64 int int8 int16 int32 "
                       "int64 rune string uint uint8 uint16 uint32 uint64 uintptr any"))
    r.append(kw("break case chan const continue default defer else fallthrough for func go goto if "
                "import interface map package range return select struct switch type var"))
    r.append(builtin_rule("append cap close complex copy delete imag len make new panic print "
                          "println real recover"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"(?<=\.)[A-Za-z_][A-Za-z0-9_]*", PALETTE["variable"]))
    return r


def_lang("go", _go)


# ---- Rust ------------------------------------------------------------------
def _rust() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r"#!?\[[^\]\n]*\]", PALETTE["attr"]))                    # #[derive] / #![allow]
    r.append(rule(r'r#*"[^"]*"#*', PALETTE["string"]))                     # raw string
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"b?'(?:[^'\\\n]|\\.)'", PALETTE["string"]))
    r.append(const_rule("true false None Some Ok Err self Self"))
    r.append(type_rule("bool char str u8 u16 u32 u64 u128 usize i8 i16 i32 i64 i128 isize f32 f64 "
                       "String Vec Option Result Box Rc Arc HashMap HashSet BTreeMap"))
    r.append(kw("as async await break const continue crate dyn else enum extern fn for if impl in "
                "let loop match mod move mut pub ref return static struct super trait type unsafe "
                "use where while"))
    r.append(builtin_rule("println eprintln print format vec panic assert assert_eq assert_ne todo "
                          "unimplemented unreachable dbg write writeln include_str include_bytes env "
                          "concat stringify"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*[!(]|::)", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("rust", _rust)


# ---- Java / Kotlin / C#（JVM 家族，各自再补差异）---------------------------
def _java() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/**", "*/"), PALETTE["comment"]))
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"'(?:[^'\\\n]|\\.)'", PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))
    r.append(const_rule("true false null this super"))
    r.append(type_rule("boolean byte char short int long float double void String Object Integer "
                       "Long Double Float Boolean Character Byte Short List Map Set ArrayList "
                       "HashMap HashSet Optional Stream"))
    r.append(kw("abstract assert break case catch class continue default do else enum extends final "
                "finally for goto if implements import instanceof interface native new package "
                "private protected public record return sealed static strictfp switch synchronized "
                "this throw throws transient try var volatile while yield permits non-sealed"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("java", _java)


def _kotlin() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"'(?:[^'\\\n]|\\.)'", PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))
    r.append(const_rule("true false null this super it"))
    r.append(type_rule("Boolean Byte Char Short Int Long Float Double String Any Unit Nothing List "
                       "Map Set MutableList MutableMap Array Pair Triple Sequence Flow"))
    r.append(kw("abstract actual annotation as break by catch class companion const constructor "
                "continue crossinline data delegate do dynamic else enum expect external field file "
                "final finally for fun get if import in infix init inline inner interface internal "
                "is lateinit noinline object open operator out override package private protected "
                "public reified return sealed set super suspend tailrec throw try typealias val var "
                "vararg when where while"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("kotlin", _kotlin)

def_lang("csharp", lambda: c_family({
    "preprocessor": True, "attributes": True, "call": True, "member": True,
    "consts": "true false null this base",
    "types": "bool byte sbyte char decimal double float int uint long ulong short ushort object "
             "string void var dynamic",
    "kws": "abstract as async await base break case catch checked class const continue default "
           "delegate do else enum event explicit extern finally fixed for foreach get goto if "
           "implicit in init interface internal is lock namespace new operator out override params "
           "private protected public readonly record ref return sealed set sizeof stackalloc static "
           "struct switch throw try typeof unchecked unsafe using virtual volatile when where while "
           "yield nameof partial required",
    "builtins": "Console Math String Convert Task List Dictionary IEnumerable IList IQueryable "
                "Exception Guid DateTime TimeSpan Environment File Directory Path",
}))


# ---- C / C++ ---------------------------------------------------------------
def_lang("c", lambda: c_family({
    "preprocessor": True, "call": True, "member": True,
    "consts": "NULL true false",
    "types": "void char short int long float double signed unsigned size_t ssize_t ptrdiff_t int8_t "
             "int16_t int32_t int64_t uint8_t uint16_t uint32_t uint64_t bool _Bool FILE",
    "kws": "auto break case const continue default do else enum extern for goto if inline register "
           "restrict return sizeof static struct switch typedef union volatile while _Static_assert "
           "_Alignas _Alignof _Atomic _Generic _Noreturn _Thread_local",
    "builtins": "printf fprintf sprintf snprintf scanf fscanf sscanf malloc calloc realloc free "
                "memcpy memmove memset memcmp strlen strcpy strncpy strcat strncat strcmp strncmp "
                "strchr strrchr strstr strdup fopen fclose fread fwrite fgets fgetc fputc fflush "
                "fseek ftell rewind perror exit abort assert qsort bsearch toupper tolower isalpha "
                "isdigit isspace",
}))

def_lang("cpp", lambda: c_family({
    "preprocessor": True, "attributes": True, "call": True, "member": True,
    "consts": "nullptr true false NULL",
    "types": "void bool char char8_t char16_t char32_t wchar_t short int long float double signed "
             "unsigned size_t ssize_t ptrdiff_t auto std string wstring vector map unordered_map set "
             "unordered_set array pair tuple optional variant unique_ptr shared_ptr weak_ptr "
             "function thread mutex istream ostream stringstream ifstream ofstream",
    "kws": "alignas alignof and and_eq asm atomic_cancel atomic_commit atomic_noexcept bitand bitor "
           "break case catch class compl concept const consteval constexpr constinit const_cast "
           "continue co_await co_return co_yield decltype default delete do dynamic_cast else enum "
           "explicit export extern false for friend goto if inline mutable namespace new noexcept "
           "not not_eq nullptr operator or or_eq private protected public reflexpr register "
           "reinterpret_cast requires return sizeof static static_assert static_cast struct switch "
           "template this thread_local throw true try typedef typeid typename union using virtual "
           "void volatile while xor xor_eq override final",
    "builtins": "std cout cin cerr endl printf malloc free memcpy memset strlen push_back "
                "emplace_back size empty begin end find insert erase clear make_unique make_shared "
                "move forward",
}))


# ---- PHP -------------------------------------------------------------------
def _php() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"\$[A-Za-z_][A-Za-z0-9_]*", PALETTE["variable"]))
    r.append(rule(r"#\[[^\]\n]*\]", PALETTE["attr"]))
    r.append(const_rule("true false null TRUE FALSE NULL __CLASS__ __FUNCTION__ __METHOD__ "
                        "__LINE__ __FILE__"))
    r.append(type_rule("int float string bool array object callable iterable mixed void null self "
                       "static parent"))
    r.append(kw("abstract and array as break callable case catch class clone const continue declare "
                "default do echo else elseif empty enddeclare endfor endforeach endif endswitch "
                "endwhile enum eval exit extends final finally fn for foreach function global goto "
                "if implements include include_once instanceof insteadof interface isset list match "
                "namespace new or print private protected public readonly require require_once "
                "return static switch throw trait try unset use var while xor yield"))
    r.append(builtin_rule("strlen count explode implode array_map array_filter array_merge in_array "
                          "sprintf printf print_r var_dump json_encode json_decode preg_match "
                          "preg_replace str_replace substr trim strtolower strtoupper "
                          "file_get_contents file_put_contents"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("php", _php)


# ---- Ruby ------------------------------------------------------------------
def _ruby() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"=begin[\s\S]*?(?:=end|$)", PALETTE["comment"]))
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r":[A-Za-z_][A-Za-z0-9_]*[?!]?", PALETTE["constant"]))   # 符号
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_]*|@@[A-Za-z_][A-Za-z0-9_]*|\$[A-Za-z_][A-Za-z0-9_]*",
                  PALETTE["variable"]))
    r.append(const_rule("true false nil self __FILE__ __LINE__ __method__"))
    r.append(kw("alias and begin break case class def defined? do else elsif end ensure for if in "
                "module next not or redo rescue retry return super then undef unless until when while "
                "yield require require_relative attr_accessor attr_reader attr_writer include extend "
                "prepend"))
    r.append(builtin_rule("puts print p gets raise lambda proc loop each map select reject reduce "
                          "inject sort sort_by push pop shift unshift length size join split strip "
                          "to_s to_i to_sym to_a new free"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*[?!]?(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("ruby", _ruby)


# ---- Lua -------------------------------------------------------------------
def _lua() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"--\[(=*)\[[\s\S]*?(?:\]\1\]|$)", PALETTE["comment"]))
    r.append(rule(r"--[^\n]*", PALETTE["comment"]))
    r.append(rule(r"\[(=*)\[[\s\S]*?(?:\]\1\]|$)", PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("true false nil"))
    r.append(kw("and break do else elseif end for function goto if in local not or repeat return "
                "then until while"))
    r.append(builtin_rule("print pairs ipairs next type tostring tonumber error assert pcall xpcall "
                          "require setmetatable getmetatable rawget rawset table string math io os "
                          "coroutine"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("lua", _lua)


# ---- R ---------------------------------------------------------------------
def _r() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("TRUE FALSE NULL NA NaN Inf T F"))
    r.append(kw("if else repeat while function for in next break return library require source"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_.]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"(?<=\$)[A-Za-z_][A-Za-z0-9_.]*", PALETTE["variable"]))
    return r


def_lang("r", _r)


# ---- Dart / Scala / Swift --------------------------------------------------
def _dart() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))
    r.append(const_rule("true false null"))
    r.append(type_rule("int double num String bool List Map Set dynamic void Future Stream Object"))
    r.append(kw("abstract as assert async await break case catch class const continue covariant "
                "default deferred do else enum export extends extension external factory final "
                "finally for Function get hide if implements import in interface is late library "
                "mixin new on operator part required rethrow return sealed set show static super "
                "switch sync this throw try typedef var void while with yield"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("dart", _dart)


def _scala() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"'(?:[^'\\\n]|\\.)'", PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_.]*", PALETTE["attr"]))
    r.append(const_rule("true false null None Some Nil"))
    r.append(type_rule("Int Long Double Float Boolean Char String Unit Any Nothing List Seq Map Set "
                       "Option Either Future Array"))
    r.append(kw("abstract case catch class def do else enum export extends final finally for forSome "
                "given if implicit import lazy match new object opaque open override package private "
                "protected return sealed super then throw trait try type val var while with yield "
                "using derives end"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*[\[(])", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("scala", _scala)


def _swift() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"@[A-Za-z_][A-Za-z0-9_]*", PALETTE["attr"]))
    r.append(const_rule("true false nil self Self super"))
    r.append(type_rule("Int Double Float Bool String Character Array Dictionary Set Optional Any Void "
                       "Result Date URL"))
    r.append(kw("associatedtype class deinit enum extension fileprivate func import init inout "
                "internal let open operator private protocol public rethrows static struct subscript "
                "typealias var break case continue default defer do else fallthrough for guard if in "
                "repeat return switch where while as catch is throw throws try async await actor "
                "some any"))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("swift", _swift)


# ---- 配置 / 构建 ----------------------------------------------------------
def _dockerfile() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r"(?:^|\n)\s*(?:FROM|RUN|CMD|LABEL|MAINTAINER|EXPOSE|ENV|ADD|COPY|ENTRYPOINT|"
                  r"VOLUME|USER|WORKDIR|ARG|ONBUILD|STOPSIGNAL|HEALTHCHECK|SHELL|AS)\b",
                  PALETTE["keyword"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(rule(r"\$\{[^}\n]*\}|\$[A-Za-z_][A-Za-z0-9_]*", PALETTE["variable"]))
    r.append(rule(r"--[a-z-]+", PALETTE["attr"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("dockerfile", _dockerfile)


def _make() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r"(?:^|\n)[A-Za-z_][A-Za-z0-9_.]*\s*(?=[:+?]?=)", PALETTE["variable"]))
    r.append(rule(r"(?:^|\n)[A-Za-z0-9_./$(){}-]+(?=\s*:(?!=))", PALETTE["function"]))  # 目标
    r.append(rule(r"\$[@<^?*$#%]|\$\([^)\n]*\)|\$\{[^}\n]*\}", PALETTE["function"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(kw("ifeq ifneq ifdef ifndef else endif include define endef export unexport override"))
    return r


def_lang("make", _make)


def _cmake() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r"\$\{[^}\n]*\}|\$<[^>\n]*>|\$ENV\{[^}\n]*\}", PALETTE["variable"]))
    r.append(rule(
        r"\b(?:project|cmake_minimum_required|add_executable|add_library|add_subdirectory|"
        r"target_link_libraries|target_include_directories|target_compile_definitions|"
        r"target_compile_options|set|if|elseif|else|endif|foreach|endforeach|function|endfunction|"
        r"macro|endmacro|include|find_package|install|option|message|list|string|file|"
        r"configure_file|aux_source_directory|get_filename_component)\b", PALETTE["keyword"]))
    r.append(rule(r"\b(?:PUBLIC|PRIVATE|INTERFACE|REQUIRED|COMPONENTS|STREQUAL|AND|OR|NOT|TRUE|"
                  r"FALSE|ON|OFF)\b", PALETTE["constant"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("cmake", _cmake)


# ---- 协议 / 数据 ----------------------------------------------------------
def _proto() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(kw("syntax package import option message enum service rpc returns stream repeated "
                "optional required reserved oneof map extend extensions group weak public"))
    r.append(type_rule("double float int32 int64 uint32 uint64 sint32 sint64 fixed32 fixed64 "
                       "sfixed32 sfixed64 bool string bytes"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("proto", _proto)


def _graphql() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(r'"""[\s\S]*?(?:"""|$)', PALETTE["string"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(kw("query mutation subscription fragment on type interface union enum input scalar "
                "schema extend directive implements"))
    r.append(type_rule("Int Float String Boolean ID"))
    r.append(builtin_rule("include skip deprecated specifiedBy"))
    r.append(rule(r"\$[A-Za-z_][A-Za-z0-9_]*", PALETTE["variable"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("graphql", _graphql)


def _hcl() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"\b(?:resource|data|variable|output|provider|module|terraform|locals|backend|"
                  r"required_providers)\b", PALETTE["keyword"]))
    r.append(rule(r"(?:^|\n)\s*[A-Za-z_][A-Za-z0-9_-]*(?=\s*=)", PALETTE["variable"]))
    r.append(const_rule("true false null"))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("hcl", _hcl)


def _http() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"(?:^|\n)(?:GET|POST|PUT|PATCH|DELETE|HEAD|OPTIONS)\s+\S+", PALETTE["keyword"]))
    r.append(rule(r"(?:^|\n)HTTP/\d(?:\.\d)?\s+\d{3}[^\n]*", PALETTE["constant"]))
    r.append(rule(r"(?:^|\n)[A-Za-z-]+(?=:)", PALETTE["variable"]))
    r.append(rule(r"(?:^|\n)#[^\n]*", PALETTE["comment"]))
    r.append(rule(r"\{\{[^}\n]*\}\}", PALETTE["function"]))
    return r


def_lang("http", _http)


def _bat() -> list[dict]:
    r: list[dict] = []
    r.append(rule(r"(?:^|\n)\s*(?:rem\b|REM\b|::)[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule(r"%[A-Za-z_][A-Za-z0-9_]*%|![A-Za-z_][A-Za-z0-9_]*!", PALETTE["variable"]))
    r.append(rule(r"(?:^|\n)\s*@?[A-Za-z]+\b", PALETTE["keyword"]))
    r.append(rule(r"\b(?:echo|set|if|else|for|in|do|call|goto|exit|copy|move|del|md|rd|cd|pushd|"
                  r"popd|dir|type|find|findstr|start|pause|rem|setlocal|endlocal|errorlevel|exist|"
                  r"defined|not)\b", PALETTE["keyword"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    return r


def_lang("bat", _bat)


# ---- 通用兜底（无语言 / 不认识的语言）-------------------------------------
def _default() -> list[dict]:
    r: list[dict] = []
    r.append(rule(block_comment("/*", "*/"), PALETTE["comment"]))
    r.append(rule(line_comment("//"), PALETTE["comment"]))
    r.append(rule(r"#[^\n]*", PALETTE["comment"]))
    r.append(rule('"' + DQ + '"', PALETTE["string"]))
    r.append(rule("'" + SQ + "'", PALETTE["string"]))
    r.append(const_rule("true false null undefined nil None True False NULL TRUE FALSE"))
    r.append(rule(r"\b(?:if|else|for|while|do|switch|case|break|continue|return|function|func|def|"
                  r"class|struct|enum|import|from|export|const|let|var|new|delete|try|catch|finally|"
                  r"throw|throws|public|private|protected|static|final|abstract|interface|extends|"
                  r"implements|in|of|is|and|or|not|async|await|yield|lambda|pass|raise|with|as)\b",
                  PALETTE["keyword"]))
    r.append(rule(NUMBER, PALETTE["constant"]))
    r.append(rule(r"\b[A-Za-z_][A-Za-z0-9_]*(?=\s*\()", PALETTE["function"]))
    return r


def_lang("default", _default)


# ── 别名表（对齐官方 LANG_ALIASES，fence 标签/文件扩展名/短 id 都能落到同一套规则）──
ALIASES = {
    # JS 家族全部映射到 typescript（官方同样只用一份 TS 语法）
    "typescript": "typescript", "ts": "typescript", "tsx": "typescript", "mts": "typescript",
    "cts": "typescript",
    "javascript": "typescript", "js": "typescript", "jsx": "typescript", "mjs": "typescript",
    "cjs": "typescript", "node": "typescript",
    "json": "json", "jsonc": "json", "json5": "json", "geojson": "json",
    "python": "python", "py": "python", "python3": "python", "py3": "python",
    "shellscript": "shellscript", "bash": "shellscript", "sh": "shellscript",
    "shell": "shellscript",
    "zsh": "shellscript", "ksh": "shellscript", "console": "shellscript",
    "shellsession": "shellscript", "terminal": "shellscript",
    "powershell": "powershell", "ps1": "powershell", "ps": "powershell", "pwsh": "powershell",
    "posh": "powershell",
    "yaml": "yaml", "yml": "yaml",
    "toml": "toml",
    "ini": "ini", "properties": "ini", "cfg": "ini", "conf": "ini", "editorconfig": "ini",
    "dotenv": "ini", "env": "ini",
    "sql": "sql", "mysql": "sql", "postgres": "sql", "postgresql": "sql", "sqlite": "sql",
    "plsql": "sql", "tsql": "sql",
    "html": "html", "htm": "html", "vue": "html", "svelte": "html", "astro": "html",
    "xhtml": "html",
    "xml": "xml", "svg": "xml", "xsl": "xml", "plist": "xml", "rss": "xml",
    "css": "css", "scss": "scss", "sass": "scss", "less": "less",
    "markdown": "markdown", "md": "markdown", "mdx": "markdown", "mkd": "markdown",
    "diff": "diff", "patch": "diff",
    "go": "go", "golang": "go",
    "rust": "rust", "rs": "rust",
    "java": "java",
    "c": "c", "h": "c",
    "cpp": "cpp", "c++": "cpp", "cc": "cpp", "cxx": "cpp", "hpp": "cpp", "hh": "cpp",
    "hxx": "cpp", "ipp": "cpp",
    "csharp": "csharp", "cs": "csharp", "c#": "csharp", "csx": "csharp",
    "kotlin": "kotlin", "kt": "kotlin", "kts": "kotlin",
    "swift": "swift",
    "php": "php",
    "ruby": "ruby", "rb": "ruby", "gemfile": "ruby", "rake": "ruby",
    "lua": "lua",
    "r": "r", "rscript": "r",
    "dart": "dart",
    "scala": "scala",
    "dockerfile": "dockerfile", "docker": "dockerfile", "containerfile": "dockerfile",
    "make": "make", "makefile": "make", "mk": "make",
    "cmake": "cmake",
    "proto": "proto", "protobuf": "proto", "proto3": "proto",
    "graphql": "graphql", "gql": "graphql",
    "hcl": "hcl", "tf": "hcl", "terraform": "hcl", "tfvars": "hcl",
    "http": "http", "rest": "http",
    "bat": "bat", "batch": "bat", "cmd": "bat", "dos": "bat",
    # 纯文本：显式落到 default（= 只有通用规则），避免与"未知语言"混淆
    "text": "default", "txt": "default", "plain": "default", "plaintext": "default",
    "log": "default", "output": "default", "csv": "default", "tsv": "default",
}

README = (
    "语法高亮规则。引擎见 source/src/shared/common/util/CodeHighlighter.cpp："
    '对每个位置在所有规则里取"最早命中、同位置最长者胜"的一条，命中段套 <span style="color:...">，'
    "其余原样转义。language 先经 aliases 归一（大小写不敏感、只取 fence 标签的第一个词），"
    "再查 languages；查不到就用 default。"
)

SOURCE = (
    "配色 = DSH 官方版 Shiki 调色板（dsh-client-ui-theme 的 shiki.css，light/dark 两套取中间值）；"
    "语言/别名集对齐官方 @deepseek-ai/dsh-client-ui-primitives 的 LANG_ALIASES（官方用 Shiki 的 "
    "TextMate 语法，本版用等价的手写正则规则，见 docs/UI-OFFICIAL-ALIGNMENT.zh-CN.md）。"
)

GENERATED = ("⚠️ 本文件由 misc/tools/gen-highlight-rules.py 生成，不要手改；"
             "改词表请改那个脚本再重跑。")


def build() -> dict:
    return {
        "_readme": README,
        "_source": SOURCE,
        "_generated": GENERATED,
        "aliases": ALIASES,
        "languages": {lang_id: spec() for lang_id, spec in LANGS.items()},
    }


def render() -> str:
    # 与原来 Node 版 JSON.stringify(out, null, 2) + '\n' 的输出逐字节一致
    return json.dumps(build(), ensure_ascii=False, indent=2) + "\n"


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(
        description="生成语法高亮规则 JSON。",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="产物：assets/resources/config/highlight-rules.json")
    parser.add_argument("--check", action="store_true",
                        help="只校验产物是否与脚本一致，不一致返回 1（CI 用，不写文件）")
    args = parser.parse_args(argv)

    text = render()
    rel = TARGET.relative_to(ROOT).as_posix()

    if args.check:
        current = TARGET.read_text(encoding="utf-8") if TARGET.exists() else ""
        if current == text:
            print(f"OK  {rel} 与生成脚本一致")
            return 0
        print(f"FAIL  {rel} 与生成脚本不一致：有人手改了产物，或改完脚本忘了重跑。")
        print("      修复：python misc/tools/gen-highlight-rules.py")
        return 1

    TARGET.parent.mkdir(parents=True, exist_ok=True)
    TARGET.write_bytes(text.encode("utf-8"))

    languages = build()["languages"]
    rule_count = sum(len(rules) for rules in languages.values())
    size_kb = len(text.encode("utf-8")) / 1024
    print(f"写出 {rel}")
    print(f"  语言 {len(languages)} 个、规则 {rule_count} 条、别名 {len(ALIASES)} 条、"
          f"{size_kb:.1f} KB")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
