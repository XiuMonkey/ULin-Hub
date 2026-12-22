#pragma once

#include "common/agent/ulincore/intent/Intent.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace UlinCore
{
enum class FulfilmentKind
{
	Prompt,
	Intent,
	Empty,
	Error
};

// ULinCore 二次解析后的输入。原始文本始终保留。
// 只描述“解析到了什么”；定义/生成/执行的分流在 UlinCoreIntentPlanner。
struct IntentFulfilmentRequest
{
	FulfilmentKind kind = FulfilmentKind::Prompt;
	QString rawText;
	QString intentName;
	QString promptText;       // Prompt fallback 时真正发给模型的文本
	QJsonObject args;
	QJsonObject rawMetadata;   // parser 保留的原始 metadata；getDef 用来拒绝其它字段

	QStringList tags;         // 单数组标签
	QString caller = QStringLiteral("user"); // user / agent；chain 只用于 ChainStep
	bool hasCaller = false;
	QString generationMode = QStringLiteral("ruleDependent"); // snapshot / ruleDependent / agentDependent
	QJsonObject generationRules; // generationMode 对象形态的规则
	bool hasGenerationMode = false;
	bool hasDefinition = false;
	Intent definition;        // Intent:{...}

	QJsonValue promptOverride;   // 元数据里的 prompt 模板，可覆盖本次 Intent.prompt
	bool hasPromptOverride = false;
	QJsonValue skillOverride;    // 元数据里的 skill 模板，可覆盖本次 Intent.skill
	bool hasSkillOverride = false;

	bool hasTag(const QString& tag) const { return tags.contains(tag); }
	bool asPrompt() const { return hasTag(QStringLiteral("asPrompt")); }
	bool asSkill() const { return hasTag(QStringLiteral("asSkill")); }
	bool save() const { return hasTag(QStringLiteral("save")); }
	bool agentDependent() const { return generationMode == QStringLiteral("agentDependent"); }
	bool genSkill() const { return hasTag(QStringLiteral("genSkill")); }
	bool withSkill() const { return hasTag(QStringLiteral("withSkill")); }
	bool generateOnly() const { return hasTag(QStringLiteral("generateOnly")); }
	bool rawGen() const { return hasTag(QStringLiteral("rawGen")); }
	bool defineOnly() const { return hasTag(QStringLiteral("defineOnly")); }
	bool getDef() const { return hasTag(QStringLiteral("getDef")); }

	QString error;
};
} // namespace UlinCore
