# ULin Hub

**English** | [简体中文](README.zh-CN.md)

ULin Hub is a desktop workbench for agent workloads built on Qt 6. The program consists of a shell, an extension interface layer and a kernel. The shell provides sessions, terminal, files and appearance. The extension interface layer defines the interface between shell and kernel. The kernel executes conversation turns and tool calls. The kernel is replaceable.

Current version `alpha-0.1.6a` (`source/include/*/common/ClientInfo.h`). The main platform is Windows 10/11 x64. Linux x64 has build and packaging scripts. Requires Qt 6.5 or later; the Visual Studio projects pin Qt 6.11.2 and MSVC 2022.

## Layers

| Layer | Responsibility | Location |
|---|---|---|
| Shell | Session bar (`SessionBar`), conversation area, panel bar (`PanelBar`), appearance, native window | `source/qml/`, `source/src/shared/` |
| Extension interface layer | C ABI, pure-virtual interfaces, `.ext` packages, UI injection points, backend takeover | `source/include/shared/VirtualClass/`, `source/src/*/ExtensionSystem/` |
| Kernel | Conversation turns, tool calls, model adapters | Bundled DSH, `ulincore`, kernels registered by extensions |

### How shell and kernel connect

The default kernel is DeepSeek Harness. Release packages contain `node.exe` and `node_modules/@deepseek-ai/dsh`; neither is tracked. The bundled DSH is `0.3.0-rc.4` and the Node runtime is `24.24.0` (DSH 0.3.0 requires Node `^24.22.3 || >=26.13.1`). `ServerManager` starts the process, discovers the port and writes the harness profile.

`ClientRuntime` registers `ulincore` as a master agent in the same registry as the Codex and WorkBuddy kernels registered by extensions. Once a kernel is selected, `session/prompt` is handled by it. During takeover, `DshApiClient` routes its RPC and data stream through `VirtualApiHost` and `VirtualApiSink` to the extension. The session catalog, message list and trace view contain no kernel-specific code, so a kernel switch requires no change there.

## Features

Five groups follow: extensions, kernel, interface, appearance, engineering.

### 1. Extensions

#### 1.1 UI injection points

`HostUi.registerItem()` exposes 13 named positions.

| Position | Contents |
|---|---|
| `shell` | Shell root node |
| `titleBar` | Title bar |
| `topBar` | Top bar |
| `sessionBar` | Session bar |
| `sessionBar.extDock` | Extension dock in the session bar footer |
| `panelBar` | Panel bar |
| `panelBarDock.extDock` | Extension dock of the panel bar |
| `composer` | Input area |
| `composer.commandButton` | Command button slot in the input area |
| `composer.commandPanel` | Command panel slot in the input area |
| `messageList` | Message list |
| `settingsPage` | Settings page |
| `pluginData.host` | Plugin data area |

An extension obtains the host object and attaches its own QML with `setParentItem`. Shell code is not modified.

Host capabilities are split by `VirtualHostServices` into five interfaces: `Chat`, `Settings`, `Command`, `FileBrowser`, `PluginMarket`. Each interface declares only the methods its domain needs. The full `Q_INVOKABLE` surface of the host `QObject` is not exposed.

#### 1.2 Binary interface

The host exports `ULinHubHostAbiVersion` and registry lookups through `extern "C"`. The current ABI version is 3. Parameters and return values are restricted to POD types.

Pure-virtual interfaces reside in `source/include/shared/VirtualClass/`. Declaration order is vtable slot order; new methods may only be appended. IIDs use the fixed `com.ulinhub.*` prefix.

A `.ext` package is a ZIP file.

| Entry | Contents |
|---|---|
| `info.json5` | Name, version, `ABIVersion` |
| `main.dll` | Extension implementation |
| `regulation.json5` | Mapping from exported functions to tools |
| `AttachedPlugin/` | Optional, additional content |

When `ABIVersion` does not match the host, the host loads `main.dll` and skips the `ui/` directory. The remaining parts of the extension work as usual.

#### 1.3 Tool extensions

Tool extensions have three execution paths.

| Path | Call mechanism |
|---|---|
| Native DLL | Calls an exported function |
| COM | `IDispatch` automation; the ProgId must be allow-listed |
| JSON | Calls by the parameter description in JSON |

On Windows the host generates x64 thunk machine code at runtime from the parameter and return descriptions, converting a uniform argument array into the actual calling convention of the target function. On Linux it calls through libffi with a runtime signature. `InterfaceType = "com"` returns unsupported on Linux.

The dispatch chain is named pipe → thread pool → caller → reply.

### 2. Kernel

#### 2.1 ulincore

`ulincore` is an in-house kernel. It does not use the DSH session protocol.

The Planner selects an execution shape from the `Intent` definition and the fulfilment request. When a user fulfils an existing Intent through `/it`, the Planner defaults to the first non-empty field in this order.

| Field | Form | Behaviour |
|---|---|---|
| `executor` | Native | Calls a local executor |
| `chain.steps` | Chain | Executes a chain of steps |
| `prompt` | PromptTurn | Passes the request to the model |

A Planner selects the route, a Runner executes it, and `TurnFulfiller` drives the multi-step loop over model and tools.

Cancellation and new turns use a generation counter, which invalidates older callbacks. Each turn has a step limit, and results are truncated when too long.

The model layer implements three capabilities: streaming deltas, tool calls and usage reporting. An OpenAI-compatible adapter and a deterministic Echo model for loopback tests are included.

There are five built-in tools: `read_file`, `list_dir`, `write_file`, `search_text`, `output`. Paths are checked by `resolveInside()` and confined to the workspace. Paths containing `..` or pointing outside it are rejected.

### 3. Interface

#### 3.1 Panel bar

A block in the panel bar can be dragged out into a separate window. The implementation reparents the same `PanelBar` instance, so the slot and the floating window share one set of contents. Terminals, web pages and file browsers keep the same session before and after the drag.

Past a drag threshold the panel becomes a frameless temporary window that follows the cursor. Releasing inside the original area reattaches it; releasing outside detaches it and frees the layout space.

#### 3.2 Terminal

VT parsing is performed by an embedded libvterm: nine C99 translation units with no external dependencies. The result is a cell grid passed to `TerminalVtModel`, which `TerminalView.qml` paints cell by cell. Wide-character continuation cells, scrollback and 256-colour indices are handled in C++.

The data source is the DSH `terminal/attach` frame stream. Constraints:

- The first frame must be a snapshot.
- The pending queue is capped at 8 MB; beyond that the connection is dropped and a new snapshot is requested.
- The first frame and snapshot arrival each have a 5 s watchdog.
- Gap recovery is limited to three retries.

The xterm.js and WebChannel rendering paths were removed. The compatibility interface used by extension backends remains.

#### 3.3 Trace view

The trace view and the message list read the same `session/follow` stream, so their data is identical. The view is grouped by turn and step and shows duration, TTFT and token usage. The raw JSON can be expanded.

#### 3.4 Session tabs

When the current session is a sub-agent session, the top bar shows two tabs, `[parent]` and `[child]`. The data comes from the engine's session catalog.

#### 3.5 File browsing

A PDF.js viewer is bundled at `assets/resources/office-viewer` and extracted to `temp/` at runtime. Office files are converted to PDF through the Office or WPS COM interface on Windows, and through headless `soffice` on Linux. If conversion fails, plain text is extracted.

#### 3.6 Scheduled tasks

Listing, detail, open-original-session and delete are handled by the client. Creation is performed by the agent through `schedule_create`. Task data is stored on the server and survives restarts.

### 4. Appearance

#### 4.1 Style packs

The repository contains six style packs: Papercraft, Frost, Phosphor, Sakura, Swiss and iOS Glass.

Each pack contains `pack.json`, `theme-light.json`, `theme-dark.json`, `metrics.json`, plus two override layers, `skin/` and `widgets/`. Overrides are limited to shape, stroke, pattern and colour. Backgrounds are painted with Canvas, and the light and dark schemes each have a complete palette.

When `uiAbi` does not match the host, the whole pack is rejected and the reason logged; the current value is 3. Files missing from a pack fall back to the built-in version.

Previews are generated offline by `misc/tools/stylepack-render`. The tool merges `source/qml` and the overrides into one ui directory, replaces the host's C++ singletons with QML stand-ins, and renders with `qml.exe`.

### 5. Engineering

#### 5.1 Build manifest sync

CMake collects sources with `GLOB_RECURSE CONFIGURE_DEPENDS`, while `.vcxproj` lists them by hand. Adding a `.cpp` therefore easily updates only one side.

`misc/tools/vcxproj-sync.py` treats the disk as the baseline and compares both directions. The checks fall into five groups.

| Group | Checks |
|---|---|
| Reference completeness | `MISSING-UNIT`, `MISSING-MOC`, `UNLISTED-HDR`, `UNREFERENCED` |
| Reverse checks | `STALE`, `EXTRA-UNIT`, `KIND-MISMATCH` |
| Duplicates and notation | `DUPLICATE`, `DUPLICATE-KIND`, `PATH-STYLE`, `CASE-MISMATCH` |
| Groups | `FILTERS-MISS`, `FILTERS-ORPHAN`, `FILTERS-DUP`, `FILTERS-NODEF` |
| Scan roots | `ROOTS-DRIFT` |

`--fix` adds missing entries and groups. Repeated runs produce the same result.

#### 5.2 Generated files

`assets/resources/config/highlight-rules.json` is the single source for code-block highlighting, with 39 languages and 377 rules. The file is produced by `misc/tools/gen-highlight-rules.py`. CI renders it again with `--check` and compares the result; the file on disk is not used as the reference.

#### 5.3 Distribution

Qt and MSVC runtime libraries reside in `<exe>/dependence/`. Windows does not search subdirectories of the executable directory by default, so a private assembly is declared in the executable's own manifest. `QtWebEngineProcess.exe` and the WebEngine resource paths are set at startup.

Persistent data resides in `<exe>/data`; temporary files in `<exe>/temp/run-<uuid>`, with the previous run cleaned at startup. These locations are used instead of `%LOCALAPPDATA%` and `%TEMP%` because those may be unwritable in a sandbox and would scatter data into the user profile.

## Architecture

```text
┌─ Shell (QML + C++) ────────────────────────────────────────────────
│  Session bar · Conversation (messages / composer / trace) · Panel bar
│  Title bar · Settings · Account · Plugin market · Extensions · Appearance
└──────────────────────────────┬─────────────────────────────────────
                               │ HostUi slots + Virtual* interfaces
┌──────────────────────────────┴─────────────────────────────────────
│  Extension layer: C ABI 3 · .ext packages · tool extensions · takeover
└──────────────────────────────┬─────────────────────────────────────
                ┌──────────────┼──────────────┐
          DSH (bundled Node)  ulincore    Codex / WorkBuddy
```

## Layout

```text
source/
├── CMake/              CMake entry, presets, Linux build/deploy/package scripts
├── include/            shared + windows-64 + linux-64 headers (mirrors src/)
├── src/                matching implementation; one platform layer selected by ULINHUB_PLATFORM
├── qml/                QML shell: basic/<domain>, widgets/, skin/ overridables
├── 3rdparty/libvterm/  embedded VT parser (C99)
├── manifest/           private-assembly manifest for dependence/
└── ULin Hub.slnx       Visual Studio solution (with .vcxproj and .filters)

assets/
├── resources/          icons, style templates, qrc, PDF.js viewer, ulin-kit samples
├── storage/server/     Node runtime, DSH dependencies, harness profiles (node and node_modules untracked)
├── style-packs/        six style packs and rendered previews
└── translations/       Chinese and English .ts

misc/
├── CI/                  style checks, test entry, line stats (all executable CI logic)
├── tests/              Qt Test project (22 test classes; production code referenced by relative path)
├── tools/              vcxproj sync, highlight-rule generator, dependency collection, pack renderer
└── docs/               code style, extension development, UlinCore architecture and dictionary
```

## Build

### Windows

Open `source/ULin Hub.slnx` in Visual Studio with Qt VS Tools and MSVC 2022, or build from the command line with CMake:

```powershell
cd source/CMake
cmake --preset windows-ninja          # the preset defaults QTDIR to D:/Qt/6.11.2/msvc2022_64
cmake --build --preset windows-release
```

Run these from a Developer PowerShell so `cl.exe` is on `PATH`. If Ninja is not on `PATH`, use the copy under `<Qt>\Tools\Ninja`. Qt must be a full installation: `ExtensionLoader.cpp` uses the private header `qzipreader_p.h`, and configuration stops without `Qt6CorePrivate`.

### Linux

```bash
bash source/CMake/build-linux.sh release     # output in x64/Linux-x64/release
bash source/CMake/package-linux.sh x64/Linux-x64/release   # collect Qt runtime into the output dir
```

Requirements: Qt 6.5+ (base, declarative, webengine, webchannel, websockets), cmake, ninja, g++. A Release build runs `stage-runtime.sh` to sync the server runtime. `package-linux.sh` collects the Qt libraries and prepares the `LD_LIBRARY_PATH`, `QML2_IMPORT_PATH` and `QT_PLUGIN_PATH` needed by `run.sh`.

The Linux platform layer covers the client extension ABI and the embedded server. The tool-extension thunk is implemented with libffi; the COM path returns unsupported.

### Tests

```powershell
pwsh -File misc/CI/run-tests.ps1 -Config Release            # find Qt/cl/ninja/cmake → configure → build → ctest
pwsh -File misc/CI/run-tests.ps1 -Filter TestTerminalVt     # a single class
```

The 22 Qt Test classes cover the session catalog, message model, DSH event parsing, terminal VT, code highlighting, Markdown segmentation, extension loading and thunks, and UlinCore's Session, Storage and Types. Production code is referenced from `source/` by relative path; nothing is copied into the test tree. The Thunk, ComCaller and ServerManager groups are Windows-only.

## Running and data

- Unpack a release and run its `ULin Hub.exe`. Runtime libraries are in `dependence\`; the Node runtime and DSH are in `resources\server\`.
- `<exe>/data` holds persistent data (client settings, `ulincore/` configuration and logs). `<exe>/temp/run-<uuid>` is the per-process temporary directory, published to C++ and extensions as `ULINHUB_TEMP_RUN`.
- Server state (harness profiles, `.credentials.yaml`) resides in `resources/server/harness`. On Linux it is fixed at `~/.local/share/ulinhub/harness`: HGFS shares do not support Unix permissions, and the `credentials-local` plugin requires mode 0600.
- The embedded server can be disabled. Enter an external server URL in the settings to connect to an existing DSH.

## CI

`.github/workflows/ci.yml` performs three tasks: checkout, toolchain installation, and one script call. It defines five jobs.

| Job | Contents |
|---|---|
| `test` | Installs Qt 6.11.2 (with `qtwebsockets`) on Windows and runs `run-tests.ps1` |
| `style` | `run-style.sh` → `check_style.py --ci`, reporting only changed lines against a baseline |
| `stats` | `line_stats.py --top 10`, written into the job summary |
| `build-files` | `vcxproj-sync.py` compares both project files against disk |
| `generated` | `gen-highlight-rules.py --check` compares the generated artifact |

Local runs use the same commands. CI checks only and never writes back. Mechanical style fixes (blank-line folding, `//` spacing, line endings) are applied before committing with `check_style.py --fix`.

On failure the test step reports the last 8 lines of output as an annotation via `::error::`. Job logs in a public repository require authentication; the annotation API does not.

## Documentation

- [Extension (.ext) development](misc/docs/Archive/EXTENSION_DEV.zh-CN.md): package layout, `info.json5`, `regulation.json5`, tool registration
- [UlinCore architecture and usage](misc/docs/ULINCORE-GUIDE.zh-CN.md), [kernel notes](source/src/shared/common/agent/ulincore/README.md)
- [UlinCore dictionary](misc/docs/Dictionary/ULINCORE-DICTIONARY.zh-CN.md)
- [UlinCore black-box evaluation result (2026-12-20)](misc/docs/Experiment/ULINCORE-EVAL-RESULT-20261220.zh-CN.md): 43-round results, failure attribution, source locations, and checks
- [Style packs and previews](assets/style-packs/README.md)
- [CI and checkers](misc/CI/README.md), [test project](tests/README.md)
- [Code style](misc/docs/Regulation/CODE-STYLE.md)

## Status

Currently Alpha. Windows x64 is directly distributable. Linux has build and packaging scripts. macOS has no platform layer; CMake reports an error on that platform.

Four items remain: Master Core and Assistant Core multi-agent collaboration, more extensions (kernel and feature), industrial-software workloads, and cross-platform support with an independent built-in kernel.

> [ulinhub.cn](https://ulinhub.cn/) is the product site and lags behind the code. The repository is the reference for behaviour.
