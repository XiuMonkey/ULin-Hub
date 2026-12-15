# 代码硬性规范

| 项 | 值 |
|---|---|
| 版本 | 1.1 |
| 生效日期 | 2026-12-14 |
| 适用范围 | `source/**/*.h`、`source/**/*.cpp`、`source/**/*.qml`、`assets/translations/*.ts` |
| 不适用 | `source/3rdparty/**`、`x64/**`、`build/**`、`*.qrc` 生成物、扩展包自带资源 |
| 强制级别 | **MUST / MUST NOT** 为强制项，违反不通过评审；**SHOULD** 为建议项 |

---

## 0. 总则

本文件规定四条与格式无关的硬性约束。注释与排版见同目录 `CODE-STYLE.md`；两份文件冲突时以本文件为准。

| 编号 | 约束 | 一句话判据 |
|---|---|---|
| R-1 | UI 文字零字面量 | 源码里看不到给人看的自然语言字符串 |
| R-2 | 无死代码、无绕远路逻辑 | 每条语句都在最短可达路径上 |
| R-3 | `Q_INVOKABLE` 只做 C++/QML 桥接 | 它不承载任何扩展接口 |
| R-4 | 临时文件写应用根 `temp` | 不碰系统 temp |

---

## 1. R-1 UI 文字零字面量（MUST）

### R-1.1 规则

所有**用户可见**的文字 MUST 通过翻译 ID 取得，不得在 C++ / QML 源码中出现自然语言字面量。

- QML：`qsTrId("key")`
- C++：`qtTrId("key")`

链路是 ID-based：`qsTrId` / `qtTrId` → `lupdate` → `.ts` → `lrelease` → `.qm` → `QTranslator`。`.ts` 里只有 `<message id="key">` 与 `<translation>`，`<source>` 不参与查表。语言包位于 `assets/translations/ulinhub_<code>.ts`，编译产物为同目录树下的 `.qm`。

### R-1.2 判定范围

**算 UI 文字**（必须 key 化）：`Text.text`、`Button.text`、tooltip、placeholder、标题、状态提示、错误/确认文案、通知、菜单项、列表展示名，以及 C++ 返回的展示串。

**不算 UI 文字**（可以保留字面量）：

| 类别 | 例子 |
|---|---|
| 日志与诊断 | `console.log`、`qInfo`、`qWarning`、`qCritical` 的文本 |
| 内部标识 | `objectName`、`registerItem` 名、注册表 index、IID、`Q_PROPERTY` 名 |
| 协议与格式 | RPC 方法名、JSON 键、MIME、扩展名、正则、文件路径 |
| 键名本身 | `qsTrId("common_copy")` 里的 `"common_copy"` |

### R-1.3 约束细节

1. 带变量的文案用 `%1`、`%2` 占位，key 以 `_fmt` 结尾：`qsTrId("ask_tool_fmt").arg(tool)`。不得用 `+` 拼接自然语言。
2. 新增 key MUST 同时写进 `ulinhub_en.ts` 与 `ulinhub_zh_CN.ts`；缺译文会让界面直接显示 `topbar_settings` 这样的代号，属于可见缺陷。
3. 出厂默认语言 `zh_CN` **没有豁免**：源码里没有中文兜底，中文也依赖语言包。
4. 语言切换免重启：`apply()` 换 translator 后控件收 `QEvent::LanguageChange`，非控件走 `TranslationNotifier.languageChanged`。新增非控件显示对象时接这个信号，不要缓存译文。

### R-1.4 示例

```qml
// 反例：字面量
Text { text: "正在切换 Agent 后端…" }
Button { text: "复制" }

// 正例
Text { text: qsTrId("status_switching_backend") }
Button { text: qsTrId("common_copy") }

// 反例：拼接
text: "工具：" + name

// 正例：占位符
text: qsTrId("ask_tool_fmt").arg(name)
```

### R-1.5 验收

- 新增/修改的 QML、C++ 中无面向用户的中文或英文字符串字面量。
- 每个新 key 在两个 `.ts` 中都有 `<message id=...>`，`lrelease` 无缺项告警。
- 运行期切语言，新增文案随之变化，界面无裸 key。

---

## 2. R-2 无死代码、无绕远路逻辑（MUST）

### R-2.1 死代码

以下 MUST NOT 出现在提交中：

| 类型 | 判定 |
|---|---|
| 注释掉的代码 | 无 `TODO(owner, date)` 的整段屏蔽代码；历史归 git |
| 不可达分支 | 条件恒真/恒假、`return` 之后仍有语句、被前置条件完全覆盖的 `else` |
| 未使用声明 | 无人读的 `property` / 成员 / 函数 / 信号 / `import`，以及写了从不生效的绑定 |
| 冗余状态 | 同一事实存两份且需手动同步；能从现有量现算却另设缓存 |
| 一次性转存 | 把值写进临时变量/属性，紧接着原样读出，中间无加工 |

例外：为 ABI 稳定保留的占位、为二进制兼容留的空实现，必须带 `TODO(owner, date)` 说明保留原因与删除条件。

### R-2.2 绕远路逻辑

能直接拿到结果时 MUST NOT 引入中间跳转。典型形态：

1. **无加工转发**：A 调用 B，B 除了调用 C 什么都不做，且 B 无生命周期/解耦/类型适配职责 —— 删掉 B，A 直接调 C。**例外：虚接口到实函数的转发是 ABI 边界，承担稳定 vtable 与插件符号隔离，不算绕远路；见 R-3.3。**
2. **信号空转**：发一个信号只为让自己在同一次事件循环里接住它，接到后原样再写回自己 —— 直接写。
3. **回读代替传值**：刚算出的结果先塞进属性，再通过 `Connections` 或 `Qt.callLater` 绕一圈取回 —— 用局部变量。
4. **为假设扩容**：为「以后可能有多个」提前加注册表、映射表、`switch` 分发，而当前只有一个确定调用方 —— 等真出现第二个再说。
5. **重复计算**：同一个 `Qt.binding` 或函数在同一帧被求值多次且结果不变 —— 提到上层算一次。

### R-2.3 允许的中间层

以下不视为绕远路，判断标准是**去掉它是否丢失能力**：

- QML 适配重载（如 `QString` ↔ `QByteArray` 签名重载），去掉则 QML 无法调用。
- `qmlbridge/` 单例：承担类型适配、生命周期与 C++/QML 边界隔离。
- `ConnectionManager` 的登记/接管：提供取消、挂起、重连、接管/交还，不是纯转发。
- **虚接口方法到实函数的转发**：承载稳定 vtable 与插件符号隔离；插件经虚表调用，宿主与 QML 直接调实函数。去掉虚接口则插件失去稳定入口，故不属于「无加工转发」。具体约束见 R-3.3。
- `Loader.onLoaded` 注入绑定：规避风格包旧版本缺属性，属于兼容性兜底。
- `Qt.callLater`：确实需要等本轮布局完成后再取真实几何。

### R-2.4 示例

```qml
// 反例：无加工转发 + 回读
property string displayName: ""
onLoaded: { root.displayName = Hub.title }
Connections { target: root; function onDisplayNameChanged() { label.text = root.displayName } }

// 正例：直接绑定
Text { text: Hub.title }

// 反例：信号空转
signal refresh()
onRefresh: list.pinToBottom()
Component.onCompleted: root.refresh()

// 正例
Component.onCompleted: list.pinToBottom()
```

### R-2.5 验收

- `git diff` 中不出现被注释掉的旧代码，不出现只为本次调试服务的分支。
- 新增的 `property` / 信号 / 函数至少有一处真实读取或调用。
- 每个新增中间层能说出「去掉它失去什么」；说不出即删除。虚接口转发的答案是「插件失去稳定 ABI 入口」。

---

## 3. R-3 `Q_INVOKABLE` 不开放扩展接口（MUST）

### R-3.1 规则

`Q_INVOKABLE` **仅**允许用于 C++ 与 QML 之间的交互：把 C++ 方法暴露给 QML 调用，或把 QML 需要的状态暴露为 `Q_PROPERTY`。MUST NOT 用它向扩展/插件开放接口。

宿主已有意按域拆分能力（`VirtualHostServices` 拆成 `Chat`、`Settings`、`Command`、`FileBrowser`、`PluginMarket`），只暴露各域需要的方法；把宿主 `QObject` 的整个 `Q_INVOKABLE` 面暴露给扩展属于违规。

### R-3.2 扩展接口的三类合法形式

扩展只能从以下三类接口进入宿主。新增扩展能力 MUST 归入其中一类，不得新开第四类。

**A. 共享头文件虚类的虚接口**

- 位置：`source/include/shared/VirtualClass/Virtual*.h`，纯虚类 + `Q_DECLARE_INTERFACE`，IID 固定为 `com.ulinhub.*` 前缀。
- 实现方用 `Q_INTERFACES`，通过注册表按 index 取得后 `qobject_cast` 到接口。
- 方法声明顺序即 vtable 槽位顺序；新增方法**只能追加到末尾**，不得插队或改签名。
- 虚接口方法与其实现的对应关系见 R-3.3。

**B. 连接管理器管理的信号槽接口**

- 载体：`ConnectionManager` / `VirtualConnectionManager`，登记名见 `HostIndex.h`（`kConnectionManager`）。
- 插件新增订阅 ONLY 走 `ProtectedRegisterConnection`，且信号必须在白名单 `m_publicSignals` 内；`RegisterConnection` 仅宿主内部使用。
- 接管宿主公开信号走 `TakeoverConnection` / `ReleaseTakeover`，挂起/重连走 `SuspendConnection` / `Reconnect`。
- 白名单加条目 = 承诺该信号名长期稳定；新增只追加，不改名、不删除。

**C. 注册进注册表内的具体对象和 UI 结构**

- 对象：`CommonRegistry::AddToRegistry(index, obj)` / `FindFromRegistry(index)`，index 见 `HostIndex.h` 的 `DshHostIndex::k*`；登记为覆盖语义，`Destroy` 必须带对象指针做身份校验。
- UI 结构：`HostUi.registerItem(name, item)` 的 13 个命名注入点（`shell`、`titleBar`、`topBar`、`sessionBar`、`sessionBar.extDock`、`panelBar`、`panelBarDock.extDock`、`composer`、`composer.commandButton`、`composer.commandPanel`、`messageList`、`settingsPage`、`pluginData.host`）。扩展用 `setParentItem` 挂自己的 QML，不改宿主代码。
- 二进制边界另走 `extern "C"` 导出（`ULinHubHostAbiVersion` 与注册表查询），参数与返回值限 POD 类型；这条不是 `Q_INVOKABLE` 的替代通道。

### R-3.3 虚接口必须有实函数（MUST）

A 类虚接口的每个纯虚方法 MUST 有对应的**实函数**；接口实现方法 MUST NOT 承载业务逻辑，只允许向实函数转发。这是 R-2.2「无加工转发」的唯一显式例外。

| 角色 | 位置与职责 |
|---|---|
| 虚接口方法 | `VirtualClass/Virtual*.h` 里的纯虚声明；对插件暴露稳定 vtable 槽位 |
| 接口实现方法 | 实现类的 `override`，函数体只允许一行转发：`return Real::func(args);` 或 `Real::func(args);` |
| 实函数 | 真实逻辑所在，如 `Translation::savedLanguageCode()` 这类命名空间自由函数，或实现类自身的具体方法；宿主内部与 QML 直接调用它 |

分离理由：

1. **ABI 稳定**：虚接口是给插件的稳定入口，实函数可自由重构，插件不随之重编。
2. **符号隔离**：实函数在实现文件里定义、声明在接口之后；插件只经虚表调用，不链接实函数符号（避免 LNK2019）。
3. **单一实现**：宿主设置页 / QML 与插件走同一份逻辑，不允许「宿主一套、插件一套」。

现有范例：`TranslationNotifier::ExternalLanguage()` → `Translation::savedLanguageCode()`；`ExternalSetLanguage()` → `Translation::setSavedLanguageCode()` + `Translation::apply()`。

MUST NOT：在 `override` 里写判断、拼装或状态修改；把实函数逻辑复制进接口实现；新增虚接口方法却没有对应实函数。

### R-3.4 判定示例

```cpp
// 反例：用 Q_INVOKABLE 给插件开后门
class HostBridge : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE void sendPrompt(const QString& text);   // 扩展可直接调用 ⇒ 违规
    Q_INVOKABLE QVariant getSessionList();
};

// 正例 A：纯虚接口，插件经注册表 + qobject_cast 取用
class VirtualChat : public QObject {                    // 位于 VirtualClass/
public:
    virtual void SendPrompt(const QString& text) = 0;
    virtual ~VirtualChat() = default;
};
Q_DECLARE_INTERFACE(VirtualChat, "com.ulinhub.VirtualChat/1.0")

// 正例 A'：接口实现只转发到实函数（R-3.3）
QString TranslationNotifier::ExternalLanguage()
{
    return Translation::savedLanguageCode();           // 唯一语句：转发
}

// 反例：在 override 里复制实函数逻辑（R-3.3 禁止）
QString TranslationNotifier::ExternalLanguage()
{
    const QString code = AppearanceSetting::languageCode();   // 复制了 Translation::savedLanguageCode()
    return code.isEmpty() ? Translation::defaultLanguageCode() : code;   // 还擅自改了兜底语义
}

// 正例 B：插件按白名单登记信号订阅
ConnectionManager::instance().ProtectedRegisterConnection(index, sender, signal, receiver, slot);

// 正例 C：具体对象进注册表、UI 挂命名注入点
CommonRegistry::instance().AddToRegistry(DshHostIndex::kChatController, obj);
hostUi.registerItem("composer.commandButton", button);
```

### R-3.5 验收

- `source/include/shared/VirtualClass/` 下无实际的 `Q_INVOKABLE` 宏调用（纯虚接口不需要它；注释里提及不算）。
- 新增的 `Q_INVOKABLE` 都能指出调用它的 QML 文件；指不出则删除。
- 新增扩展能力明确落在 A / B / C 某类，并同步更新对应白名单、IID 或注入点说明。
- 不改动既有虚接口的方法顺序，ABI 版本与变更同步评估。
- 每个新增虚接口方法都有对应实函数，接口实现只有转发语句，无业务逻辑复制。

---

## 4. R-4 临时文件写应用根 `temp`（MUST）

### R-4.1 规则

临时文件 MUST 写在应用根目录自己管理的 `temp` 下；MUST NOT 写系统临时目录。当前阶段不适用系统 temp，无需为它做兼容分支。

**禁止**：`QDir::tempPath()`、`QStandardPaths::TempLocation`、`QTemporaryDir()` / `QTemporaryFile()` 的默认路径、`%TEMP%`、`%TMP%`、`/tmp`。

**使用**：`RuntimeDirs::prepareRuntimeDirs()`（`source/include/shared/common/util/RuntimeDirs.h`）建立的目录契约：

| 目录 | 用途 |
|---|---|
| `<exe>/data` | 持久化（`client/`、`ulincore/` 子目录） |
| `<exe>/temp` | 临时根 |
| `<exe>/temp/run-<uuid>` | 本次进程专属临时目录，经 `ULINHUB_TEMP_RUN` 发布给 C++ 与扩展 |

现有用法：`temp/instance.lock`（单实例锁）、`temp/ulinhub-attachments`（附件与预览）、`temp/office-viewer`（预览页）、`temp/run-<uuid>`（进程私有）。

### R-4.2 约束细节

1. 需系统级临时语义时，用 `QTemporaryDir(appRootTemp + "/prefix-XXXXXX")` 这类带父路径的构造，把根目录钉在 `<exe>/temp` 下，不要用无参构造。
2. 持久化数据放 `<exe>/data`，MUST NOT 因为「临时先写 temp」而把该持久化的东西长期留在 temp。
3. 进程私有临时目录从 `ULINHUB_TEMP_RUN` 读取，不要自行再拼一份 uuid 路径；跨 C++ / 扩展 / 子进程共享同一份。
4. 启动清理只删 `<exe>/temp/run-*`，不碰 `data/`；进程退出时清自己的 `run-<uuid>`，不要递归清空整个 `temp`。
5. 不用 `%LOCALAPPDATA%` / `%TEMP%` 的理由：沙箱下可能不可写，且会让数据分裂到用户目录。

### R-4.3 示例

```cpp
// 反例：落到系统 temp
QTemporaryDir tmp;
QLockFile lock(QDir::tempPath() + "/instance.lock");

// 正例：钉在应用根 temp
const QString tempRoot = QCoreApplication::applicationDirPath() + QStringLiteral("/temp");
QDir().mkpath(tempRoot);
QLockFile lock(tempRoot + QStringLiteral("/instance.lock"));

// 正例：进程私有目录，沿用统一发布的路径
const QString runDir = QString::fromLocal8Bit(qgetenv("ULINHUB_TEMP_RUN"));
QTemporaryDir scratch(runDir + QStringLiteral("/viewer-XXXXXX"));
```

### R-4.4 验收

- 新增的临时文件/目录路径都以 `applicationDirPath() + "/temp"` 或 `ULINHUB_TEMP_RUN` 为根。
- `grep` 检查新增代码中无 `QDir::tempPath`、`QStandardPaths::TempLocation`、无参 `QTemporaryDir` / `QTemporaryFile`。
- 删除应用目录外的临时残留后仍可正常运行；`data/` 下的内容不被启动清理误删。

---

## 5. 评审清单

提交前逐条确认：

- [ ] R-1：界面文案全部走 `qsTrId` / `qtTrId`，两个 `.ts` 同步更新，切换语言生效。
- [ ] R-2：无注释掉的旧代码、无未使用声明、无无加工转发或回读绕路；虚接口转发按 R-3.3 处理，不算违规。
- [ ] R-3：新增 `Q_INVOKABLE` 有明确 QML 调用方；扩展能力落在虚接口 / 连接管理 / 注册表三类中，未改既有 vtable 顺序；新增虚接口方法都有实函数且只做转发。
- [ ] R-4：临时路径以应用根 `temp` 为根，未使用系统 temp，未把持久数据写进 temp。
- [ ] 静态检查：`Q_INVOKABLE` 在 `source/include/shared/VirtualClass/` 无**实际宏调用**（注释里提到不算）；新增代码无 `QDir::tempPath` / `QStandardPaths::TempLocation` 调用。
