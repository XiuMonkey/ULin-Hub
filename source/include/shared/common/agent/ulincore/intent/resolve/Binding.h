#pragma once

#include "common/agent/ulincore/intent/Intent.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace UlinCore
{
// 一次 Intent 调用的值池/作用域。
// 上层只按 JSON 结构处理；类型严格性由 executor 自己负责。
struct UlinCoreScope
{
	QJsonObject inputs;
	QJsonObject constants;
	QJsonObject variables;
	QJsonObject steps;   // step id -> IntentResult JSON

	// 解析 inputs.x / constants.x / variables.x / steps.id.data.x
	QJsonValue resolve(const QString& path, QString* error = nullptr) const;
};

// 递归解析 step arguments：{"$ref":"..."} 取值，其他结构原样保留。
QJsonValue resolveValue(const QJsonValue& value, const UlinCoreScope& scope, QString* error = nullptr);
QJsonObject resolveArguments(const QJsonObject& arguments, const UlinCoreScope& scope, QString* error = nullptr);

// Prompt / Skill 结构化模板：字符串，或数组（字符串 / $ref）。
QString renderTemplate(const QJsonValue& value, const UlinCoreScope& scope, QString* error = nullptr);

// 唯一执行语法为 metadata.constraints[]，每项一个 when 和可选的 because。
bool validateConstraintArguments(const Intent& target, const QJsonObject& arguments, QString* error = nullptr);
bool validateConstraints(const QJsonObject& metadata, QString* error = nullptr);
bool evaluateConstraints(const QJsonObject& metadata, const UlinCoreScope& scope, QString* error = nullptr);

// 静态检查 chain/prompt/skill 中的 $ref 是否能解析到已声明符号或前序步骤。
bool validateIntentReferences(const Intent& intent, QString* error = nullptr);

// allowBareLiterals=false 时，step.arguments 只能由 $ref 组成。
bool validateRuleDependent(const Intent& intent, const QJsonObject& rules, QString* error = nullptr);

// 按 Intent.parameters 填默认值并检查必填；失败时 error 给出缺失参数。
bool bindParameters(const Intent& intent, const QJsonObject& arguments,
	QJsonObject* out, QString* error = nullptr);

// 从参数声明生成 JSON Schema 对象。
QJsonObject parametersSchema(const QVector<IntentParameter>& parameters, bool allowRefs = false);

// 从本次 args 推断参数声明；不保留默认值，调用方必须写齐。
QVector<IntentParameter> inferParameters(const QJsonObject& args);

QString jsonTypeName(const QJsonValue& value);
} // namespace UlinCore
