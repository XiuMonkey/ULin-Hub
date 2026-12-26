#pragma once

#include "common/agent/ulincore/intent/Intent.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>

namespace UlinCore
{
// 一次 Intent 履行的值池/作用域。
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

// 条件求值三态：成立 / 首个假值（不跳转时可作为失败，跳转时作为 onFalse 触发） / 求值引用或类型错误。
// 求值会走完全部条件：首个假值只确定 reason，不被它掩盖的后续求值错误仍算 Error。
enum class ConstraintStatus
{
	Satisfied,
	NotMet,
	Error
};

struct ConstraintEvaluation
{
	int index = -1;          // 首个假值（或首个求值错误）的 constraints 下标
	QString because;
	QJsonObject when;        // 已解析的 left/op/right，作为证据
	QString message;         // 不含 "constraints[i]:" 前缀的说明
};

ConstraintStatus evaluateConstraintsStatus(const QJsonObject& metadata, const UlinCoreScope& scope,
	QString* error = nullptr, ConstraintEvaluation* detail = nullptr);

// 整张链图校验：分支形状、入口、非空分支、onFalse 目标/越界/条件限制、可达性、环。
// 与引用校验分离，供只需检查跳转结构的调用方使用；validateIntentReferences 会先调用它。
bool validateIntentGraph(const Intent& intent, QString* error = nullptr);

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
