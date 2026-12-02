# misc/CI

`misc/docs/Regulation/CODE-STYLE.md` 的静态检查工具，以及 CI 的**全部可执行逻辑**。

GitHub Actions 只认识 `.github/workflows/*.yml`，所以仓库根的
[`ci.yml`](../../.github/workflows/ci.yml) 只保留「检出 + 装工具链 + 调一行脚本」，
真正的命令行都在本目录。好处是同一条命令本地能跑，CI 上跑的是同一份代码，
不存在「YAML 里那段 bash 只有 CI 能验证」的漂移。

## 文件

| 文件 | 作用 |
|---|---|
| `check_style.py` | 规则实现（唯一懂规则的地方） |
| `run-style.sh` | 规范检查入口：算出基线后调 `check_style.py --ci`。**CI 的 `style` job 就是这一行** |
| `run-tests.ps1` | 单测入口：找 Qt/cl/ninja/cmake → 配置 → 编译 → `ctest`。**CI 的 `test` job 就是这一行** |
| `line_stats.py` | 代码行数统计，只读。**CI 的 `stats` job 就是这一行**，结果自动进 job summary |

## 入口脚本

```bash
# 规范检查（本地提交前 / CI 同一条）
bash misc/CI/run-style.sh
python misc/CI/check_style.py --ci            # Windows 上等价，不用 bash

# 单元测试
pwsh -NoProfile -ExecutionPolicy Bypass -File misc/CI/run-tests.ps1
pwsh -File misc/CI/run-tests.ps1 -Config Release -Filter TestTerminalVt
```

`--ci` 的基线怎么选：

| 场景 | 比较对象 |
|---|---|
| 有 `BASE_SHA`（workflow 传 `github.event.before` / PR base） | 该基线…HEAD |
| PR（有 `GITHUB_BASE_REF`） | `origin/<base>` … HEAD |
| 本地，无 CI 变量 | 工作区 + 索引 + 未跟踪文件 |
| CI 但没取到基线 | `HEAD^` |
| 连 git 历史都没有 | 全量检查，只报告不阻断 |

`run-tests.ps1` 的参数：`-Config Debug|Release`、`-BuildDir`（默认 `build/tests`）、
`-QtDir`、`-Filter`、`-Jobs`、`-SkipConfigure`、`-BuildOnly`、`-NoDevShell`。

## 代码行数

```bash
python misc/CI/line_stats.py                  # source/ + misc/tests/ + misc/CI/
python misc/CI/line_stats.py --top 10         # 顺带列出最大的 10 个文件
python misc/CI/line_stats.py --docs           # 连 .md 一起算
python misc/CI/line_stats.py --json           # 机器可读，便于和历史版本对比
python misc/CI/line_stats.py ../extensions    # 也可以统计仓库外的目录
```

输出「文件 / 总行 / 非空 / 空行」，按目录和扩展名各一张表。默认跳过
`build`、`x64`、`obj`、`node_modules`、`temp`、`release-*`、`archive` 与
`source/3rdparty`（要算第三方库加 `--include-vendor`）。

口径：总行按 `splitlines()` 数（末尾无换行也算一行）；非空行只去掉纯空白行，
注释仍计入 —— 不做逐语言注释解析，避免字符串里的 `//`、`#` 被误判。
`.ts` 不统计：本仓库里它是 Qt 翻译文件（XML），不是 TypeScript。

在 GitHub Actions 里脚本自己读 `GITHUB_STEP_SUMMARY`，把 Markdown 版追加进
job summary，所以 `stats` job 只有一行调用。原来 `misc/tools/count-lines.ps1`
已删除，它只支持 PowerShell、没排除 `temp/`、结尾还会 `Read-Host` 卡住自动化。
工具链找不到时直接报错退出，不降级。

## 检查器

```bash
# 全量检查 source/
python misc/CI/check_style.py

# 只检查当前工作区 / 本次 PR 的改动（推荐本地提交前跑）
python misc/CI/check_style.py --changed-only --summary

# 单个文件 / 目录
python misc/CI/check_style.py source/qml/basic/chat/Composer.qml
python misc/CI/check_style.py source/src/windows-64

# 告警也当失败；同时检查 F-3 行宽/缩进
python misc/CI/check_style.py --strict --layout
```

退出码：`0` 无错误；`1` 有错误（`--strict` 时告警也算）；`--report-only` 始终返回 `0`。

## 检查项

| 规则 | 内容 | 级别 | 说明 |
|---|---|---|---|
| F-1 | 函数签名/调用跨行（`(` 在行尾，`)` 在后续行） | error | 控制语句、强转、跨行字符串字面量不报 |
| F-2 | 连续空行超过 1 行 | error | 对应 CODE-STYLE F-2 |
| C-4 | 单文件注释密度超出 [10%, 30%] | warning | `.h` 低于 10% 按 C-4 豁免处理 |
| C-3 | 纯注释行夹在连续代码行之间 | warning | 结构行（`{`、`}`、`public:` 等）不算代码行 |
| F-4 | 注释符号后缺少空格（`//说明`） | warning | `///`、`//!`、`//NOLINT` 等工具指令除外 |
| EOL | 源码行尾不符合 `.gitattributes` | error | 读 git 索引，不按本地 checkout 的 CRLF 误报；未跟踪文件跳过 |
| F-3 | 行宽 > 140、C++ 空格缩进、QML Tab 缩进 | warning | 仅 `--layout` 时启用 |

`--changed-only` 只报告本次 diff 新增/修改行上的问题；`C-4`、`EOL`、`IO` 是文件级规则，仍按整文件检查。未跟踪的新文件会整文件检查。

默认排除 `source/3rdparty/**`、`build/`、`x64/`、`node_modules/`、`temp/`、`misc/release-package/`、`misc/release-build/`。

## CI

`ci.yml` 现在三个 job，每个 job 只有一行调用：

| job | 平台 | 调用 |
|---|---|---|
| `test` | `windows-latest` | `pwsh -File misc/CI/run-tests.ps1 -Config Release` |
| `style` | `ubuntu-latest` | `bash misc/CI/run-style.sh` |
| `stats` | `ubuntu-latest` | `python3 misc/CI/line_stats.py --top 10` |

action 只负责装工具链（Qt 完整安装、MSVC 环境），怎么用工具链由脚本决定。
`style` job 用 `fetch-depth: 0` 检出，才能按 `BASE_SHA` 做 diff；浅克隆时脚本会退到
`HEAD^` 或全量报告。

## 注意

- 工具只报告，不自动修改文件；修复仍按 CODE-STYLE.md 由人工或子代理执行。
- 注释密度按“非空行中的纯注释行 /（纯注释行 + 代码行）”计算；块注释、QML 字符串里的 `//` 不会被误判为行注释。
