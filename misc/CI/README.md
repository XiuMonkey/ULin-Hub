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

# 编译后启动 C++ 测试控制台（菜单在 ULin Hub.Tests.exe 内）
pwsh -File misc/CI/run-tests.ps1 -Console
# 非交互：运行插件市场行为测试或全部 ULinCore 行为测试
.\build\tests\ULin Hub.Tests.exe --suite plugin-market
.\build\tests\ULin Hub.Tests.exe --suite ulincore
.\build\tests\ULin Hub.Tests.exe --suite schema
# 真实模型通用 Agent 对话（消耗 API；也可在控制台菜单选 5）
.\build\tests\ULin Hub.Tests.exe --chat
echo "hello" | .\build\tests\ULin Hub.Tests.exe --chat --schema l1 --start simplified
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
python misc/CI/line_stats.py                  # source/ + tests/ + misc/CI/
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

# 先把能机械修的修掉，再报告剩下的
python misc/CI/check_style.py --fix --changed-only
```

退出码：`0` 无错误；`1` 有错误（`--strict` 时告警也算）；`--report-only` 始终返回 `0`。

### `--fix` 修什么、不修什么

只收「改完不可能改变语义」的规则，其余必须人看：

| 规则 | `--fix` | 怎么修 |
|---|---|---|
| F-2 连续空行 | ✅ | 折叠成 1 行 |
| F-4 `//说明` | ✅ | 补 1 个空格；`///`、`//!`、`//NOLINT` 不动 |
| EOL 行尾 | ✅ | 按 `.gitattributes` 归一（LF / CRLF） |
| F-1 跨行签名 | ❌ | 合并成一行可能超行宽，需要重新排版 |
| F-3 行宽/缩进 | ❌ | 断行位置得看语义 |
| C-3 注释位置 | ❌ | 该上移还是删掉，只有作者知道 |
| C-4 注释密度 | ❌ | 补注释不是格式化能做的事 |

修完会重扫一遍再输出，所以「`--fix` 之后还剩什么」就是提交后 CI 会看到的东西。
EOL 如果只在 git 索引里（工作区已经是对的），脚本会提示跑 `git add --renormalize .`。

## 检查项

| 规则 | 内容 | 级别 | `--fix` | 说明 |
|---|---|---|---|---|
| F-1 | 函数签名/调用跨行（`(` 在行尾，`)` 在后续行） | error | 否 | 控制语句、强转、跨行字符串字面量不报 |
| F-2 | 连续空行超过 1 行 | error | 是 | 对应 CODE-STYLE F-2 |
| C-4 | 单文件注释密度超出 [10%, 30%] | warning | 否 | `.h` 低于 10% 按 C-4 豁免处理 |
| C-3 | 纯注释行夹在连续代码行之间 | warning | 否 | 结构行（`{`、`}`、`public:` 等）不算代码行 |
| F-4 | 注释符号后缺少空格（`//说明`） | warning | 是 | `///`、`//!`、`//NOLINT` 等工具指令除外 |
| EOL | 源码行尾不符合 `.gitattributes` | error | 是 | 读 git 索引，不按本地 checkout 的 CRLF 误报；未跟踪文件跳过 |
| F-3 | 行宽 > 140、C++ 空格缩进、QML Tab 缩进 | warning | 否 | 仅 `--layout` 时启用 |

`--changed-only` 只报告本次 diff 新增/修改行上的问题；`C-4`、`EOL`、`IO` 是文件级规则，仍按整文件检查。未跟踪的新文件会整文件检查。

默认排除 `source/3rdparty/**`、`build/`、`x64/`、`node_modules/`、`temp/`、`misc/release-package/`、`misc/release-build/`。

## CI

`ci.yml` 现在五个 job，每个 job 只有一行调用：

| job | 平台 | 调用 |
|---|---|---|
| `test` | `windows-latest` | `pwsh -File misc/CI/run-tests.ps1 -Config Release` |
| `style` | `ubuntu-latest` | `bash misc/CI/run-style.sh` |
| `stats` | `ubuntu-latest` | `python3 misc/CI/line_stats.py --top 10` |
| `build-files` | `ubuntu-latest` | `python3 misc/tools/vcxproj-sync.py` |
| `generated` | `ubuntu-latest` | `python3 misc/tools/gen-highlight-rules.py --check` |

action 只负责装工具链（Qt 完整安装、MSVC 环境），怎么用工具链由脚本决定。
`style` job 用 `fetch-depth: 0` 检出，才能按 `BASE_SHA` 做 diff；浅克隆时脚本会退到
`HEAD^` 或全量报告。

CI 里**只检查、不回写**：runner 的工作区是临时的，改动推不回去；要真自动提交就得给
`contents: write` 令牌、处理 fork PR 没有权限的情况，还会让每次 push 多一次机器人提交并
再次触发流水线。规范问题的修复留在提交前：本地跑 `--fix`，改完的样子就是入库的样子。

`build-files` 盯的是另一件事：CMake 侧用 `GLOB_RECURSE` 自动收文件，`.vcxproj` 靠手工列举，
新增一个 `.cpp` 时很容易只改一边。工具在 `misc/tools/vcxproj-sync.py`：

```bash
python misc/tools/vcxproj-sync.py                       # 检查（CI 跑的就是这条）
python misc/tools/vcxproj-sync.py --fix                 # 补齐/删除条目，顺带同步 .filters
python misc/tools/vcxproj-sync.py --fix --fix-headers   # 连未引用的头也补上
```

它把磁盘当事实源，两个方向都查，而不只是"文件在不在"：

| 方向 | 规则 | 级别 |
|---|---|---|
| 该列没列 | `MISSING-UNIT` 少编一个单元、`MISSING-MOC` 缺 moc、`UNREFERENCED` 头完全没被引用 | error |
| 列了不该列 | `STALE` 文件不存在、`EXTRA-UNIT` 超出本工程扫描范围、`KIND-MISMATCH` item 类型与文件种类不符 | error |
| 重复引用 | `DUPLICATE` 同类型重复、`DUPLICATE-KIND` 同一文件挂在多种 item 上 | error |
| 写法 | `PATH-STYLE` 用 `/` 或 `..` 相对段、`CASE-MISMATCH` 大小写与磁盘不符 | warning |
| 分组 | `FILTERS-MISS/ORPHAN/DUP/NODEF/EMPTY`（只影响 VS 里的显示） | warning |
| 范围 | `ROOTS-DRIFT` 工具的扫描目录与 CMake glob 不一致 | error |

`UNREFERENCED` 默认按错误处理（要求工程把头文件也列全），确认只是内部头时加
`--allow-unlisted-headers` 降为警告。重复判定按归一化路径（斜杠、大小写、`..` 段都折算），
所以同一文件写成两种样子也能识别。

`filters` 的分组是**手写分类**（`测试用例\跨平台`），不等于文件所在目录：工具按条目里真实的
`<Filter>` 比对，只有新建条目才用目录兜底；GUID 由分组名派生，重复跑不会改出新的。

`generated` 管的是生成产物：`assets/resources/config/highlight-rules.json` 由
`misc/tools/gen-highlight-rules.py` 展开词表得到（39 种语言 / 377 条规则 / 54 KB），
运行时从 qrc 装载，是代码块高亮的唯一来源。

```bash
python misc/tools/gen-highlight-rules.py            # 改完词表后重新生成
python misc/tools/gen-highlight-rules.py --check    # 只比对，不写文件（CI 跑的就是这条）
```

手改那个 JSON 能跑，但下次有人改词表重跑就会把手改冲掉，而且没有任何提示 —— 所以 CI 用
`--check` 比对「脚本渲染出来的文本」与「磁盘上的文件」，不一致直接失败。`--check` 不写文件，
runner 上没有副作用。

## 注意

- 默认只报告；`--fix` 只覆盖 F-2 / F-4 / EOL 三条，其余仍按 CODE-STYLE.md 由人工处理。
- 注释密度按“非空行中的纯注释行 /（纯注释行 + 代码行）”计算；块注释、QML 字符串里的 `//` 不会被误判为行注释。
