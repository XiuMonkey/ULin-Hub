# ULinCore 复用测试

先分清两条轨道，不能混用名字。

## 轨道 A：生成出来的 Intent

生成调用使用：

```text
eng.audit.docs
```

配套：

```text
misc/docs/Template/ULINCORE-GENERATE-INTENT-EXAMPLE.md
```

生成完成后，所有复用测试都使用：

```text
eng.audit.docs
```

不要改用 `eng.inspect`。

### A1. 同名字复用，换输入

第一次：

```text
/it eng.audit.docs {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"规则依赖","needle":"defVar"}
```

第二次：

```text
/it eng.audit.docs {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"提示词架构","needle":"generationMode"}
```

验收：

```text
两次都执行同一个 eng.audit.docs
输出中的 entry 不同
输出中的搜索词/主题不同
两次 output 不同
```

### A2. 生成链的固定值

检查保存后的 `eng.audit.docs`：

```text
没有 chain.constants
没有 chain.variables
没有 generationMode
固定值在步骤 defConst
```

换输入后：

```text
defConst 的固定值不跟输入漂移
inputs.* 跟输入变化
```

### A3. 生成链里的变量

`eng.audit.docs` 是否定义变量由 Agent 根据生成规则决定，不能预先假定它一定叫 `tone`。

如果生成结果里有变量：

```text
必须有 description/source
必须在使用之前定义
缺少时执行必须失败
错误必须指出缺哪个变量
```

如果没有变量，就不应该强行传 `tone`。

### A4. 保存后再加载

保存 `eng.audit.docs`，重启 ULinCore 或重新加载 `intents.json`，再执行 A1。

验收：

```text
Intent 名仍是 eng.audit.docs
defVar.value 仅当前调用样本，落盘删除
defConst 保留 value
没有 generationMode
没有链级 constants/variables
```

---

## 轨道 B：手写示例 Intent

手写示例来自：

```text
misc/docs/Template/ULINCORE-ENGINEERING-EXAMPLES.json
```

里面有：

```text
eng.style
eng.inspect
eng.reason
```

这些名字和 `eng.audit.docs` 是两套东西，不要混用。

### B1. eng.inspect

`eng.inspect` 需要额外变量 `tone`：

```text
/it eng.inspect {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"规则依赖","needle":"defVar","tone":"严谨"}
```

换 entry/tone：

```text
/it eng.inspect {"root":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs","entry":"C:/Users/Playe/Documents/ULin/ULin Hub/misc/docs/Template/intent.json5","topic":"规则依赖","needle":"generationMode","tone":"轻松"}
```

验收：

```text
两次 output 不同
excerpt 来自新 entry
缺少 tone -> unresolved variable: tone
```

### B2. eng.reason

```text
/it eng.reason {"topic":"规则依赖","brief":"第一次摘要"}
/it eng.reason {"topic":"提示词架构","brief":"第二次摘要"}
```

验收：

```text
两次 output 不同
缺少 brief -> unresolved variable: brief
```

---

## 自动化测试

```text
temp/ulincore_reuse_test.cpp
temp/ulincore_reuse_test.exe
```

当前自动化测试使用的是轨道 B 的 `eng.inspect`：

```text
Intent::toJson()
-> Intent::fromJson()
-> 用不同 entry/tone 调两次
-> 缺少 tone 必须失败
```

结果：

```text
ulincore_reuse_test.exe: exit 0
```

这只证明手写示例的复用路径；生成轨道 `eng.audit.docs` 需要先跑生成调用，再用 A1 的命令复测。

---

## 最小验收

生成轨道只看：

```text
1. 生成 eng.audit.docs
2. 用 eng.audit.docs 换 entry/topic/needle 再执行
3. 输出变化
4. 没有 chain.constants/variables/generationMode
5. 固定值不漂移
```

手写轨道只看：

```text
1. 导入 examples JSON
2. eng.inspect 换 entry/tone
3. eng.inspect 缺 tone 失败
4. eng.reason 换 brief
5. eng.reason 缺 brief 失败
```
