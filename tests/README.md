# tests —— 单元测试工程

Qt Test 单元测试。目录结构与 `source/` 一一对应：自己的 `CMake/` 构建入口、
自己的 `.vcxproj`、`include/` + `src/` 分层，以及 `windows-64` / `linux-64` 平台层划分。

**被测的生产代码全部按相对路径引用 `source/` 下的现有文件，本目录不复制一份。**
这里只放测试自身的实现（测试类、入口、夹具）。

## 目录

ULinCore 的真实模型与复用测试单独见[黑盒实测手册](ulincore-eval/README.md)，包含业务提示、合成夹具、验收及成本对照。

```
tests/
├── CMake/
│   ├── CMakeLists.txt        测试目标的 CMake 入口（独立于 source/CMake）
│   └── CMakePresets.json     tests-windows-ninja / tests-windows-release
├── ULin Hub.Tests.vcxproj    VS 工程（source/ULin Hub.slnx 已引用它）
├── include/tests/            测试类头文件（Q_OBJECT）与 TestPaths.h
├── src/
│   ├── main.cpp              入口：遍历测试类、汇总退出码
│   ├── shared/               跨平台用例
│   └── windows-64/           仅 Windows 的用例（Thunk / 扩展 / ServerManager）
└── fixtures/                 用例读取的数据文件
```

## 构建与运行

### 一条命令（推荐，CI 用的也是这条）

```powershell
pwsh -File misc/CI/run-tests.ps1                 # Debug：配置 + 编译 + ctest
pwsh -File misc/CI/run-tests.ps1 -Config Release
pwsh -File misc/CI/run-tests.ps1 -Filter TestTerminalVt
```

脚本自己找 Qt（`-QtDir` > `QTDIR` > `QT_ROOT_DIR` > 常见安装根）、cl.exe（PATH 没有就
用 vswhere 进 DevShell）、ninja 与 cmake（PATH 没有就取 `<Qt>/Tools`），
失败即非零退出。GitHub Actions 的 `test` job 就是调这一行。

### 测试控制台（C++ 可执行文件内）

测试控制台就是 `ULin Hub.Tests.exe` 本身：菜单、模块注册、行为用例发现和分发都在
`src/shared/TestConsole.cpp`，不再依赖 PowerShell 菜单或 Python。测试类由 C++ 的
`TestEntry` 注册；行为用例由 `QMetaObject` 自动发现，`TestConsole.cpp` 只补中文显示名。

```powershell
pwsh -File misc/CI/run-tests.ps1 -Console          # 配置 + 编译 + 启动 C++ 交互式控制台

# 已经构建过时，直接运行（在 VS 里启动也会自动带上 Qt 的 PATH）
.\build\tests\ULin Hub.Tests.exe
.\build\tests\ULin Hub.Tests.exe --list-suites
.\build\tests\ULin Hub.Tests.exe --suite ulincore
.\build\tests\ULin Hub.Tests.exe --suite ulincore fillerReasoningValue
.\build\tests\ULin Hub.Tests.exe --suite plugin-market
.\build\tests\ULin Hub.Tests.exe --suite plugin-market installPluginThenRestartLoadsIt
.\build\tests\ULin Hub.Tests.exe --suite schema
.\build\tests\ULin Hub.Tests.exe --suite schema kernelGenerationRequestCarriesL1Plan
.\build\tests\ULin Hub.Tests.exe --chat
.\build\tests\ULin Hub.Tests.exe --chat --workspace build\agent-workspace --schema alternating --start simplified
echo "读一下 flag.txt，然后告诉我内容" | .\build\tests\ULin Hub.Tests.exe --chat
.\build\tests\ULin Hub.Tests.exe --unit TestTerminalVt
```

交互菜单：1 单元测试（可再选单个 QTest 类或全部）、2 ULinCore 行为测试（12 项）、
3 插件市场行为测试（6 项）、4 离线 Schema 实验（11 项）、5 与真实 ULinCore Agent 对话。无参数运行等于 `--menu`；
`ctest` 仍然传具体 QTest 类名，兼容原有直接调用方式。

`2` 对应 `TestUlinCoreBehavior`：用脚本化模型驱动真实的 `UlinCoreKernel` 和临时工作区，
覆盖回合、原生工具边界、链定义与重启复用、约束、多分支、变量填充、规则生成、
rawGen、非法定义和取消。`3` 对应 `TestPluginMarketBehavior`：真实
`PluginMarketController` / `PluginMarketClient` / `DshApiClient` 对接本机
`QTcpServer` 模拟的 `/dsh-market/*` 服务，覆盖加载列表、安装、重启加载、构建脚本
批准重试、安装失败、升级/卸载和 pnpm store 自愈。`4` 对应 `TestSchemaDisplay`：
离线核对 Full/Alternating 展示方案、实际编码后的公共元数据简版、默认路径一致性，以及
`Kernel` 生成期请求携带的展示方案；不需要启动 UI 或真实模型即可覆盖这些路径。

`5` 或 `--chat` / `--agent` 是通用 Agent 对话入口，**不加入 ctest 默认列表**：
默认读取 `x64/Release/data/ulincore/settings.json` 的 provider、模型、API key 和权限，
创建同一个持续会话，每条输入按用户消息交给真实 `UlinCoreKernel`；文本、工具调用
（含 `stepId`、arguments、metadata）和工具结果都打印到 stdout。
支持交互菜单输入、`echo ... | --chat` 管道、`--chat "消息"` 单条发送；消息里的 `/it` 等
仍按 Agent 自己的命令处理。控制台自身命令：

```text
/schema [full|alternating|weighted [full|simplified]]   查看/切换当前会话的 Schema 展示（下一条消息生效）
/help                                控制台命令帮助
/exit 或 /quit                       退出
```

启动时也可用 `--schema alternating --start simplified`，或环境变量
`ULINCORE_SCHEMA_MODE=alternating`、`ULINCORE_SCHEMA_START=simplified`；
简版形态可用 `--schema-shape skeleton|keys|reference|omit` 或环境变量
`ULINCORE_SCHEMA_SHAPE` 选择（默认 `skeleton`，即去说明完整字段骨架）。
`--workspace <dir>` / `ULINCORE_AGENT_WORKSPACE` 指定工作区（默认在构建树下的
`agent-workspace`），`ULINCORE_AGENT_SETTINGS` 指定别的设置文件，
`ULINCORE_AGENT_INTENTS` 指定会话共享的 intents 文件，`ULINCORE_AGENT_MODEL` 覆盖模型 id，
`ULINCORE_AGENT_TIMEOUT_MS` 覆盖单回合等待上限（默认 300000）。这会给真实模型发请求并
消耗 API 用量；默认只读写构建树内的测试工作区和 intents 文件，不改用户数据。
消息里含双引号或需要输入 `/it ...` 这类多参数命令时，建议用管道/脚本逐行写入 stdin
（Windows PowerShell 直接传字符串参数会吞掉内嵌的双引号）。

### CMake（命令行，预设）

已经自己配好工具链时可以直接用预设：

```bash
cmake --preset tests-windows-ninja          # 产物在 build/tests/
cmake --build --preset tests-windows
ctest --preset tests-windows                # 27 个测试类，一个类一条记录
ctest --test-dir build/tests -R TestThunk --output-on-failure   # 只跑一个类
```

不带 preset 时等价于：

```bash
cmake -S tests/CMake -B build/tests -G Ninja -DCMAKE_BUILD_TYPE=Debug
cmake --build build/tests
ctest --test-dir build/tests --output-on-failure
```

`QTDIR` 环境变量优先于 `-DCMAKE_PREFIX_PATH`，与 `source/CMake` 的约定一致。

### 主工程顺带构建

`source/CMake` 的 `ULINHUB_BUILD_TESTS`（Windows 默认 ON）会
`add_subdirectory` 到本目录，配一次主工程就能一起编：

```bash
cmake --preset windows-ninja
cmake --build --preset windows-release --target ulinhub_tests
ctest --test-dir build -R Test --output-on-failure
```

### Visual Studio

`source/ULin Hub.slnx` 里已经引用 `..\tests\ULin Hub.Tests.vcxproj`，
打开解决方案直接编/调试即可。工程已把调试工作目录设成仓库根，
用例靠 `TestPaths.h` 定位 `fixtures/`。

测试程序**不走** `source/manifest/dependence.deps.manifest` 那套私有程序集
（那份清单是给主程序用的，既没有 `Qt6Testd.dll`，也没有不可再分发的调试版 CRT）。
Qt 的 dll 靠 PATH 找：ctest 用 `ENVIRONMENT_MODIFICATION` 前插 Qt 的 `bin`，
VS 用 `LocalDebuggerEnvironment`；在命令行里直接跑 exe 时要自己把
`<Qt>\6.11.2\msvc2022_64\bin` 加进 PATH。

## 用例清单

| 测试类 | 覆盖 | 平台 |
|---|---|---|
| TestDshEventParser | mux 事件 JSON → 文本/思考/回复/工具调用/工具结果 | 共用 |
| TestCodeHighlighter | 高亮规则加载、别名归一、HTML 转义、缓存 | 共用 |
| TestModelSelection | 模型目录、思考档位、providers/settings 回包解析、增删模型 | 共用 |
| TestSessionCatalog | 会话/工作区解析、归档、自动选中、快照合并 | 共用 |
| TestSettingsStore | 设置文件读写与默认值 | 共用 |
| TestClientSettings | 客户端设置项解析与落盘 | 共用 |
| TestLogger | 日志级别与落盘 | 共用 |
| TestTranslationManager | 语言包选择与回退 | 共用 |
| TestPluginMarketModel | 插件市场模型、预设默认值的 patch 形状 | 共用 |
| TestDshApiClient | 基址/令牌处理、流开关的默认行为 | 共用 |
| TestFulfilmentParser | `IntentFulfilmentParser::parse` 解析 `/it` 履行请求，覆盖名称、参数、`->` 元数据、`Intent` 定义块及错误分支 | 共用 |
| TestBinding | `$ref` 值池、模板渲染、`when` 条件、参数绑定、Schema、链引用静态校验 | 共用 |
| TestUlinCoreTypes | Message/IntentCall/Usage/IntentResult 的 JSON 契约、结果截断 | 共用 |
| TestUlinCoreStorage | IntentStore（原子写、坏文件、catalogText）与 Journal（JSONL） | 共用 |
| TestUlinCoreSession | 消息账本追加、用量累计、快照/恢复、信号 | 共用 |
| TestUlinCoreTurn | 回合开始与结束、定义保存失败、重试用量、取消与迟到回包 | 共用 |
| TestUlinCoreFiller | Filler 只读调查、类型校验、取消预算与嵌套链填充 | 共用 |
| TestUlinCoreBehavior | ULinCore 端到端行为：Chat、原生工具安全、链定义复用、约束、多分支、填充、生成、rawGen、非法定义、取消 | 共用 |
| TestPluginMarketBehavior | 插件市场端到端行为：列表加载、安装、重启加载、构建脚本批准、安装失败、升级/卸载、pnpm store 自愈 | 共用 |
| TestSchemaDisplay | 工具 Schema 展示实验：Alternating 交错简化与参照目标、Full 全量对照、协议编码与生成期请求集成 | 共用 |
| TestMarkdownSegmenter | `split()` 的代码围栏切分（流式未闭合围栏、多块、语言标注） | 共用 |
| TestSessionCommands | DSH RPC 载荷形状：必填/可省键、事件归一化与去重 | 共用 |
| TestTerminalVt | VT 字节 → 网格：SGR/光标/标题/回滚/改尺寸/键盘回写/宽字符 | 共用 |
| TestThunk | x64 调用约定机器码（含 15/16 参数栈帧边界）、DllCaller | Windows |
| TestClientExtension | 扩展目录、加载/卸载的文件系统语义、DLL 占用 | Windows |
| TestExtensionToolHost | 工具扩展宿主、命名管道往返 | Windows |
| TestServerManager | 出厂 settings.yaml 契约、默认状态 | Windows |

### 内嵌 libvterm

`TestTerminalVt` 依赖 `source/3rdparty/libvterm` 的 9 个 C99 编译单元：CMake 侧 `GLOB` 后直接加进目标，
`.vcxproj` 侧逐条列举。两边都按主工程口径处理（`CompileAsC`、`SDLCheck=false`、
`_CRT_SECURE_NO_WARNINGS`、`TreatWarningAsError=false`），上游文件零改动。

### 还没覆盖的

- **QML / 界面层**：`source/qml/**` 与 `qmlbridge` 需要 `QQmlEngine` 才能跑，属于集成测试；
- **真实网络**：`DshApiClient` 只验了未连接时的默认行为，HTTP/mux 往返要起服务端；
- **`UlinCoreIntentPlanner` 的路由判定**：`plan()/planExecution()` 与其 `validate*` 是纯逻辑，但同文件的
  `dispatch()` 直接引用四个 Runner 实现，单独链接会牵出 Kernel。要覆盖得先做一个只含 Runner 接口的
  测试替身，成本高于收益，暂时留白；
- **扩展 ABI**：`TestThunk` 覆盖了调用约定与栈帧，但真实第三方 DLL 的装载矩阵仍靠扩展仓库自测。

### 没有迁过来的三条

`misc/legacy-tests` 里的 `TestMarkdownPreprocess` 与 `TestHistoryManager` 没有迁过来：
被测类（`MarkdownPreprocess`、`CacheHistoryManager`/`HistoryManager`）在当前代码里
已经不存在，测试再留着只会是死代码。

`TestSessionPrefetcher` 迁移时还在，后来 `SessionPrefetcher` 被整体删除
（它和 `source/src/shared/network/` 一起消失，主工程与 CMake 都不再引用），
测试工程成了唯一还在指它的地方，配置期就报「Cannot find source file」。
所以这一条和它的生产代码引用一并清掉了；将来预取逻辑换个类落位，再按类名重建用例。

## 加一个用例

1. `include/tests/TestXxx.h`：`class TestXxx : public QObject`，`private slots:` 写用例；
2. `src/shared/TestXxx.cpp`（平台相关就放 `src/windows-64/`），`#include "TestXxx.h"`；
3. `src/main.cpp` 的 `kTests` 表加一行；
4. `CMake/CMakeLists.txt` 的 `ULINHUB_TEST_CLASSES` 加一行（一个类一条 ctest 记录）；
5. `.vcxproj` + `.vcxproj.filters` 补 `<ClCompile>` 与 `<QtMoc>`；
6. 用例引用了新的生产类时，把它的 `.cpp` 加进 `ULINHUB_PRODUCTION_SOURCES`，
   带 `Q_OBJECT` 的头再加进 `ULINHUB_PRODUCTION_HEADERS`（漏了会在链接期报未解析符号）。

CMake 侧用 `GLOB CONFIGURE_DEPENDS` 收集 `src/**`，所以第 1、2 步新加的 `.cpp`
不用手动登记；`.vcxproj` 是手工列举（与主工程一致）。

## 与 legacy 工程的差别

`misc/legacy-tests` 保留作为历史归档，不再参与任何构建。新工程修掉了它的几个硬伤：

- **路径全错**：legacy 的 `.vcxproj` 还写着 `..\source\src\ExtensionSystem\Thunk.cpp`
  这类目录重组前的路径，早就编不过了；新工程按 `src/shared` / `src/windows-64` 重新指。
- **被测接口对不上**：`extractToolCall` → `extractIntentCall`、`followSession` →
  `openStreams`、出厂 settings 的 `models: []` → 留空注释头、归档会话不再自动选中，
  这些漂移都已按当前实现改过断言。
- **临时目录写 %TEMP%**：CI / 沙箱里 `%TEMP%` 未必可写，`QTemporaryDir::isValid()`
  会直接 false。ctest 现在把 `TEMP`/`TMP` 钉在 `build/tests/tmp`。
- **夹具路径靠当前目录**：改为 `TestPaths.h` 从当前目录/exe 目录向上找仓库根。
- **一个类失败整个 exe 只报一次**：现在每个测试类一条 ctest 记录，红的是哪一类一目了然。
