#include "common/agent/ulincore/intent/Intent.h"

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

QJsonObject ChainStep::toJson() const
{
	QJsonObject object{
		{ QStringLiteral("id"), id },
		{ QStringLiteral("intent"), intent },
		{ QStringLiteral("arguments"), arguments }
	};
	if (!metadata.isEmpty()) {
		QJsonObject persisted = metadata;
		QJsonArray defs = persisted.value(QStringLiteral("defVar")).toArray();
		for (int i = 0; i < defs.size(); ++i) {
			QJsonObject def = defs.at(i).toObject();
			def.remove(QStringLiteral("value"));
			defs.replace(i, def);
		}
		if (!defs.isEmpty())
			persisted.insert(QStringLiteral("defVar"), defs);
		object.insert(QStringLiteral("metadata"), persisted);
	}

	QJsonObject constraints;
	if (!when.isEmpty())
		constraints.insert(QStringLiteral("when"), when);
	if (!because.isEmpty())
		constraints.insert(QStringLiteral("because"), because);
	if (!constraints.isEmpty())
		object.insert(QStringLiteral("constraints"), constraints);
	return object;
}

ChainStep ChainStep::fromJson(const QJsonObject& json)
{
	ChainStep step;
	step.id = json.value(QStringLiteral("id")).toString();
	step.intent = json.value(QStringLiteral("intent")).toString();
	step.arguments = json.value(QStringLiteral("arguments")).toObject();
	step.metadata = json.value(QStringLiteral("metadata")).toObject();
	const QJsonObject constraints = json.value(QStringLiteral("constraints")).toObject();
	step.when = constraints.value(QStringLiteral("when")).toArray();
	step.because = constraints.value(QStringLiteral("because")).toString();
	return step;
}

QJsonObject IntentChain::toJson() const
{
	QJsonArray stepArray;
	for (const ChainStep& step : steps)
		stepArray.append(step.toJson());
	return QJsonObject{ { QStringLiteral("steps"), stepArray } };
}

IntentChain IntentChain::fromJson(const QJsonObject& json)
{
	IntentChain chain;
	for (const QJsonValue& value : json.value(QStringLiteral("steps")).toArray())
		chain.steps.append(ChainStep::fromJson(value.toObject()));

	// 步骤 id 缺失时补确定性默认值，保证池可绑定。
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
	for (const QJsonValue& value : json.value(QStringLiteral("parameters")).toArray())
		intent.parameters.append(IntentParameter::fromJson(value.toObject()));
	intent.chain = IntentChain::fromJson(json.value(QStringLiteral("chain")).toObject());
	return intent;
}
} // namespace UlinCore
