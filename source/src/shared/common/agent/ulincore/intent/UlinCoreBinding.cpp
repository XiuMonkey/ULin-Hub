#include "common/agent/ulincore/intent/UlinCoreBinding.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QSet>
#include <QStringList>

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
} // namespace

QJsonValue UlinCoreScope::resolve(const QString& path, QString* error) const
{
	const QStringList parts = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		setError(error, QStringLiteral("empty $ref path"));
		return QJsonValue(QJsonValue::Undefined);
	}

	QJsonValue current;
	if (parts.first() == QStringLiteral("inputs"))
		current = inputs;
	else if (parts.first() == QStringLiteral("constants"))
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

bool evaluateConditions(const QJsonArray& conditions, const UlinCoreScope& scope, QString* error)
{
	for (const QJsonValue& value : conditions) {
		const QJsonObject condition = value.toObject();
		if (condition.isEmpty() || !condition.contains(QStringLiteral("op"))) {
			setError(error, QStringLiteral("invalid when condition"));
			return false;
		}

		auto operand = [&scope, error](const QJsonValue& raw) -> QJsonValue {
			if (isRefObject(raw)) {
				const QString path = raw.toObject().value(QStringLiteral("$ref")).toString();
				return scope.resolve(path, error);
			}
			return raw;
		};

		const QJsonValue left = operand(condition.value(QStringLiteral("left")));
		const QJsonValue right = operand(condition.value(QStringLiteral("right")));
		if (error && !error->isEmpty())
			return false;

		const QString op = condition.value(QStringLiteral("op")).toString();
		bool result = false;
		if (op == QStringLiteral("==")) {
			result = left == right;
		} else if (op == QStringLiteral("!=")) {
			result = !(left == right);
		} else if (op == QStringLiteral("contains")) {
			if (left.isString())
				result = left.toString().contains(right.toString());
			else if (left.isArray())
				result = left.toArray().contains(right);
			else {
				setError(error, QStringLiteral("contains requires string or array"));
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

		if (!result)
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
	for (auto it = intent.chain.constants.constBegin(); it != intent.chain.constants.constEnd(); ++it)
		constants.insert(it.key());
	for (const IntentVariable& variable : intent.chain.variables)
		variables.insert(variable.name);

	for (const QString& name : constants) {
		if (inputs.contains(name)) {
			setError(error, QStringLiteral("constant collides with input: %1").arg(name));
			return false;
		}
	}
	for (const QString& name : variables) {
		if (inputs.contains(name) || constants.contains(name)) {
			setError(error, QStringLiteral("variable collides with input/constant: %1").arg(name));
			return false;
		}
	}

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
					setError(error, QStringLiteral("unknown constant in $ref: %1").arg(path));
					return false;
				}
				usedConstants.insert(parts.at(1));
			} else if (parts.first() == QStringLiteral("variables")) {
				if (!variables.contains(parts.at(1))) {
					setError(error, QStringLiteral("unknown variable in $ref: %1").arg(path));
					return false;
				}
				usedVariables.insert(parts.at(1));
			} else if (parts.first() == QStringLiteral("steps")) {
				if (!priorSteps.contains(parts.at(1))) {
					setError(error, QStringLiteral("forward or unknown step in $ref: %1").arg(path));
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

	for (const IntentStep& step : intent.chain.steps) {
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
		if (!check(step.arguments, steps) || !check(step.when, steps))
			return false;
		steps.insert(step.id);
	}

	for (const QString& name : constants) {
		if (!usedConstants.contains(name)) {
			setError(error, QStringLiteral("unused constant: %1").arg(name));
			return false;
		}
	}
	for (const QString& name : variables) {
		if (!usedVariables.contains(name)) {
			setError(error, QStringLiteral("unused variable: %1").arg(name));
			return false;
		}
	}

	// 常量如果和输入值完全相同，说明它本应是 inputs 引用，而不是固定值。
	for (auto constant = intent.chain.constants.constBegin();
		constant != intent.chain.constants.constEnd(); ++constant) {
		for (const IntentParameter& parameter : intent.parameters) {
			if (parameter.defaultValue.isUndefined())
				continue;
			if (constant.value() == parameter.defaultValue) {
				setError(error, QStringLiteral("constant %1 duplicates input default %2")
					.arg(constant.key(), parameter.name));
				return false;
			}
		}
	}
	return true;
}

bool bindParameters(const Intent& intent, const QJsonObject& arguments,
	QJsonObject* out, QString* error)
{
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

QJsonObject parametersSchema(const QVector<IntentParameter>& parameters)
{
	QJsonObject properties;
	QJsonArray required;
	for (const IntentParameter& parameter : parameters) {
		if (parameter.name.trimmed().isEmpty())
			continue;
		QJsonObject property{ { QStringLiteral("type"), parameter.type } };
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
