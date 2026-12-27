# 内置 DSH 升级到 0.3.0-rc.4 记录

日期：2026-12-22

## 目标与结果

- 服务端：`@deepseek-ai/dsh@0.2.1-rc.5` → `0.3.0-rc.4`（npm `latest`）。
- Node：`24.9.0` → `24.24.0`（0.3.0 要求 `^24.22.3 || >=26.13.1`）。
- Windows 与 Linux 的 `assets/storage/server` 运行时都已更新；`source/CMake/stage-runtime.sh`
  的默认 `NODE_VERSION` 同步为 `v24.24.0`。
- `x64/Release` 已重新构建客户端并把服务器运行时同步进去，现有发布 profile
  在启动时完成自动迁移。
- D 盘安装实例 `D:\Program Files\ULinHub` 也已同步：新客户端 exe、服务端运行时、
  `resources/ui`、`resources/translations`（保留原 `extensions`、`dependence`、
  `webengine` 与全部 harness/data），旧 profile 已通过首次启动自动迁移。

服务端资源仍按既有口径裁剪：

| 位置 | 升级前 | 升级后（含 pnpm / Node） |
|---|---|---|
| `assets/storage/server/node_modules` | 241.2 MB | 231.2 MB（其中 pnpm 约 23 MB） |
| `assets/storage/server` 整目录（含 Windows/Linux Node） | 450.6 MB | 439.7 MB |

`x64/Release/resources/server` 还包含约 582 MB 的既有用户 harness/profile 数据，
不在裁剪统计口径内；其 `node_modules` 与 `assets/storage/server` 相同（231.2 MB）。

2026-10-24 的旧裁剪记录在 `misc/docs/archive/SERVER-ASSETS-TRIM.zh-CN.md`，
新的可重复执行脚本是 `misc/tools/prune-server-assets.py`（默认 dry-run，`--apply` 才删除）。

## 服务端与 profile

### 0.3.0 的破坏性变化

- Token 认证迁到 `@deepseek-ai/dsh-host-authentication-token`；`Connection` 不再有
  `authenticatedUrl`。旧 profile 的 `dsh-url-printer` 会失败，`api-account-controller`
  包已从 DSH 中移除（账号 RPC 改由 `dsh-deepseek-account` 提供）。
- Agent 预设必须换成 `dsh-web-app/presets` 的 5 个新文件
  （`standard/chat/ptc/minimal/cordis`）；旧预设引用的
  `dsh-tool-subagent-control/list-agents` 子路径已删除，`session/create` 会报
  `agent-preset/invalid`。
- 旧 profile 中 `api-account-controller`/`url-printer` 的 id 与 name 不同，
  不能直接用 `ExtensionRegistry::removePatchEntry`；`ServerManager` 里新增了按 id
  删除行块（含更深缩进的子行）的迁移逻辑。

### 自动迁移

`ServerManager::migrateLegacyProfileRows`（启动时、`ensureAgentPresets` 之前执行）：

1. 删除 `api-account-controller` 与 `url-printer` 行，清理 profile 下的
   `node_modules/dsh-url-printer`；
2. 幂等补上 `authentication-token` 行；
3. 保留用户其它顶层行与插件行。

`ServerManager::ensureAgentPresets` 用带版本标记的 managed 区管理预设：

```yaml
# BEGIN ULin Hub managed presets (generated from @deepseek-ai/dsh-web-app)
# ulin-presets-revision: 0.3.0-rc.4
...
# END ULin Hub managed presets
```

版本取自服务端自带 `@deepseek-ai/dsh-web-app/package.json`。已有标记且版本/五个预设齐全时
跳过；旧 profile 没有标记时逐块删除旧 `preset-*` 顶层 `- insert:` 块，再追加新 managed 区；
非 preset 的用户行不动。预设文件缺失时保留原状并告警，不会删掉旧预设。

模板文件 `assets/storage/server/harness/profiles/web/cordis.patch.yml` 已同步为
managed 区 + 新认证行。迁移单元测试覆盖 CRLF 旧 profile：读写统一归一到 LF，
避免 Windows `QIODevice::Text` 把 `\r\n` 二次翻译成 `\r\r\n`。

### 第三方 profile 插件（运行时数据）

0.3.0 会跳过 peer 范围不满足的插件。`x64/Release/resources/server/harness/profiles/web`
中的插件已升级为兼容版本（这部分属于运行时数据，不入版本库）：

- `dshmarket` 1.66.32 → 1.88.6
- `dsh-pet` 0.4.13 → 0.4.14
- `dsh-context` 0.91.0 → 0.97.0
- `dsh-whale-widget` 0.4.2 → 0.4.3
- `aspen-plus@0.2.0` 是本地私有插件，代码仍走 `defineTool` / `ctx.tools.register`，
  只把其 `package.json` 的 `@deepseek-ai/dsh-tools` peer 范围放宽到
  `>=0.2.0-rc.2 <0.4.0`，使其通过 0.3.0 兼容预检。

如重新生成发布包/重置该 profile，需要重新安装这些兼容版本；插件市场默认安装路径的
`pnpm` 仍是 0.3.0 插件管理所需组件，裁剪时必须保留 `node_modules/pnpm`。

D 盘实例的 profile 另有 `dsh-term-dict`，已从 0.2.2 升级到 0.3.0；`dshmarket` 同样
升级到 1.88.6（依赖 `undici 7.30.5` / `js-yaml 4.3.3`）。D 盘 profile 没有
`dsh-pet`/`dsh-context`/`dsh-whale-widget`/`aspen-plus`，未做无关改动。

## 客户端适配

- 模型目录：`session/modelCatalog` → `models/catalog`（`ModelSelectionService`）。
- `session/control` 的 `projection` 帧：支持 `changes:[{key,val}]`，保留旧 `key/value` 兼容。
- `$events` 的 `emit` 帧：支持 `args` 数组；`api-session/error` 的 args 为
  `[sessionId, error]`，其它事件取 `args[0]`，保留旧 `data` 兼容。
- 定时任务：列表条目从 `target.sessionId` 取会话；`schedule/delete` 已移除，删除改发
  `schedule/edit` `{ request: { id, action: "delete" } }`；`rrule` 规则直接显示表达式。
- 图片附件：`session/attachment` 改为 `{ sessionId, attachment: ImageAttachmentRef }`；
  `ImageRef` 保存完整附件引用，`extractEventImages` 建立 `attachmentId` 索引，取图时
  带完整引用（`attachmentId/mediaType/bytes/width/height` 等）。
- 内置 `ulin-kit`：`ctx.tools.schemas(scope)` → `ctx.tools.getAll(scope)`（0.3.0 已移除
  `schemas()`，否则 `/api/tools-filter` 返回 500）。
- `ToolsFilter`：不再自建空 cookie 的 `QNetworkAccessManager`，改为复用
  `DshApiClient` 的已鉴权 NAM（0.3.0 自定义路由默认 `auth: 'required'`）。
- `PluginMarketClient` 继续通过 `PluginMarketController` 使用共享 NAM，请求自动带认证
  cookie；新版 dshmarket 的 `/dsh-market/registry`、`/dsh-market/installed` 正常 200。

## 验证

- `misc/CI/run-tests.ps1 -Config Release -BuildDir build/tests-upgrade`：
  26/26 测试通过（含新增 `sessionAttachmentUsesReferenceObject` 与
  `ServerManager::migrateProfileForDsh03` 的旧 CRLF profile / 幂等迁移用例）。
- 完整构建 `build/windows-ninja/Release/ULin Hub.exe` 成功。
- 裁剪后的服务端冒烟（新 Node 24.24.0 + 新模板 profile）：
  - `dsh web --port 0` 打印 `dsh web: http://127.0.0.1:<port>/?token=...`；
  - token 握手 303 + Set-Cookie；`session/create` / `agentPresets/list`（五个预设）/
    `models/catalog` / `account/getState` / `tools-filter` 带 cookie 均成功；
    旧的 `session/modelCatalog` 为 404；
  - `schedule/create` → `schedule/edit` 删除成功；
  - `x64/Release` 新客户端启动，旧 profile 自动迁移并成功握手（auth cookie、mux、
    `session/list loaded (4 items)`、`models/catalog`、新版插件市场 registry 16913 条）。
- 注意：Linux 的 `x64/Linux-x64/release` 需要按常规流程在 Linux 上重新构建/stage
  （`assets/storage/server/node` 已是 24.24.0 Linux 二进制；node_modules 的原生依赖按平台重装）。
- D 盘实例更新后也做过启动验证：旧 profile 自动迁移（auth/managed 标记齐全、无
  `\r\r\n`），8 个既有客户端扩展全部加载；DSH 认证、mux、`session/list`（30 项）、
  `models/catalog` 正常；复制 D profile 到临时 DSH_HOME 实测 `dsh-term-dict 0.3.0`
  与 `dshmarket 1.88.6` 均无跳过告警，`/dsh-market/registry`、`/dsh-market/installed`
  带 cookie 返回 200。测试后 `AgentSetting.json` 已恢复为 `ulincore`。
