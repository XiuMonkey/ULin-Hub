# 注释与代码格式规范

| 项 | 值 |
|---|---|
| 版本 | 1.0 |
| 生效日期 | 2026-11-19 |
| 适用范围 | `source/**/*.h`、`source/**/*.cpp`、`source/**/*.qml` |
| 不适用 | `source/3rdparty/**`、`*.qrc` 生成物、`x64/**`、`build/**` |
| 强制级别 | **MUST / MUST NOT** 为强制项；**SHOULD** 为建议项，偏离需在 PR 说明理由 |

---

## 1. 注释的唯一目的

注释解释**为什么这样做、约束是什么、不变量是什么**，不解释**代码做了什么**。

```cpp
// 反例：复述代码
i++;                       // i 加一
m_count = 0;               // 计数清零
if (list.isEmpty()) return; // 列表为空则返回

// 正例：解释约束
// HGFS 对文件强制 0777，DSH 的 credentials 插件要求 0600，所以状态目录只能放本地 ext4。
m_dshHome = localDataDir();
```

---

## 2. 注释规则（C）

### C-1 删除类（MUST）

以下注释一律删除：

| 类型 | 示例 |
|---|---|
| 无信息量 | `// 设置文本`、`// 初始化`、`// 返回结果` |
| 复述代码 | `width: parent.width  // 宽度等于父宽` |
| 过时/错误 | 描述已删除的行为、已改名的控件、已不存在的分支 |
| 注释掉的代码 | 无 `TODO(owner, date)` 标记的死代码 |
| 装饰性分隔 | `// =====`、`// ----`（文件头分节除外，且只允许 1 级） |
| 变更日志 | `// 2025-03-01 改成 xxx`（历史归 git） |

### C-2 精简类（MUST）

- 单条注释 **≤ 2 行**（含标点）；超过则改写或降级为块首说明。
- 一句话说清一个事实。禁止「注意」「这里」「我们知道」等填充词。
- 同一事实只写一次；文件头说过的不在函数里重复。

### C-3 位置（MUST / MUST NOT）

| 场景 | 规则 |
|---|---|
| 解释**单行** | 行尾注释（`code  // 说明`） |
| 解释**连续 2 行以上**的同一逻辑块 | 块首独立注释，紧贴第一行代码 |
| 解释**整个函数 / 类 / 文件** | 签名或声明上方独立注释 |
| 连续代码行之间插入纯注释行 | **MUST NOT**（会切断阅读流） |
| 用注释把函数体切成多段 | 仅当确实存在**不同职责的段落**时允许，且段间用 1 个空行分隔 |

```qml
// 反例：注释切断连续赋值
property int a: 1
// b 用于宽度
property int b: 2
// c 用于高度
property int c: 3

// 正例：成组声明，组首解释一次
// 布局尺寸（单位 px）：a/b 是左右内边距，c 是内容高度
property int a: 1
property int b: 2
property int c: 3
```

### C-4 注释密度（MUST）

单文件按以下方式计算：

```
纯注释行  = 去掉空行后，整行只有注释的行
代码行    = 去掉空行后，至少含一个非注释 token 的行
密度 D    = 纯注释行 / (纯注释行 + 代码行)
```

- **目标区间：10% ≤ D ≤ 30%**
- `D < 10%`：给关键标识符、魔法值、不变量补注释（优先补 C-5 要求的位置）
- `D > 30%`：按 C-1 / C-2 删除与合并
- 纯声明文件（头文件只有类型定义）允许低于 10%，但每个公开类型的职责必须有 1 行说明

### C-5 标识符注释（MUST）

除**自解释名**外，声明处必须有 1 行注释说明**作用 / 单位 / 取值范围 / 生命周期**。

视为自解释、可省略的名字（白名单）：

```
i, j, k, n, index, count, size, length, width, height, x, y, z,
text, title, name, id, color, visible, enabled, opacity, radius,
parent, children, model, delegate, anchors, font
```

必须注释的典型对象：

- C++ 成员变量（尤其 `m_*`）、函数参数中非显然的布尔/枚举/数值
- QML `property` / `property alias` / `signal` 参数中非显然项
- 魔法值（超时毫秒、重试次数、端口、容量上限）
- 跨模块共享的状态（谁写、谁读、何时失效）

```cpp
// 反例
bool m_flag;
int m_timeout;
QString m_path;

// 正例
bool m_takeover = false;   // 后端已被扩展接管：不再启动内置 DSH 服务端
int m_timeoutMs = 15000;   // 单次 RPC 超时；超过即视为服务端无响应
QString m_dshHome;         // 服务端状态根目录（Windows 在安装目录，Linux 在 ~/.local/share）
```

---

## 3. 格式规则（F）

### F-1 函数签名与调用必须单行（MUST）

`(` 与 `)` 必须出现在**同一行**。声明、定义、调用（含 `connect`、`QMetaObject::invokeMethod`、QML 信号处理器）同等适用。

```cpp
// 反例
void ServerManager::start(const QUrl& baseUrl,
                          QProcess* process)
{
}

// 正例
void ServerManager::start(const QUrl& baseUrl, QProcess* process)
{
}
```

```qml
// 反例
onTapped: (eventPoint) => {
    hub.claim(
        item,
        true)
}

// 正例
onTapped: (eventPoint) => { hub.claim(item, true) }
```

超出行宽时的处理顺序：

1. 提取局部变量缩短实参
2. 拆分函数（职责过多）
3. **不得**用参数换行规避

### F-2 空行（MUST）

空行只用于**分隔模块**，不用于「喘气」。

| 位置 | 规则 |
|---|---|
| 两个函数/方法之间 | 1 个空行 |
| 类内不同成员组（属性 / 方法 / 信号）之间 | 1 个空行 |
| 函数体内不同职责的段落之间 | 1 个空行，且段首有块注释 |
| 连续空行 | **最多 1 个**（文件末尾保留 1 个换行） |
| 同一逻辑的连续语句之间 | **MUST NOT** 插空行 |

### F-3 行宽与缩进（SHOULD）

- 行宽 ≤ 140 字符（QML / C++）
- 缩进沿用文件现有风格：C++ 用 Tab，QML 用 4 空格
- 不改动与本次任务无关的缩进

### F-4 注释符号（MUST）

- C++ 单行 `//`，多行块注释仅在文件头或大段说明时使用
- QML 单行 `//`；`/* */` 仅用于需要临时屏蔽的整段（且必须带 `TODO` 说明）
- 注释与 `//` 之间保留 1 个空格：`// 说明`，不是 `//说明`

---

## 4. 文件头（SHOULD）

每个源文件顶部允许 1 个文件级注释块，说明：

1. 这个文件负责什么（1 行）
2. 关键约束 / 平台差异（0–3 行）

禁止在文件头写作者、日期、修改记录。

```cpp
// ServerManager：拉起并守护内置 DSH 服务端进程。
// Linux 用 setsid + PDEATHSIG 收子进程；Windows 用 Job Object。
```

---

## 5. 验收流程（MUST）

每一批改动必须满足：

1. `git diff --stat` 只包含目标文件，无意外删除的代码行（纯注释改动时，代码行数应基本不变）
2. C++ 改动后编译通过；QML 改动后程序能正常加载（日志无 `TypeError` / `is not defined`）
3. 单文件密度 D 落在 [10%, 30%]，或属于 C-4 的豁免情形
4. 每批 ≤ 10 个文件，独立 commit，信息写明批次范围

---

## 6. 自动化检查

`misc/docs/Regulation/check_comments.py` 提供四项静态检查：

```bash
# Windows
py misc/docs/Regulation/check_comments.py source/qml/skin/chat/AgentBubble.qml
# Linux / macOS
python3 misc/docs/Regulation/check_comments.py --density source/src/linux-64
```

检查项：

| 检查 | 对应规则 |
|---|---|
| 多行函数签名 / 调用（`(` 行尾、`)` 在后续行） | F-1 |
| 连续空行 > 1 | F-2 |
| 注释密度超出 [10%, 30%] | C-4 |
| 纯注释行夹在连续代码行之间 | C-3 |

脚本只报告，不自动修改；修复由人工或子代理按规范执行。
