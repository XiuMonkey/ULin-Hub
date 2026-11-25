#pragma once

// ULinCore 的统一 Intent 数据模型。
// Prompt-only Intent、工具/Recipe Intent 都走这一套；命令和工具只是 Intent 的入口视图。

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

struct IntentVariable
{
	QString name;
	QString type = QStringLiteral("string");
	QString description;

	QJsonObject toJson() const;
	static IntentVariable fromJson(const QJsonObject& json);
};

struct IntentStep
{
	QString id;            // 池中的步骤名；空时由 chain 读取器补 step_N
	QString intent;        // 引用另一个 Intent
	QJsonObject arguments; // 可包含 {"$ref":"inputs.name"} 引用
	QJsonArray when;       // 前置条件；空 = 无约束
	QString because;       // 模型理由，仅审计，不参与执行

	QJsonObject toJson() const;
	static IntentStep fromJson(const QJsonObject& json);
};

struct IntentChain
{
	QJsonObject constants;             // 不变量
	QVector<IntentVariable> variables; // 需要人或 Agent 解析的量
	QVector<IntentStep> steps;         // 顺序执行链

	bool isEmpty() const { return constants.isEmpty() && variables.isEmpty() && steps.isEmpty(); }

	QJsonObject toJson() const;
	static IntentChain fromJson(const QJsonObject& json);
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
	IntentChain chain;        // 非空 = 有调用链
	QString executor;         // 非空 = 有客户端原生执行器
	QString generationFidelity; // snapshot / ruleDependent / agentDependent

	bool hasPrompt() const { return !isTemplateEmpty(prompt); }
	bool hasSkill() const { return !isTemplateEmpty(skill); }
	bool hasChain() const { return !chain.steps.isEmpty(); }
	bool hasNative() const { return !executor.trimmed().isEmpty(); }

	// Prompt-only：默认走 prompt；有链或原生执行器：默认走对应执行方式。
	bool defaultPromptMode() const { return hasPrompt() && !hasChain() && !hasNative(); }

	QJsonObject toJson() const;
	static Intent fromJson(const QJsonObject& json);
};
} // namespace UlinCore
