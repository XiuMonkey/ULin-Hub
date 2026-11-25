#pragma once

#include "common/agent/ulincore/intent/UlinCoreIntent.h"

#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace UlinCore
{
enum class InvocationKind
{
	Prompt,
	Intent,
	Empty,
	Error
};

// 三种语义类型：不是 wire 字段，而是解析/分流结果。
enum class IntentMode
{
	Undetermined,
	Definition,   // 有 Intent 元数据
	Generation,   // 无 Intent，靠 prompt/skill + Agent 行为链生成
	Execution     // 消费已有 Intent
};

// ULinCore 二次解析后的输入。原始文本始终保留。
struct UlinCoreInvocation
{
	InvocationKind kind = InvocationKind::Prompt;
	IntentMode mode = IntentMode::Undetermined;
	QString rawText;
	QString intentName;
	QString promptText;       // Prompt fallback 时真正发给模型的文本
	QJsonObject args;

	QStringList tags;         // 单数组标签
	QString generationMode = QStringLiteral("seed"); // seed / agentDependent
	QString generationFidelity; // 请求的输出严谨度；空 = 默认
	bool hasDefinition = false;
	Intent definition;        // Intent:{...}
	bool execute = true;      // defineOnly -> false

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
	bool defineOnly() const { return hasTag(QStringLiteral("defineOnly")); }

	QString error;
};
} // namespace UlinCore
