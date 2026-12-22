#include "common/agent/ulincore/intent/resolve/Binding.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <functional>

namespace UlinCore
{
namespace
{
void setError(QString* error, const QString& text)
{
	if (error)
		*error = text;
}

bool isRefObject(const QJsonValue& value)
{
	if (!value.isObject())
		return false;
	const QJsonObject object = value.toObject();
	return object.size() == 1 && object.contains(QStringLiteral("$ref"))
		&& object.value(QStringLiteral("$ref")).isString();
}

QString compactJson(const QJsonValue& value)
{
	if (value.isString())
		return value.toString();
	if (value.isBool())
		return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
	if (value.isDouble())
		return QString::number(value.toDouble());
	if (value.isNull() || value.isUndefined())
		return QString();
	if (value.isObject())
		return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
	if (value.isArray())
		return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
	return QString();
}

// 结构升级过渡期：先按分支顺序线性检查全部步骤，后续改为按真实跳转路径校验。
QVector<ChainStep> flattenedSteps(const IntentChain& chain)
{
	QVector<ChainStep> result;
	for (const ChainBranch& branch : chain.branches)
		result += branch.steps;
	return result;
}
} // namespace

QJsonValue UlinCoreScope::resolve(const QString& path, QString* error) const
{
	const QStringList parts = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		setError(error, QStringLiteral("empty $ref path"));
		return QJsonValue(QJsonValue::Undefined);
	}

	const bool constantsRoot = parts.first() == QStringLiteral("constants");
	QJsonValue current;
	if (parts.first() == QStringLiteral("inputs"))
		current = inputs;
	else if (constantsRoot)
		current = constants;
	else if (parts.first() == QStringLiteral("variables"))
		current = variables;
	else if (parts.first() == QStringLiteral("steps"))
		current = steps;
	else {
		setError(error, QStringLiteral("unknown $ref namespace: %1").arg(parts.first()));
		return QJsonValue(QJsonValue::Undefined);
	}

	for (int i = 1; i < parts.size(); ++i) {
		const QString& part = parts.at(i);
		if (current.isObject()) {
			const QJsonObject object = current.toObject();
			if (!object.contains(part)) {
				if (parts.first() == QStringLiteral("variables"))
					setError(error, QStringLiteral("variable not defined: %1; add defVar on its producing step before use").arg(path));
				else if (parts.first() == QStringLiteral("constants"))
					setError(error, QStringLiteral("constant not defined: %1; add defConst before use").arg(path));
				else if (parts.first() == QStringLiteral("steps"))
					setError(error, QStringLiteral("step result not found: %1; use an earlier stepId").arg(path));
				else
					setError(error, QStringLiteral("$ref not found: %1").arg(path));
				return QJsonValue(QJsonValue::Undefined);
			}
			current = object.value(part);
			continue;
		}
		if (current.isArray()) {
			bool ok = false;
			const int index = part.toInt(&ok);
			const QJsonArray array = current.toArray();
			if (!ok || index < 0 || index >= array.size()) {
				setError(error, QStringLiteral("$ref array index invalid: %1").arg(path));
				return QJsonValue(QJsonValue::Undefined);
			}
			current = array.at(index);
			continue;
		}
		setError(error, QStringLiteral("$ref cannot descend into scalar: %1").arg(path));
		return QJsonValue(QJsonValue::Undefined);
	}

	// 常量值内联为 { value, description? }；$ref constants.x 直接取 value。
	if (constantsRoot && current.isObject()) {
		const QJsonObject object = current.toObject();
		if (object.contains(QStringLiteral("value")))
			return object.value(QStringLiteral("value"));
	}
	return current;
}

QJsonValue resolveValue(const QJsonValue& value, const UlinCoreScope& scope, QString* error)
{
	if (isRefObject(value)) {
		const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
		const QJsonValue resolved = scope.resolve(path, error);
		if (error && !error->isEmpty())
			return QJsonValue(QJsonValue::Undefined);
		return resolved;
	}

	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		QJsonObject resolved;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const QJsonValue child = resolveValue(it.value(), scope, error);
			if (error && !error->isEmpty())
				return QJsonValue(QJsonValue::Undefined);
			resolved.insert(it.key(), child);
		}
		return resolved;
	}

	if (value.isArray()) {
		QJsonArray resolved;
		for (const QJsonValue& item : value.toArray()) {
			const QJsonValue child = resolveValue(item, scope, error);
			if (error && !error->isEmpty())
				return QJsonValue(QJsonValue::Undefined);
			resolved.append(child);
		}
		return resolved;
	}

	return value;
}

QJsonObject resolveArguments(const QJsonObject& arguments, const UlinCoreScope& scope, QString* error)
{
	QJsonObject resolved;
	for (auto it = arguments.constBegin(); it != arguments.constEnd(); ++it) {
		const QJsonValue value = resolveValue(it.value(), scope, error);
		if (error && !error->isEmpty())
			return QJsonObject();
		resolved.insert(it.key(), value);
	}
	return resolved;
}

QString renderTemplate(const QJsonValue& value, const UlinCoreScope& scope, QString* error)
{
	if (value.isUndefined() || value.isNull())
		return QString();
	if (value.isString())
		return value.toString();

	if (isRefObject(value)) {
		const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
		const QJsonValue resolved = scope.resolve(path, error);
		if (error && !error->isEmpty())
			return QString();
		return compactJson(resolved);
	}

	if (value.isArray()) {
		QString text;
		for (const QJsonValue& part : value.toArray()) {
			if (part.isString()) {
				text += part.toString();
				continue;
			}
			if (isRefObject(part)) {
				const QString path = part.toObject().value(QStringLiteral("$ref")).toString();
				const QJsonValue resolved = scope.resolve(path, error);
				if (error && !error->isEmpty())
					return QString();
				text += compactJson(resolved);
				continue;
			}
			setError(error, QStringLiteral("template array elements must be string or $ref"));
			return QString();
		}
		return text;
	}

	return compactJson(value);
}

bool validateConstraintArguments(const Intent& target, const QJsonObject& arguments, QString* error)
{
	// 已声明的同名业务参数照常传递。拼错层级的约束不能作为多余参数被忽略。
	for (const auto& key : { QStringLiteral("constraints"), QStringLiteral("when"), QStringLiteral("because") }) {
		if (!arguments.contains(key))
			continue;
		if (std::none_of(target.parameters.cbegin(), target.parameters.cend(),
			[&key](const IntentParameter& p) { return p.name == key; })) {
			setError(error, QStringLiteral("unexpected argument %1; use __ulincore_meta.constraints on tools or metadata.constraints on steps").arg(key));
			return false;
		}
	}
	return true;
}

bool validateConstraints(const QJsonObject& metadata, QString* error)
{
	if (metadata.contains(QStringLiteral("when")) || metadata.contains(QStringLiteral("because"))) {
		setError(error, QStringLiteral("put when and because inside metadata.constraints[]"));
		return false;
	}
	const QJsonValue raw = metadata.value(QStringLiteral("constraints"));
	if (raw.isUndefined())
		return true;
	if (!raw.isArray()) {
		setError(error, raw.toObject().contains(QStringLiteral("step.constraints"))
			? QStringLiteral("invalid or conflicting legacy step.constraints and metadata.constraints")
			: QStringLiteral("metadata.constraints must be an array"));
		return false;
	}
	const QJsonArray items = raw.toArray();
	for (qsizetype i = 0; i < items.size(); ++i) {
		const auto fail = [error, i](const QString& reason) {
			setError(error, QStringLiteral("constraints[%1]: %2").arg(i).arg(reason));
			return false;
		};
		const auto item = items.at(i).toObject();
		const auto because = item.value(QStringLiteral("because"));
		if (!because.isUndefined() && !because.isString())
			return fail(QStringLiteral("because must be a string"));
		const auto when = item.value(QStringLiteral("when")).toObject();
		if (item.size() != (because.isUndefined() ? 1 : 2) || when.size() != 3
			|| !when.contains(QStringLiteral("left")) || !when.contains(QStringLiteral("right"))
			|| !when.value(QStringLiteral("op")).isString())
			return fail(QStringLiteral("expected {when:{left,op,right},because?:string}"));
		const auto op = when.value(QStringLiteral("op"));
		if (!kConstraintOperators.contains(op))
			return fail(QStringLiteral("unknown when operator: %1").arg(op.toString()));
		for (const auto& key : { QStringLiteral("left"), QStringLiteral("right") }) {
			const auto operand = when.value(key);
			if (operand.toObject().contains(QStringLiteral("$ref"))) {
				const auto path = operand.toObject().value(QStringLiteral("$ref")).toString().split(QLatin1Char('.'));
				if (!isRefObject(operand) || path.size() < 2 || path.contains(QString()))
					return fail(QStringLiteral("invalid $ref in when.%1").arg(key));
			}
		}
	}
	return true;
}

static bool compareValues(const QJsonValue& left, const QString& op, const QJsonValue& right, QString* error)
{
	bool result = false;
	if (op == QStringLiteral("==")) {
		result = left == right;
	} else if (op == QStringLiteral("!=")) {
		result = !(left == right);
	} else if (op == QStringLiteral("contains")) {
		if (left.isString() && right.isString())
			result = left.toString().contains(right.toString());
		else if (left.isArray())
			result = left.toArray().contains(right);
		else {
			setError(error, QStringLiteral("contains requires two strings or an array on the left"));
			return false;
		}
	} else if (op == QStringLiteral(">") || op == QStringLiteral("<")
		|| op == QStringLiteral(">=") || op == QStringLiteral("<=")) {
		if (!left.isDouble() || !right.isDouble()) {
			setError(error, QStringLiteral("%1 requires numbers").arg(op));
			return false;
		}
		const double a = left.toDouble();
		const double b = right.toDouble();
		if (op == QStringLiteral(">"))
			result = a > b;
		else if (op == QStringLiteral("<"))
			result = a < b;
		else if (op == QStringLiteral(">="))
			result = a >= b;
		else
			result = a <= b;
	} else {
		setError(error, QStringLiteral("unknown when operator: %1").arg(op));
		return false;
	}
	return result;
}

bool evaluateConstraints(const QJsonObject& metadata, const UlinCoreScope& scope, QString* error)
{
	// 先检查整组结构，避免首个假值掩盖后面的语法错误。
	if (!validateConstraints(metadata, error))
		return false;
	const auto items = metadata.value(QStringLiteral("constraints")).toArray();
	for (qsizetype i = 0; i < items.size(); ++i) {
		const auto item = items.at(i).toObject();
		QString problem;
		const auto when = resolveValue(item.value(QStringLiteral("when")), scope, &problem).toObject();
		if (problem.isEmpty() && compareValues(when.value(QStringLiteral("left")),
			when.value(QStringLiteral("op")).toString(), when.value(QStringLiteral("right")), &problem))
			continue;
		if (problem.isEmpty()) {
			problem = QStringLiteral("condition not met");
			const auto reason = item.value(QStringLiteral("because")).toString().trimmed();
			if (!reason.isEmpty())
				problem += QStringLiteral(": ") + reason;
		}
		setError(error, QStringLiteral("constraints[%1]: %2").arg(i).arg(problem));
		return false;
	}
	return true;
}

bool validateIntentReferences(const Intent& intent, QString* error)
{
	QSet<QString> inputs;
	QSet<QString> constants;
	QSet<QString> variables;
	QSet<QString> steps;
	QSet<QString> usedConstants;
	QSet<QString> usedVariables;

	for (const IntentParameter& parameter : intent.parameters)
		inputs.insert(parameter.name);

	QSet<QString> skippedSteps;
	std::function<bool(const QJsonValue&, const QSet<QString>&)> check =
		[&](const QJsonValue& value, const QSet<QString>& priorSteps) -> bool {
		if (isRefObject(value)) {
			const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
			const QStringList parts = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
			if (parts.size() < 2) {
				setError(error, QStringLiteral("invalid $ref path: %1").arg(path));
				return false;
			}
			if (parts.first() == QStringLiteral("inputs")) {
				if (!inputs.contains(parts.at(1))) {
					setError(error, QStringLiteral("unknown input in $ref: %1").arg(path));
					return false;
				}
			} else if (parts.first() == QStringLiteral("constants")) {
				if (!constants.contains(parts.at(1))) {
					setError(error, QStringLiteral("constant not defined: %1; add defConst before use").arg(path));
					return false;
				}
				usedConstants.insert(parts.at(1));
			} else if (parts.first() == QStringLiteral("variables")) {
				if (!variables.contains(parts.at(1))) {
					setError(error, QStringLiteral("variable not defined: %1; add defVar on its producing step before use").arg(path));
					return false;
				}
				usedVariables.insert(parts.at(1));
			} else if (parts.first() == QStringLiteral("steps")) {
				if (skippedSteps.contains(parts.at(1))) {
					setError(error, QStringLiteral("reference to skipped step in $ref: %1").arg(path));
					return false;
				}
				if (!priorSteps.contains(parts.at(1))) {
					setError(error, QStringLiteral("step result not found or not prior: %1; check stepId").arg(path));
					return false;
				}
			} else {
				setError(error, QStringLiteral("unknown $ref namespace: %1").arg(parts.first()));
				return false;
			}
			return true;
		}
		if (value.isObject()) {
			const QJsonObject object = value.toObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
				if (!check(it.value(), priorSteps))
					return false;
			}
			return true;
		}
		if (value.isArray()) {
			for (const QJsonValue& item : value.toArray()) {
				if (!check(item, priorSteps))
					return false;
			}
			return true;
		}
		return true;
	};

	if (!check(intent.prompt, QSet<QString>()) || !check(intent.skill, QSet<QString>()))
		return false;

	for (const ChainStep& step : flattenedSteps(intent.chain)) {
		if (step.id.trimmed().isEmpty()) {
			setError(error, QStringLiteral("chain step id is empty"));
			return false;
		}
		if (steps.contains(step.id)) {
			setError(error, QStringLiteral("duplicate chain step id: %1").arg(step.id));
			return false;
		}
		if (inputs.contains(step.id) || constants.contains(step.id) || variables.contains(step.id)) {
			setError(error, QStringLiteral("step id collides with pool name: %1").arg(step.id));
			return false;
		}
		for (const QJsonValue& value : step.metadata.value(QStringLiteral("defConst")).toArray()) {
			const QJsonObject item = value.toObject();
			const QString name = item.value(QStringLiteral("name")).toString().trimmed();
			if (name.isEmpty()) {
				setError(error, QStringLiteral("defConst name is empty in step %1").arg(step.id));
				return false;
			}
			if (inputs.contains(name) || constants.contains(name) || variables.contains(name)) {
				setError(error, QStringLiteral("defConst name already exists: %1").arg(name));
				return false;
			}
			if (!item.contains(QStringLiteral("value"))) {
				setError(error, QStringLiteral("defConst %1 has no value").arg(name));
				return false;
			}
			constants.insert(name);
		}

		QString constraintError;
		if (!validateConstraints(step.metadata, &constraintError)) {
			setError(error, QStringLiteral("step %1: %2").arg(step.id, constraintError));
			return false;
		}
		if (!check(step.arguments, steps) || !check(step.metadata.value(QStringLiteral("constraints")), steps))
			return false;

		for (const QJsonValue& value : step.metadata.value(QStringLiteral("defVar")).toArray()) {
			const QJsonObject item = value.toObject();
			const QString name = item.value(QStringLiteral("name")).toString().trimmed();
			if (name.isEmpty()) {
				setError(error, QStringLiteral("defVar name is empty in step %1").arg(step.id));
				return false;
			}
			if (inputs.contains(name) || constants.contains(name) || variables.contains(name)) {
				setError(error, QStringLiteral("defVar name already exists: %1").arg(name));
				return false;
			}
			const QJsonObject source = item.value(QStringLiteral("source")).toObject();
			const QString sourceKind = source.value(QStringLiteral("kind")).toString();
			const QString sourceStep = source.value(QStringLiteral("stepId")).toString();
			if (!sourceKind.isEmpty() && sourceKind != QStringLiteral("step")
				&& sourceKind != QStringLiteral("reasoning")) {
				setError(error, QStringLiteral("defVar %1 source.kind must be step or reasoning").arg(name));
				return false;
			}
			if (step.intent == QStringLiteral("null") && sourceKind == QStringLiteral("step")
				&& (sourceStep.isEmpty() || !steps.contains(sourceStep))) {
				setError(error, QStringLiteral("defVar %1 on null must reference a prior step or use reasoning source")
					.arg(name));
				return false;
			}
			if (!sourceStep.isEmpty() && sourceStep != step.id && !steps.contains(sourceStep)) {
				setError(error, QStringLiteral("defVar %1 source step is not prior: %2").arg(name, sourceStep));
				return false;
			}
			const QJsonValue description = item.value(QStringLiteral("description"));
			if (description.isUndefined() || description.isNull()
				|| (description.isString() && description.toString().trimmed().isEmpty())) {
				setError(error, QStringLiteral("defVar %1 requires a description").arg(name));
				return false;
			}
			if (description.isArray()) {
				if (description.toArray().isEmpty()) {
					setError(error, QStringLiteral("defVar %1 description template is empty").arg(name));
					return false;
				}
				for (const QJsonValue& part : description.toArray()) {
					if (!part.isString() && !isRefObject(part)) {
						setError(error, QStringLiteral("defVar %1 description template must be strings or $ref").arg(name));
						return false;
					}
				}
			} else if (description.isObject()) {
				const QJsonObject object = description.toObject();
				if (!object.value(QStringLiteral("desc")).isString()
					|| object.value(QStringLiteral("desc")).toString().trimmed().isEmpty()) {
					setError(error, QStringLiteral("defVar %1 description.desc is required").arg(name));
					return false;
				}
				if (!object.value(QStringLiteral("needs")).isArray()) {
					setError(error, QStringLiteral("defVar %1 description.needs must be an array").arg(name));
					return false;
				}
				for (const QJsonValue& need : object.value(QStringLiteral("needs")).toArray()) {
					const QString path = need.toString();
					const int dot = path.indexOf(QLatin1Char('.'));
					const QString root = dot > 0 ? path.left(dot) : QString();
					const QString member = dot > 0 ? path.mid(dot + 1) : QString();
					const QString memberRoot = member.section(QLatin1Char('.'), 0, 0);
					bool exists = false;
					if (root == QStringLiteral("inputs"))
						exists = inputs.contains(memberRoot);
					else if (root == QStringLiteral("constants"))
						exists = constants.contains(memberRoot);
					else if (root == QStringLiteral("variables"))
						exists = variables.contains(memberRoot);
					else if (root == QStringLiteral("steps"))
						exists = steps.contains(memberRoot);
					if (!need.isString() || !exists) {
						setError(error, QStringLiteral("defVar %1 description.needs has invalid path: %2")
							.arg(name, path));
						return false;
					}
				}
			} else if (!description.isString()) {
				setError(error, QStringLiteral("defVar %1 description has invalid shape").arg(name));
				return false;
			}
			if (description.isArray() && !check(description, steps))
				return false;
			variables.insert(name);
		}

		if (isReviewStep(step.intent, step.metadata))
			skippedSteps.insert(step.id);
		steps.insert(step.id);
	}

	// 未使用的常量/变量不构成错误；它们可能用于后续人工编辑或诊断。
	Q_UNUSED(usedConstants)
	Q_UNUSED(usedVariables)

	return true;
}

bool validateRuleDependent(const Intent& intent, const QJsonObject& rules, QString* error)
{
	if (rules.value(QStringLiteral("allowBareLiterals")).toBool(true))
		return true;

	std::function<bool(const QJsonValue&, const QString&)> check =
		[&](const QJsonValue& value, const QString& path) -> bool {
		if (value.isObject()) {
			if (isRefObject(value))
				return true;
			const QJsonObject object = value.toObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
				if (!check(it.value(), path + QLatin1Char('.') + it.key()))
					return false;
			}
			return true;
		}
		if (value.isArray()) {
			const QJsonArray array = value.toArray();
			for (int i = 0; i < array.size(); ++i) {
				if (!check(array.at(i), path + QStringLiteral("[%1]").arg(i)))
					return false;
			}
			return true;
		}
		setError(error, QStringLiteral("bare literal in step.arguments: %1").arg(path));
		return false;
	};

	for (const ChainStep& step : flattenedSteps(intent.chain)) {
		// output 的 template 是展示文本，不是传给 executor 的裸数据。
		if (step.intent == QStringLiteral("output"))
			continue;
		if (!check(step.arguments, step.id))
			return false;
	}
	return true;
}

bool bindParameters(const Intent& intent, const QJsonObject& arguments,
	QJsonObject* out, QString* error)
{
	if (!validateConstraintArguments(intent, arguments, error))
		return false;
	QJsonObject bound = arguments;
	QStringList missing;
	for (const IntentParameter& parameter : intent.parameters) {
		if (parameter.name.trimmed().isEmpty())
			continue;
		if (bound.contains(parameter.name))
			continue;
		if (!parameter.defaultValue.isUndefined()) {
			bound.insert(parameter.name, parameter.defaultValue);
			continue;
		}
		missing.append(parameter.name);
	}
	if (!missing.isEmpty()) {
		setError(error, QStringLiteral("missing required parameter(s): %1").arg(missing.join(QStringLiteral(", "))));
		return false;
	}
	if (out)
		*out = bound;
	return true;
}

QJsonObject parametersSchema(const QVector<IntentParameter>& parameters, bool allowRefs)
{
	QJsonObject properties;
	QJsonArray required;
	for (const IntentParameter& parameter : parameters) {
		if (parameter.name.trimmed().isEmpty())
			continue;
		QJsonObject property{ { QStringLiteral("type"), parameter.type } };
		if (allowRefs) {
			QJsonObject refSchema{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("properties"), QJsonObject{
					{ QStringLiteral("$ref"), QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } } }
				} },
				{ QStringLiteral("required"), QJsonArray{ QStringLiteral("$ref") } },
				{ QStringLiteral("additionalProperties"), false }
			};
			property = QJsonObject{
				{ QStringLiteral("anyOf"), QJsonArray{
					QJsonObject{ { QStringLiteral("type"), parameter.type } },
					refSchema
				} },
				{ QStringLiteral("description"),
					QStringLiteral("Literal value, or {\"$ref\":\"inputs|constants|variables|steps...\"}.") }
			};
		}
		if (!parameter.defaultValue.isUndefined())
			property.insert(QStringLiteral("default"), parameter.defaultValue);
		properties.insert(parameter.name, property);
		if (parameter.defaultValue.isUndefined())
			required.append(parameter.name);
	}
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("properties"), properties },
		{ QStringLiteral("required"), required }
	};
}

QVector<IntentParameter> inferParameters(const QJsonObject& args)
{
	QVector<IntentParameter> parameters;
	for (auto it = args.constBegin(); it != args.constEnd(); ++it) {
		IntentParameter parameter;
		parameter.name = it.key();
		parameter.type = jsonTypeName(it.value());

		// 生成参数不保留默认值；调用方必须写齐。
		parameter.defaultValue = QJsonValue(QJsonValue::Undefined);
		parameters.append(parameter);
	}
	return parameters;
}

QString jsonTypeName(const QJsonValue& value)
{
	if (value.isBool())
		return QStringLiteral("boolean");
	if (value.isDouble()) {
		const double number = value.toDouble();
		return qFuzzyCompare(number, static_cast<double>(static_cast<qint64>(number)))
			? QStringLiteral("integer")
			: QStringLiteral("number");
	}
	if (value.isObject())
		return QStringLiteral("object");
	if (value.isArray())
		return QStringLiteral("array");
	if (value.isNull())
		return QStringLiteral("null");
	return QStringLiteral("string");
}
} // namespace UlinCore
