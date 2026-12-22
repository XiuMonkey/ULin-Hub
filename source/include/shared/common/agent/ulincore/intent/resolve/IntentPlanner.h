#pragma once

#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/intent/IntentFulfilmentRequest.h"

#include <QJsonObject>
#include <QSet>

namespace UlinCore
{
class UlinCoreIntentStore;
struct UlinCoreRunnerSet;

// 一次 /it 解析结果最终要走哪条路。策略只在这里判定，Kernel 只负责执行。
enum class DispatchRoute
{
	Error,
	Prompt,               // 普通文本，不是 Intent
	DefinitionOnly,       // 定义并落库，不执行
	DefinitionAndExecute, // 定义后立刻执行
	Generation,           // 名字不存在，进入生成
	Execution,            // 名字已存在，执行
	DefinitionQuery       // getDef：只返回定义，不执行
};

// 执行型再细分到“怎么执行”。
enum class ExecutionShape
{
	None,
	Content,     // 只把 prompt/skill 当内容返回（Agent 读取）
	PromptTurn,  // 拼出文本，起一轮模型回合
	Native,      // 走原生执行器
	Chain,       // 走履行链
	Empty        // 没有可执行体，走空回合
};

// 内容读取具体取哪几段。
enum class ContentPick
{
	None,
	Prompt,
	Skill,
	PromptAndSkill,
	ExternalPromptAndSkill
};

struct ExecutionPlan
{
	ExecutionShape shape = ExecutionShape::None;
	ContentPick content = ContentPick::None;
	QString error;
};

struct FulfilmentPlan
{
	DispatchRoute route = DispatchRoute::Error;
	Intent intent;          // Execution / DefinitionAndExecute 的目标
	QJsonObject definition; // DefinitionQuery 的响应
	ExecutionPlan execution;
	QString error;
};

// 履行请求来源：决定允许的路由与信任级别。
enum class FulfilmentSource
{
	UserText,
	Agent,
	Chain,
	Filler
};

// 只做策略判定，不执行、不落盘、不碰会话。
// 输入是 Parser 的产物 + IntentStore 的只读查询；输出是 Kernel 可直接 switch 的计划。
class UlinCoreIntentPlanner
{
public:
	explicit UlinCoreIntentPlanner(const UlinCoreIntentStore* store,
		const QSet<QString>& hidden = {}, bool allowJs = false);

	// 调查工具清单与实际履行共用同一套权限判定。
	bool canInvestigate(const Intent& intent) const;

	FulfilmentPlan plan(const IntentFulfilmentRequest& fulfilment) const;

	// 入口：按计划调 runner 模块。
	void dispatch(const IntentFulfilmentRequest& fulfilment, const UlinCoreRunnerSet& runners);

	// 目标 Intent 已解析的履行请求（模型 tool call / 链步骤）。
	// Filler 在内核线程检查链依赖，普通 Agent 与链步骤只检查目标和元数据。
	ExecutionPlan planFulfilment(const IntentFulfilmentRequest& fulfilment, const Intent& target,
		FulfilmentSource source) const;

	// 单独给“已确定要执行某个 Intent”的场景用（定义后执行也走这里）。
	ExecutionPlan planExecution(const Intent& intent, const IntentFulfilmentRequest& fulfilment) const;

	// 标签词表与组合合法性。模型 tool call 也复用它。
	static bool validateTags(const QStringList& tags, QString* error);

	// 一次 /it 的全部语义校验：caller、generationMode、标签组合、definition 冲突。
	static bool validateFulfilment(const IntentFulfilmentRequest& fulfilment, QString* error);

private:
	bool canInvestigate(const Intent& intent, QSet<QString>& path, QSet<QString>& verified) const;
	const UlinCoreIntentStore* m_store = nullptr;
	QSet<QString> m_hidden;
	bool m_allowJs;
};
} // namespace UlinCore
