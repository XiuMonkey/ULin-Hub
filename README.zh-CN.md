# ULin Hub

[English](README.md) | **简体中文**

ULin Hub 是一个基于 Qt 6 的桌面 Agent 工作台。程序由外壳、扩展接口层、内核三部分组成。外壳提供会话、终端、文件与外观。扩展接口层定义外壳与内核之间的接口。内核执行对话回合与工具调用。内核可以替换。

当前版本 `alpha-0.1.6a`（`source/include/*/common/ClientInfo.h`）。主线平台为 Windows 10/11 x64。Linux x64 具备构建与打包脚本。依赖 Qt 6.5 及以上，Visual Studio 工程固定 Qt 6.11.2 与 MSVC 2022。

## 分层

| 层 | 职责 | 位置 |
|---|---|---|
| 外壳 | 会话栏（`SessionBar`）、会话区、面板栏（`PanelBar`）、外观、原生窗口 | `source/qml/`、`source/src/shared/` |
| 扩展接口层 | C ABI、纯虚接口、`.ext` 包、界面注入点、后端接管 | `source/include/shared/VirtualClass/`、`source/src/*/ExtensionSystem/` |
| 内核 | 对话回合、工具调用、模型适配 | 内置 DSH、`ulincore`、扩展注册的内核 |

### 外壳与内核的连接

默认内核为 DeepSeek Harness。发布包内含 `node.exe` 与 `node_modules/@deepseek-ai/dsh`，两者不入版本库。当前内置 DSH 为 `0.3.0-rc.4`，Node 运行时为 `24.24.0`（DSH 0.3.0 要求 Node `^24.22.3 || >=26.13.1`）。`ServerManager` 启动该进程，探测端口，写入 harness profile。

`ClientRuntime` 将 `ulincore` 注册为 Master Agent，与扩展注册的 Codex、WorkBuddy 位于同一张注册表。选中一个内核后，`session/prompt` 交由该内核处理。接管期间，`DshApiClient` 的 RPC 与数据流经 `VirtualApiHost`、`VirtualApiSink` 转交扩展。会话目录、消息列表、轨迹视图的代码与内核无关，切换内核时无需修改。

## 特点

以下按五组说明：扩展、内核、界面、外观、工程。

### 一、扩展

#### 1.1 界面注入点

`HostUi.registerItem()` 暴露 13 个命名位置。

| 位置 | 内容 |
|---|---|
| `shell` | 外壳根节点 |
| `titleBar` | 标题栏 |
| `topBar` | 顶栏 |
| `sessionBar` | 会话栏 |
| `sessionBar.extDock` | 会话栏底排的扩展停靠位 |
| `panelBar` | 面板栏 |
| `panelBarDock.extDock` | 面板栏的扩展停靠位 |
| `composer` | 输入区 |
| `composer.commandButton` | 输入区的命令按钮位 |
| `composer.commandPanel` | 输入区的命令面板位 |
| `messageList` | 消息列表 |
| `settingsPage` | 设置页 |
| `pluginData.host` | 插件数据区 |

扩展取得宿主对象后，用 `setParentItem` 把自身的 QML 挂到对应位置。外壳代码不作修改。

宿主能力由 `VirtualHostServices` 拆成五个接口：`Chat`、`Settings`、`Command`、`FileBrowser`、`PluginMarket`。每个接口只声明该功能需要的方法，不暴露宿主 `QObject` 的全部 `Q_INVOKABLE` 方法。

#### 1.2 二进制接口

宿主以 `extern "C"` 导出 `ULinHubHostAbiVersion` 与注册表查询函数。当前 ABI 版本为 3。参数与返回值限 POD 类型。

纯虚接口位于 `source/include/shared/VirtualClass/`。方法声明顺序即 vtable 槽位顺序，新增方法只能追加到末尾。IID 固定为 `com.ulinhub.*` 前缀。

`.ext` 包为 ZIP 格式。

| 条目 | 内容 |
|---|---|
| `info.json5` | 名称、版本、`ABIVersion` |
| `main.dll` | 扩展实现 |
| `regulation.json5` | 导出函数到工具的映射 |
| `AttachedPlugin/` | 可选，附加内容 |

`ABIVersion` 与宿主不一致时，宿主装载 `main.dll`，跳过 `ui/` 目录。扩展的其余部分照常工作。

#### 1.3 工具扩展

工具扩展有三条执行路径。

| 路径 | 调用方式 |
|---|---|
| 原生 DLL | 调用导出函数 |
| COM | `IDispatch` 自动化，ProgId 需在白名单内 |
| JSON | 按 JSON 中的参数描述调用 |

Windows 侧依据参数与返回值的描述，在运行时生成 x64 thunk 机器码，将统一的参数数组转换为目标函数实际的调用约定。Linux 侧用 libffi 按运行时签名调用。`InterfaceType = "com"` 在 Linux 返回不支持。

调用链为命名管道 → 线程池 → 调用器 → 回包。

### 二、内核

#### 2.1 ulincore

`ulincore` 为自研内核，不使用 DSH 会话协议。

Planner 根据 `Intent` 定义和履行请求选择执行形态。用户通过 `/it` 履行已有 Intent 时，默认按表中顺序选取首个非空字段。

| 字段 | 形态 | 行为 |
|---|---|---|
| `executor` | Native | 调用本地执行器 |
| `chain.steps` | Chain | 按步骤链执行 |
| `prompt` | PromptTurn | 交给模型 |

Planner 选择路由，Runner 执行，`TurnFulfiller` 驱动模型与工具的多步循环。

取消与新一轮使用 generation 代次号，旧回调整体失效。单轮设步数上限，结果超长时截断。

模型层需实现三项能力：流式增量输出、工具调用、用量回报。仓库含 OpenAI 兼容适配器，以及一个确定性的 Echo 模型，用于回环测试。

内置工具五个：`read_file`、`list_dir`、`write_file`、`search_text`、`output`。路径经 `resolveInside()` 校验，限定在工作区内。含 `..` 或越界的绝对路径被拒绝。

### 三、界面

#### 3.1 面板栏

面板栏中的块可拖出为独立窗口。实现方式为 reparent 同一个 `PanelBar` 实例，槽位与悬浮窗口共用一份内容。终端、网页、文件浏览在拖动前后保持同一会话。

拖动超过阈值后进入无边框临时窗口，位置跟随光标。松手位置在原区域内时回附；在区域外时脱离，布局让出空位。

#### 3.2 终端

VT 解析由内嵌 libvterm 完成，共 9 个 C99 编译单元，无外部依赖。解析结果为单元格网格，交给 `TerminalVtModel`，由 `TerminalView.qml` 逐格绘制。宽字符续格、回滚行、256 色索引在 C++ 侧处理。

数据来源为 DSH 的 `terminal/attach` 帧流。约束如下：

- 首帧必须为 snapshot。
- 待投队列上限 8 MB，超出时断开并重新取快照。
- 首帧与快照到达各有 5 秒看门狗。
- gap 重连最多 3 次。

xterm.js 与 WebChannel 渲染路径已移除。扩展后端所用的兼容接口保留。

#### 3.3 轨迹视图

轨迹视图与消息列表读取同一条 `session/follow` 流，两者数据一致。视图按轮次与步骤分组，显示耗时、TTFT、token 用量，可展开查看原始 JSON。

#### 3.4 会话页签

当前会话为子代理会话时，顶栏显示 `[父][子]` 两个页签。数据来自引擎的会话目录。

#### 3.5 文件浏览

内置 PDF.js 查看器，位于 `assets/resources/office-viewer`，运行时解压到 `temp/`。Office 文件在 Windows 经 Office 或 WPS 的 COM 接口转 PDF，在 Linux 调用 `soffice` headless。转换失败时提取纯文本。

#### 3.6 自动化任务

任务的目录、详情、打开原会话、删除在客户端完成。新建任务由 Agent 调用 `schedule_create` 完成。任务数据存于服务端，重启后仍然存在。

### 四、外观

#### 4.1 风格包

仓库含六套风格包：素纸 Papercraft、霜玻 Frost、荧光屏 Phosphor、樱岚 Sakura、苏黎世 Swiss、iOS 玻璃。

每套包含 `pack.json`、`theme-light.json`、`theme-dark.json`、`metrics.json`，以及 `skin/`、`widgets/` 两层覆盖件。覆盖范围限形状、描边、图案与颜色。背景由 Canvas 绘制，浅色与深色各有一份完整色板。

`uiAbi` 与宿主不一致时整包拒绝装载并记录原因，当前为 3。包内缺失的文件使用内置版本。

预览图由 `misc/tools/stylepack-render` 离线生成。该工具将 `source/qml` 与覆盖件合并为一个 ui 目录，用 QML 单例替换宿主的 C++ 单例，再由 `qml.exe` 渲染。

### 五、工程

#### 5.1 构建清单同步

CMake 用 `GLOB_RECURSE CONFIGURE_DEPENDS` 收集源文件，`.vcxproj` 手工列举。新增 `.cpp` 时容易只更新一侧。

`misc/tools/vcxproj-sync.py` 以磁盘为基准双向比对，检查项分五组。

| 组 | 检查项 |
|---|---|
| 引用完整性 | `MISSING-UNIT`、`MISSING-MOC`、`UNLISTED-HDR`、`UNREFERENCED` |
| 反向检查 | `STALE`、`EXTRA-UNIT`、`KIND-MISMATCH` |
| 重复与写法 | `DUPLICATE`、`DUPLICATE-KIND`、`PATH-STYLE`、`CASE-MISMATCH` |
| 分组 | `FILTERS-MISS`、`FILTERS-ORPHAN`、`FILTERS-DUP`、`FILTERS-NODEF` |
| 扫描范围 | `ROOTS-DRIFT` |

`--fix` 补齐缺失条目与分组，重复执行结果相同。

#### 5.2 生成物

`assets/resources/config/highlight-rules.json` 是代码块高亮的唯一来源，含 39 种语言、377 条规则。该文件由 `misc/tools/gen-highlight-rules.py` 生成。CI 用 `--check` 重新渲染并比对，不读取磁盘上的现有文件作为依据。

#### 5.3 分发

Qt 与 MSVC 运行库位于 `<exe>/dependence/`。Windows 默认不搜索 exe 所在目录的子目录，因此由 exe 自身的 manifest 声明私有程序集。`QtWebEngineProcess.exe` 与 WebEngine 资源路径在启动时指定。

持久化数据位于 `<exe>/data`，临时文件位于 `<exe>/temp/run-<uuid>`，启动时清理上一轮遗留。这两个位置不使用 `%LOCALAPPDATA%` 与 `%TEMP%`：沙箱环境可能不可写，且会把数据分散到用户目录。

## 架构

```text
┌─ 外壳（QML + C++）──────────────────────────────────────────────────
│  会话栏 · 会话区（消息 / 输入 / 轨迹）· 面板栏
│  标题栏 · 设置 · 账户 · 插件市场 · 扩展管理 · 外观
└──────────────────────────────┬─────────────────────────────────────
                               │ HostUi 注入点 + Virtual* 纯虚接口
┌──────────────────────────────┴─────────────────────────────────────
│  扩展接口层：C ABI 3 · .ext 包 · 工具扩展（DLL / COM / JSON）· 后端接管
└──────────────────────────────┬─────────────────────────────────────
                ┌──────────────┼──────────────┐
          DSH（内置 Node）   ulincore      Codex / WorkBuddy
```

## 仓库结构

```text
source/
├── CMake/              CMake 入口、预设与 Linux 构建/部署/打包脚本
├── include/            shared + windows-64 + linux-64 头文件（与 src 同构分层）
├── src/                同名目录的实现；平台层按 ULINHUB_PLATFORM 二选一
├── qml/                QML 壳：basic/<功能域>、widgets/ 通用件、skin/ 可覆盖件
├── 3rdparty/libvterm/  内嵌 VT 解析器（C99）
├── manifest/           dependence 私有程序集清单
└── ULin Hub.slnx       Visual Studio 解决方案（含 .vcxproj 与 .filters）

assets/
├── resources/          图标、样式模板、qrc、PDF.js 查看器、ulin-kit 示例
├── storage/server/     Node 运行时、DSH 依赖、harness profiles（node 与 node_modules 不入库）
├── style-packs/        六套风格包与离线渲染的预览图
└── translations/       中英文 .ts

misc/
├── CI/                 规范检查、单测入口、行数统计（CI 的全部可执行逻辑）
├── tests/              Qt Test 工程（22 个测试类，被测代码按相对路径引用 source/）
├── tools/              vcxproj 同步、高亮规则生成、依赖收集、风格包渲染
└── docs/               代码规范、扩展开发、UlinCore 架构与词典
```

## 构建

### Windows

Visual Studio 侧直接打开 `source/ULin Hub.slnx`，需 Qt VS Tools 与 MSVC 2022。命令行构建走 CMake：

```powershell
cd source/CMake
cmake --preset windows-ninja          # 预设里默认 QTDIR=D:/Qt/6.11.2/msvc2022_64
cmake --build --preset windows-release
```

命令需在 Developer PowerShell 中执行，`cl.exe` 在 PATH 内。Ninja 不在 PATH 时使用 Qt 自带的 `<Qt>\Tools\Ninja`。Qt 需完整安装：`ExtensionLoader.cpp` 使用私有头 `qzipreader_p.h`，缺 `Qt6CorePrivate` 时配置中止。

### Linux

```bash
bash source/CMake/build-linux.sh release     # 产物在 x64/Linux-x64/release
bash source/CMake/package-linux.sh x64/Linux-x64/release   # 把系统 Qt 运行库收进输出目录
```

依赖 Qt 6.5+（base、declarative、webengine、webchannel、websockets）、cmake、ninja、g++。Release 构建自动执行 `stage-runtime.sh` 同步服务端运行环境。`package-linux.sh` 收集 Qt 库，并生成 `run.sh` 所需的 `LD_LIBRARY_PATH`、`QML2_IMPORT_PATH`、`QT_PLUGIN_PATH`。

Linux 平台层已接入客户端扩展 ABI 与内置服务端。工具扩展的 thunk 用 libffi 实现，COM 路径返回不支持。

### 测试

```powershell
pwsh -File misc/CI/run-tests.ps1 -Config Release            # 找 Qt/cl/ninja/cmake → 配置 → 编译 → ctest
pwsh -File misc/CI/run-tests.ps1 -Filter TestTerminalVt     # 只跑一个类
```

22 个 Qt Test 类覆盖会话目录、消息模型、DSH 事件解析、终端 VT、代码高亮、Markdown 分段、扩展装载与 thunk、UlinCore 的 Session/Storage/Types。被测代码按相对路径引用 `source/`，测试目录不复制源码。Thunk、ComCaller、ServerManager 三组测试仅限 Windows。

## 运行与数据

- 解压发布包后运行其中的 `ULin Hub.exe`。运行库在 `dependence\`，Node 运行时与 DSH 在 `resources\server\`。
- `<exe>/data` 存放持久化数据（客户端设置、`ulincore/` 配置与日志）。`<exe>/temp/run-<uuid>` 为本次进程专属临时目录，通过 `ULINHUB_TEMP_RUN` 提供给 C++ 与扩展。
- 服务端状态（harness profile、`.credentials.yaml` 等）位于 `resources/server/harness`。Linux 下固定为 `~/.local/share/ulinhub/harness`：HGFS 共享目录不支持 Unix 权限，而 `credentials-local` 插件要求 0600。
- 可以停用内置服务端，在设置中填入外部 Server URL，连接已有的 DSH。

## CI

`.github/workflows/ci.yml` 只做三件事：检出、安装工具链、调用一个脚本。共五个 job。

| job | 内容 |
|---|---|
| `test` | Windows 上装 Qt 6.11.2（含 `qtwebsockets`），运行 `run-tests.ps1` |
| `style` | `run-style.sh` → `check_style.py --ci`，按基线只报改动行 |
| `stats` | `line_stats.py --top 10`，结果写入 job summary |
| `build-files` | `vcxproj-sync.py` 比对两套工程文件与磁盘 |
| `generated` | `gen-highlight-rules.py --check` 比对生成物 |

本地运行使用同一条命令。CI 只检查，不回写。规范问题的机械修复（空行折叠、`//` 补空格、行尾）在提交前用 `check_style.py --fix` 完成。

失败时，测试步骤把输出末尾 8 行以 `::error::` 上报为 annotation。公开仓库的 job 日志需要鉴权，annotation 接口不需要。

## 文档

- [扩展（.ext）开发](misc/docs/Archive/EXTENSION_DEV.zh-CN.md)：包结构、`info.json5`、`regulation.json5`、工具注册
- [UlinCore 架构与使用](misc/docs/ULINCORE-GUIDE.zh-CN.md)、[内核内嵌说明](source/src/shared/common/agent/ulincore/README.md)
- [UlinCore 名词词典](misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md)
- [UlinCore 黑盒实测结果（2026-12-20）](misc/docs/Experiment/ULINCORE-EVAL-RESULT-20261220.zh-CN.md)：43 轮结果、失败归因、源码落点与检查建议
- [风格包说明与预览](assets/style-packs/README.md)
- [CI 与检查器](misc/CI/README.md)、[测试工程](tests/README.md)
- [代码规范](misc/docs/Regulation/CODE-STYLE.md)

## 状态

当前为 Alpha。Windows x64 可直接分发。Linux 具备构建与打包脚本。macOS 尚无平台层，CMake 在该平台直接报错。

后续工作四项：Master Core 与 Assistant Core 的多智能体协作、更多扩展（内核扩展与功能扩展）、工业软件负载、跨平台支持与独立的内置内核。

> [ulinhub.cn](https://ulinhub.cn/) 为产品站，更新滞后于代码。行为以仓库为准。
