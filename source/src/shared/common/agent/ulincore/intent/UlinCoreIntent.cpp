#include "common/agent/ulincore/intent/UlinCoreIntent.h"

#include <QJsonArray>

namespace UlinCore
{
QJsonObject IntentParameter::toJson() const
{
	QJsonObject object{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("type"), type }
	};
	if (!defaultValue.isUndefined())
		object.insert(QStringLiteral("default"), defaultValue);
	return object;
}

IntentParameter IntentParameter::fromJson(const QJsonObject& json)
{
	IntentParameter parameter;
	parameter.name = json.value(QStringLiteral("name")).toString();
	parameter.type = json.value(QStringLiteral("type")).toString(QStringLiteral("string"));
	parameter.defaultValue = json.value(QStringLiteral("default"));
	return parameter;
}

QJsonObject IntentVariable::toJson() const
{
	QJsonObject object{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("type"), type }
	};
	if (!description.isEmpty())
		object.insert(QStringLiteral("description"), description);
	return object;
}

IntentVariable IntentVariable::fromJson(const QJsonObject& json)
{
	IntentVariable variable;
	variable.name = json.value(QStringLiteral("name")).toString();
	variable.type = json.value(QStringLiteral("type")).toString(QStringLiteral("string"));
	variable.description = json.value(QStringLiteral("description")).toString();
	return variable;
}

QJsonObject IntentStep::toJson() const
{
	QJsonObject object{
		{ QStringLiteral("id"), id },
		{ QStringLiteral("intent"), intent },
		{ QStringLiteral("arguments"), arguments }
	};

	QJsonObject constraints;
	if (!when.isEmpty())
		constraints.insert(QStringLiteral("when"), when);
	if (!because.isEmpty())
		constraints.insert(QStringLiteral("because"), because);
	if (!constraints.isEmpty())
		object.insert(QStringLiteral("constraints"), constraints);
	return object;
}

IntentStep IntentStep::fromJson(const QJsonObject& json)
{
	IntentStep step;
	step.id = json.value(QStringLiteral("id")).toString();
	step.intent = json.value(QStringLiteral("intent")).toString();
	step.arguments = json.value(QStringLiteral("arguments")).toObject();
	const QJsonObject constraints = json.value(QStringLiteral("constraints")).toObject();
	step.when = constraints.value(QStringLiteral("when")).toArray();
	step.because = constraints.value(QStringLiteral("because")).toString();
	return step;
}

QJsonObject IntentChain::toJson() const
{
	QJsonArray variableArray;
	for (const IntentVariable& variable : variables)
		variableArray.append(variable.toJson());

	QJsonArray stepArray;
	for (const IntentStep& step : steps)
		stepArray.append(step.toJson());

	return QJsonObject{
		{ QStringLiteral("constants"), constants },
		{ QStringLiteral("variables"), variableArray },
		{ QStringLiteral("steps"), stepArray }
	};
}

IntentChain IntentChain::fromJson(const QJsonObject& json)
{
	IntentChain chain;
	chain.constants = json.value(QStringLiteral("constants")).toObject();
	for (const QJsonValue& value : json.value(QStringLiteral("variables")).toArray())
		chain.variables.append(IntentVariable::fromJson(value.toObject()));
	for (const QJsonValue& value : json.value(QStringLiteral("steps")).toArray())
		chain.steps.append(IntentStep::fromJson(value.toObject()));

	// 新 schema 要求稳定 id；缺失时补一个确定性的默认值，避免池无法绑定。
	for (int i = 0; i < chain.steps.size(); ++i) {
		if (chain.steps[i].id.trimmed().isEmpty())
			chain.steps[i].id = QStringLiteral("step_%1").arg(i + 1);
	}
	return chain;
}

bool isTemplateEmpty(const QJsonValue& value)
{
	if (value.isUndefined() || value.isNull())
		return true;
	if (value.isString())
		return value.toString().trimmed().isEmpty();
	if (value.isArray())
		return value.toArray().isEmpty();
	if (value.isObject())
		return value.toObject().isEmpty();
	return false;
}

QJsonObject Intent::toJson() const
{
	QJsonArray parameterArray;
	for (const IntentParameter& parameter : parameters)
		parameterArray.append(parameter.toJson());

	QJsonObject object{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("description"), description },
		{ QStringLiteral("prompt"), prompt.isUndefined() ? QJsonValue(QString()) : prompt },
		{ QStringLiteral("skill"), skill.isUndefined() ? QJsonValue(QString()) : skill },
		{ QStringLiteral("executor"), executor },
		{ QStringLiteral("parameters"), parameterArray }
	};
	if (!generationFidelity.isEmpty())
		object.insert(QStringLiteral("generationFidelity"), generationFidelity);
	if (!chain.isEmpty())
		object.insert(QStringLiteral("chain"), chain.toJson());
	return object;
}

Intent Intent::fromJson(const QJsonObject& json)
{
	Intent intent;
	intent.name = json.value(QStringLiteral("name")).toString();
	intent.description = json.value(QStringLiteral("description")).toString();
	intent.prompt = json.value(QStringLiteral("prompt"));
	intent.skill = json.value(QStringLiteral("skill"));
	intent.executor = json.value(QStringLiteral("executor")).toString();
	intent.generationFidelity = json.value(QStringLiteral("generationFidelity")).toString();
	for (const QJsonValue& value : json.value(QStringLiteral("parameters")).toArray())
		intent.parameters.append(IntentParameter::fromJson(value.toObject()));
	intent.chain = IntentChain::fromJson(json.value(QStringLiteral("chain")).toObject());
	return intent;
}
} // namespace UlinCore
