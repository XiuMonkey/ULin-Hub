# ULinCore 待办总览

[短期开发与回归](ULINCORE-SHORT-TERM-TODO.zh-CN.md) · [中期能力建设](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md) · [长期研究](ULINCORE-LONG-TERM-TODO.zh-CN.md)

## 当前要做什么

**分支开发从已有路径的复用开始。** 平级链结构已就位，当前执行仍只走入口分支。先让内核能校验并执行多链，再让 Agent 从未覆盖的条件处接续工作。能力筛选与文本裁剪可独立推进。

| 工作 | 下一步 |
|---|---|
| [多链复用](ULINCORE-SHORT-TERM-TODO.zh-CN.md#1-让已有分支可执行) | 兼容旧单链，支持 `onFalse` 跳转，拦截跳过定义的非法引用。 |
| [按需扩链](ULINCORE-SHORT-TERM-TODO.zh-CN.md#2-让未覆盖的条件可以续跑) | 先确定[授权与继承边界](ULINCORE-SHORT-TERM-TODO.zh-CN.md#3-尚需决定的边界)，再实现断点续跑和新链提交。 |
| [P1 生成与复用](ULINCORE-SHORT-TERM-TODO.zh-CN.md#62-p1-生成复用与工具描述) | 统一 `forceConst` 校验，回传自动分配的 `stepId`，测量意图库增长带来的开销。 |
| [P1 能力筛选与文本裁剪](ULINCORE-SHORT-TERM-TODO.zh-CN.md#51-p1-按任务和工作阶段选择能力与说明) | 按任务选择工具，[按需获取内置 Skill](ULINCORE-SHORT-TERM-TODO.zh-CN.md#53-p1-按需获取内置-skill)，同步调整提示词、目录和 Schema。 |
| [P1 工具 Schema 实验](ULINCORE-SHORT-TERM-TODO.zh-CN.md#54-p1-间隔重复公共元数据) | 按[阶梯测试与工程分工](ULINCORE-SHORT-TERM-TODO.zh-CN.md#56-p1-阶梯测试与工程分工)先测全量与简单交替，再评估轨迹监测和[各组动态分配](ULINCORE-SHORT-TERM-TODO.zh-CN.md#55-p1-按全局需求分配元数据组的完整展示比例)。 |
| [P2 截断报错](ULINCORE-SHORT-TERM-TODO.zh-CN.md#63-p2-截断报错) | 识别 `finish_reason=length`，避免保存不完整的结果。 |
| [应用回归](ULINCORE-SHORT-TERM-TODO.zh-CN.md#64-待验证与后续研究) | 用新构建复测 B1、C0，生成成功后补跑下游用例。核对原先缺少结束事件的 10 轮。 |

[P0 回合收尾与保存结果](ULINCORE-SHORT-TERM-TODO.zh-CN.md#61-p0-履行结果与回合结束)已完成内核修复和测试，应用回归仍待验证。

## 后续方向

| 阶段 | 要解决的问题 |
|---|---|
| [中期 · 运行与应用](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md#独立内核与-intent-shell) | 让独立内核、命令行和应用共用同一份 Intent，支持异步履行和人机协作。 |
| [中期 · Intuition（直觉）](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md#intuition直觉) | 研究首次探索的成果怎样融入意图桥，验证能力排序、提示和直接履行。 |
| [中期 · 复用与维护](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md#演化元数据) | 复用变量填充方法、编译 Chain、提取通用方法，研究[关联、路径与意图桥的用进废退](ULINCORE-MEDIUM-TERM-TODO.zh-CN.md#intent-的用进废退)。 |
| [长期 · 实践与学习](ULINCORE-LONG-TERM-TODO.zh-CN.md) | 验证长期推理收益、特化操作环境、自主行为主体和履行经验训练。 |

各项进度在对应计划的复选框中维护。[设计哲学](../ULINCORE-DESIGN-PHILOSOPHY.zh-CN.md) · [架构与使用指南](../ULINCORE-GUIDE.zh-CN.md) · [实测复核](../Experiment/ULINCORE-EVAL-AUDIT-20261220.zh-CN.md)
