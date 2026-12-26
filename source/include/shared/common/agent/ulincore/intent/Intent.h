#pragma once

// ULinCore 的统一 Intent 数据模型。
// Prompt-only Intent、Chain Intent、Native Intent 都走这一套；命令和工具只是 Intent 的入口视图。

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QVector>

namespace UlinCore
{
struct IntentParameter
{
	QString name;
	QString type = QStringLiteral("string");
	QJsonValue defaultValue = QJsonValue(QJsonValue::Undefined);   // undefined = 必填

	QJsonObject toJson() const;
	static IntentParameter fromJson(const QJsonObject& json);
};

inline const QJsonArray kConstraintOperators{ "==", "!=", "contains", ">", "<", ">=", "<=" };

struct ChainStep
{
	QString id;            // 池中的步骤名；空时由 chain 读取器补 step_N
	QString intent;        // 引用另一个 Intent
	QJsonObject arguments; // 可包含 {"$ref":"inputs.name"} 引用
	QJsonObject metadata;  // caller, tags, defConst, defVar, constraints: [{when, because?}]
	// 可选：条件为假时跳到哪条分支（从该分支首步继续）。缺省=不跳；
	// 保留原始 QJsonValue，非法类型/越界由整图校验报告，0 与缺省严格区分。
	QJsonValue onFalse = QJsonValue(QJsonValue::Undefined);

	QJsonObject toJson() const;
	static ChainStep fromJson(const QJsonObject& json);
};

struct ChainBranch
{
	QVector<ChainStep> steps;         // 一条平级链的最终步骤序列

	bool isEmpty() const { return steps.isEmpty(); }

	QJsonArray toJson() const;
	static ChainBranch fromJson(const QJsonArray& json);
};

struct IntentChain
{
	QVector<ChainBranch> branches;    // 平级链数组；入口是 branches[0]
	QString shapeError;               // 非空：来自 JSON 的链形状非法（仅解析期诊断，不序列化）

	// 所有分支都没有步骤时按无链处理（兼容旧空链语义）。
	bool isEmpty() const;

	QJsonArray toJson() const;
	static IntentChain fromJson(const QJsonValue& json);
};

// Prompt / Skill 的结构化模板：字符串，或数组（字符串 / {"$ref":"..."}）。
bool isTemplateEmpty(const QJsonValue& value);

struct Intent
{
	QString name;
	QString description;
	QJsonValue prompt;        // 非空 = 可以按 Prompt 执行
	QJsonValue skill;         // 非空 = 方法说明；不能单独执行
	QVector<IntentParameter> parameters;
	IntentChain chain;        // 非空 = 有履行链
	QString executor;         // 非空 = 有客户端原生执行器

	bool hasPrompt() const { return !isTemplateEmpty(prompt); }
	bool hasSkill() const { return !isTemplateEmpty(skill); }
	bool hasChain() const { return !chain.isEmpty(); }
	bool hasNative() const { return !executor.trimmed().isEmpty(); }

	// Prompt-only：默认走 prompt；有链或原生执行器：默认走对应执行方式。
	bool defaultPromptMode() const { return hasPrompt() && !hasChain() && !hasNative(); }

	QJsonObject toJson() const;
	static Intent fromJson(const QJsonObject& json);
};

// 复核步骤在回放时不产生 steps.<id>，生成期也不能依赖它的结果。
bool isReviewStep(const QString& name, const QJsonObject& metadata, const Intent* target = nullptr);
} // namespace UlinCore
