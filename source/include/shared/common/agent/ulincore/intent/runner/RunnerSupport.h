#pragma once

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace UlinCore
{
namespace RunnerSupport
{
inline bool referencesDynamicValue(const QJsonValue& value)
{
	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		const QString ref = object.value(QStringLiteral("$ref")).toString();
		if (ref.startsWith(QStringLiteral("steps.")) || ref.startsWith(QStringLiteral("variables.")))
			return true;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			if (referencesDynamicValue(it.value()))
				return true;
		}
		return false;
	}
	if (value.isArray()) {
		for (const QJsonValue& item : value.toArray()) {
			if (referencesDynamicValue(item))
				return true;
		}
	}
	return false;
}

inline QString firstBareLiteralPath(const QJsonValue& value, const QString& path, QJsonValue* literal = nullptr)
{
	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		if (object.size() == 1 && object.contains(QStringLiteral("$ref")))
			return QString();
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const QString found = firstBareLiteralPath(it.value(), path + QLatin1Char('.') + it.key(), literal);
			if (!found.isEmpty())
				return found;
		}
		return QString();
	}
	if (value.isArray()) {
		const QJsonArray array = value.toArray();
		for (int i = 0; i < array.size(); ++i) {
			const QString found = firstBareLiteralPath(array.at(i), path + QStringLiteral("[%1]").arg(i), literal);
			if (!found.isEmpty())
				return found;
		}
		return QString();
	}
	if (!value.isUndefined() && !value.isNull()) {
		if (literal)
			*literal = value;
		return path;
	}
	return QString();
}

inline bool applyLiveConstants(const QJsonObject& metadata, UlinCoreScope* scope, QString* error)
{
	for (const QJsonValue& value : metadata.value(QStringLiteral("defConst")).toArray()) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defConst name is empty");
			return false;
		}
		if (!item.contains(QStringLiteral("value"))) {
			*error = QStringLiteral("defConst %1 has no value").arg(name);
			return false;
		}
		const bool forceConst = item.value(QStringLiteral("forceConst")).toBool();
		if (scope->variables.contains(name)) {
			*error = QStringLiteral("defConst name collides with variables.%1").arg(name);
			return false;
		}
		if (scope->inputs.contains(name) && !forceConst) {
			*error = QStringLiteral("defConst %1 collides with inputs.%1; "
				"use $ref inputs.%1 if this value must follow the parameter, "
				"or add \"forceConst\": true if it is an independent fixed constant").arg(name);
			return false;
		}
		if (scope->constants.contains(name)) {
			*error = QStringLiteral("defConst %1 already exists").arg(name);
			return false;
		}
		if (!forceConst) {
			for (auto input = scope->inputs.constBegin(); input != scope->inputs.constEnd(); ++input) {
				if (item.value(QStringLiteral("value")) == input.value()) {
					*error = QStringLiteral("defConst %1 duplicates the value of inputs.%2; "
						"use $ref inputs.%2 if this value must follow the parameter, "
						"or add \"forceConst\": true if it is an independent fixed constant")
						.arg(name, input.key());
					return false;
				}
			}
		}
		QJsonObject entry{ { QStringLiteral("value"), item.value(QStringLiteral("value")) } };
		if (item.value(QStringLiteral("description")).isString())
			entry.insert(QStringLiteral("description"), item.value(QStringLiteral("description")));
		scope->constants.insert(name, entry);
	}
	return true;
}

inline QJsonObject normalizedVariableSource(const QJsonObject& source, const QString& currentStepId,
	const QString& currentIntent, QString* error)
{
	QString kind = source.value(QStringLiteral("kind")).toString();
	const QString declaredStep = source.value(QStringLiteral("stepId")).toString();
	if (kind.isEmpty())
		kind = QStringLiteral("step");   // 兼容旧定义：省略 kind 时沿用当前/声明步骤
	if (kind != QStringLiteral("step") && kind != QStringLiteral("reasoning")) {
		*error = QStringLiteral("defVar source.kind must be step or reasoning");
		return {};
	}
	QJsonObject normalized{ { QStringLiteral("kind"), kind } };
	if (kind == QStringLiteral("step")) {
		QString sourceStep = declaredStep;
		if (sourceStep.isEmpty() && currentIntent != QStringLiteral("null"))
			sourceStep = currentStepId;
		if (sourceStep.isEmpty()) {
			*error = QStringLiteral("defVar source.kind=step requires a source step");
			return {};
		}
		normalized.insert(QStringLiteral("stepId"), sourceStep);
		const QString path = source.value(QStringLiteral("path")).toString().trimmed();
		if (!path.isEmpty())
			normalized.insert(QStringLiteral("path"), path);
	}
	return normalized;
}

inline QJsonObject variableFillRequest(const QString& name, const QJsonValue& type,
	const QJsonValue& description, const QString& stepId, const QJsonObject& source)
{
	QJsonObject request{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("type"), type },
		{ QStringLiteral("description"), description },
		{ QStringLiteral("step"), stepId }
	};
	if (!source.isEmpty())
		request.insert(QStringLiteral("source"), source);
	return request;
}

inline bool applyLiveVariables(const IntentCall& call, const IntentResult&,
	UlinCoreScope* scope, const UlinCoreIntentRunner::VariableFiller& filler, QString* error)
{
	for (const QJsonValue& value : call.metadata.value(QStringLiteral("defVar")).toArray()) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defVar name is empty");
			return false;
		}
		if (scope->constants.contains(name) || scope->variables.contains(name)) {
			*error = QStringLiteral("同名变量不允许重定义：%1").arg(name);
			return false;
		}

		QJsonValue variableValue;
		if (item.contains(QStringLiteral("value"))) {
			QString valueError;
			variableValue = resolveValue(item.value(QStringLiteral("value")), *scope, &valueError);
			if (!valueError.isEmpty()) {
				*error = QStringLiteral("live defVar %1 sample value: %2").arg(name, valueError);
				return false;
			}
		} else if (scope->inputs.contains(name)) {
			variableValue = scope->inputs.value(name);
		} else {
			const QJsonObject source = item.value(QStringLiteral("source")).toObject();
			const QJsonObject normalizedSource = normalizedVariableSource(source, call.stepId, call.name, error);
			if (normalizedSource.isEmpty())
				return false;
			if (normalizedSource.value(QStringLiteral("kind")).toString() == QStringLiteral("step")) {
				const QString sourceStep = normalizedSource.value(QStringLiteral("stepId")).toString();
				if (!scope->steps.contains(sourceStep)) {
					*error = QStringLiteral("live defVar %1 cannot resolve source step: %2").arg(name, sourceStep);
					return false;
				}
			}
			if (!filler) {
				*error = QStringLiteral("live defVar %1 requires variable inference, but no filler is available").arg(name);
				return false;
			}
			const QJsonObject request = variableFillRequest(name, item.value(QStringLiteral("type")),
				item.value(QStringLiteral("description")), call.stepId, normalizedSource);
			const QJsonObject context{
				{ QStringLiteral("inputs"), scope->inputs },
				{ QStringLiteral("constants"), scope->constants },
				{ QStringLiteral("variables"), scope->variables },
				{ QStringLiteral("steps"), scope->steps }
			};
			QJsonValue filled;
			QString fillError;
			if (!filler(request, context, &filled, &fillError)) {
				*error = fillError.isEmpty()
					? QStringLiteral("could not fill live variable %1").arg(name) : fillError;
				return false;
			}
			variableValue = filled;
		}
		scope->variables.insert(name, variableValue);
	}
	return true;
}

inline QString resultEnvelopeJson(const IntentResult& result, int maxChars = 0)
{
	return QString::fromUtf8(QJsonDocument(result.toJson(maxChars)).toJson(QJsonDocument::Compact));
}

inline int resultCharLimit(const UlinCoreKernel::Options& options, const IntentResult& result)
{
	if (!result.ok)
		return qMin(options.maxIntentResultChars, options.maxErrorResultChars);
	if (result.kind == QStringLiteral("file"))
		return qMin(options.maxIntentResultChars, options.maxFileResultChars);
	if (result.kind == QStringLiteral("search"))
		return qMin(options.maxIntentResultChars, options.maxSearchResultChars);
	return qMin(options.maxIntentResultChars, options.maxTextResultChars);
}

// 结果超限截断：调用方只关心“文本 + 限长”，不重复写三行。
inline QString truncatedResultText(const UlinCoreKernel::Options& options, const IntentResult& result,
	const QString& fallbackError)
{
	QString content = result.ok
		? result.content
		: (result.error.isEmpty() ? fallbackError : result.error);
	const int limit = resultCharLimit(options, result);
	if (content.size() > limit) {
		const int dropped = content.size() - limit;
		content = content.left(limit)
			+ QStringLiteral("\n...[truncated %1 chars]").arg(dropped);
	}
	return content;
}

inline QJsonValue parameterizeGeneratedValue(const QJsonValue& value, const QJsonObject& inputs,
	QJsonObject* constants, int* constantIndex)
{
	for (auto it = inputs.constBegin(); it != inputs.constEnd(); ++it) {
		if (value == it.value())
			return QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.") + it.key() } };
	}

	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		if (object.size() == 1 && object.contains(QStringLiteral("$ref")))
			return value;
		QJsonObject resolved;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it)
			resolved.insert(it.key(), parameterizeGeneratedValue(it.value(), inputs, constants, constantIndex));
		return resolved;
	}
	if (value.isArray()) {
		QJsonArray resolved;
		for (const QJsonValue& item : value.toArray())
			resolved.append(parameterizeGeneratedValue(item, inputs, constants, constantIndex));
		return resolved;
	}
	if (value.isUndefined())
		return value;

	const QString name = QStringLiteral("const_%1").arg(++(*constantIndex));
	constants->insert(name, QJsonObject{ { QStringLiteral("value"), value } });
	return QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("constants.") + name } };
}

inline bool parseIntentJson(const QString& text, Intent* out, QString* error)
{
	const int start = text.indexOf(QLatin1Char('{'));
	const int end = text.lastIndexOf(QLatin1Char('}'));
	if (start < 0 || end <= start) {
		if (error)
			*error = QStringLiteral("authored Intent does not contain a JSON object");
		return false;
	}

	QJsonParseError parseError{};
	const QJsonDocument document = QJsonDocument::fromJson(text.mid(start, end - start + 1).toUtf8(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
		if (error)
			*error = QStringLiteral("authored Intent JSON is invalid: %1").arg(parseError.errorString());
		return false;
	}

	QJsonObject object = document.object();
	if (object.value(QStringLiteral("Intent")).isObject())
		object = object.value(QStringLiteral("Intent")).toObject();
	if (out)
		*out = Intent::fromJson(object);
	return true;
}

} // namespace RunnerSupport
} // namespace UlinCore
