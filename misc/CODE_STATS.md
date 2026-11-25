# ULin Hub 代码量统计

> 生成时间：2026-11-25
> 统计脚本：`misc/tools/count-lines.ps1`（默认排除构建产物与依赖，按扩展名白名单统计）

## 口径

- 统计范围：本仓库（`ULin Hub/`）+ 仓库外层的扩展源码（`..\extensions`）。
- 排除目录：`.git`、`.vs`、`x64`、`node_modules`、`bin`、`obj`、`Debug`、`Release`、`out`、`build`、`dist`、`temp`。
  - `temp/` 是分析用的临时目录（asar 解包、截图、`.obj`、草稿脚本），不属于项目代码，故排除。
- 默认不含文档（`.md`/`.txt`）和二进制文件；统计的是源码 + 配置 + 工程文件。
- 统计脚本自身不计入。

## 总览

| 范围 | 行数 | 文件数 |
|---|---:|---:|
| 主仓库（不含 `temp/`） | 117,012 | 550 |
| `..\extensions` 全部扩展 | 82,321 | 256 |
| **合计** | **199,333** | **806** |

剔除第三方与打包产物后的自有代码：**157,871 行**。

剔除项：

| 文件 | 行数 | 说明 |
|---|---:|---|
| `assets/storage/server/package-lock.json` | 9,926 | 依赖锁文件 |
| `source/3rdparty/libvterm/` | 7,000 | 第三方终端库 |
| `dsh-plugin-ui-supporter/harness/react.js` | 24,536 | React 开发版打包产物 |

## 主仓库目录分布

| 目录 | 行数 | 文件数 |
|---|---:|---:|
| `source` | 82,145 | 372 |
| `assets` | 25,774 | 114 |
| `misc` | 9,093 | 64 |

`source` 细分：

| 子目录 | 行数 | 文件数 |
|---|---:|---:|
| `src` | 37,861 | 116 |
| `qml` | 23,287 | 89 |
| `include` | 12,446 | 145 |
| `3rdparty` | 7,000 | 14 |
| 根目录 | 1,088 | 3 |
| `CMake` | 463 | 5 |

`assets` 细分：

| 子目录 | 行数 | 文件数 |
|---|---:|---:|
| `storage` | 10,566 | 3 |
| `style-packs` | 6,975 | 71 |
| `resources` | 3,692 | 12 |
| `translations` | 2,558 | 2 |
| `style-example` | 1,983 | 26 |

## 语言分布（主仓库 + 扩展）

| 类型 | 行数 | 文件数 |
|---|---:|---:|
| C++ (`.cpp`) | 72,440 | 198 |
| QML | 39,280 | 200 |
| JavaScript (`.js`/`.mjs`) | 31,783 | 22 |
| C/C++ 头文件 (`.h`/`.hpp`) | 23,318 | 254 |
| JSON | 15,033 | 55 |
| C (`.c`) | 5,901 | 9 |
| TypeScript 翻译 (`.ts`) | 2,558 | 2 |
| PowerShell | 2,458 | 24 |
| Python | 1,906 | 13 |
| 工程文件 (`.vcxproj`/`.filters`/`.slnx`) | 3,464 | 21 |
| 其他（`.yml`/`.sh`/`.qrc`/`.rc`） | 1,192 | 8 |

C/C++ 与头文件合计 **101,659 行**，是项目的绝对主体；QML 界面代码 **39,280 行**。

## 扩展明细（`..\extensions`）

| 扩展 | 行数 | 文件数 |
|---|---:|---:|
| dsh-plugin-ui-supporter | 32,930 | 37 |
| plugin-transpiler | 17,977 | 72 |
| codex-backend | 15,632 | 59 |
| workbuddy-backend | 7,031 | 28 |
| aspen-plus | 2,699 | 10 |
| aspen-plus-visual | 2,200 | 10 |
| dsh-native-desktop-pet | 1,310 | 8 |
| local-terminal | 1,225 | 11 |
| libreoffice-office | 667 | 7 |
| `_shared`（宿主头文件同步副本） | 567 | 13 |
| `deploy-extensions.ps1` | 83 | 1 |

扩展侧语言分布：C++ 29,850、JavaScript 29,334（含 React 24,536）、QML 9,426、头文件 9,184。

## 最大的文件（前 10）

| 行数 | 文件 |
|---:|---|
| 9,926 | `assets/storage/server/package-lock.json` |
| 2,380 | `source/3rdparty/libvterm/src/state.c` |
| 2,139 | `source/qml/basic/chat/Composer.qml` |
| 1,857 | `source/src/shared/qmlbridge/QmlBridge.cpp` |
| 1,729 | `assets/resources/config/highlight-rules.json` |
| 1,444 | `assets/resources/ulin-kit/index.js` |
| 1,395 | `source/src/shared/qmlbridge/TerminalBridge.cpp` |
| 1,333 | `source/src/shared/common/agent/ulincore/core/UlinCoreKernel.cpp` |
| 1,279 | `assets/translations/ulinhub_zh_CN.ts` |
| 1,279 | `assets/translations/ulinhub_en.ts` |

## 复现命令

本机默认执行策略禁止运行未签名脚本，需加 `-ExecutionPolicy Bypass`：

```powershell
# 主仓库（排除 temp）
powershell -ExecutionPolicy Bypass -File .\misc\tools\count-lines.ps1 `
  -ExcludeDirectory ".git,.vs,x64,node_modules,bin,obj,Debug,Release,out,build,dist,temp"

# 全部扩展
powershell -ExecutionPolicy Bypass -File .\misc\tools\count-lines.ps1 -Path ..\extensions

# 含文档
powershell -ExecutionPolicy Bypass -File .\misc\tools\count-lines.ps1 -IncludeDocs
```

## 备注

- `_shared` 下 567 行是宿主 `VirtualClass` 头文件的同步副本，与主仓库存在少量重复计算。
- `.ts` 为 Qt 翻译源文件（`lupdate` 产物），是否计入统计视口径而定；本表计入。
- 若把 `temp/` 也算进来，主仓库会虚增到约 51 万行（其中 39 万行是 asar 解包出的 JSON 和前端 bundle），不代表项目规模。
