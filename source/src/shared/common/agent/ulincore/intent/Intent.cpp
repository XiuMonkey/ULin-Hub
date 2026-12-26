#include "common/agent/ulincore/intent/Intent.h"

#include <QJsonArray>
#include <QSet>

namespace UlinCore
{
bool isReviewStep(const QString& name, const QJsonObject& metadata, const Intent* target)
{
	const auto tags = metadata.value(QStringLiteral("tags")).toArray();
	return name == QStringLiteral("null") || tags.contains(QStringLiteral("asPrompt"))
		|| tags.contains(QStringLiteral("asSkill")) || tags.contains(QStringLiteral("withSkill"))
		|| (target && !target->hasNative() && !target->hasChain() && (target->hasPrompt() || target->hasSkill()));
}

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
	if (!onFalse.isUndefined())
		object.insert(QStringLiteral("onFalse"), onFalse);
	return object;
}

ChainStep ChainStep::fromJson(const QJsonObject& json)
{
	ChainStep step;
	step.id = json.value(QStringLiteral("id")).toString();
	step.intent = json.value(QStringLiteral("intent")).toString();
	step.arguments = json.value(QStringLiteral("arguments")).toObject();
	step.metadata = json.value(QStringLiteral("metadata")).toObject();
	step.onFalse = json.value(QStringLiteral("onFalse"));
	// 旧定义的整组条件只在读取边界转换。无法无损转换时保留原文，让校验明确失败。
	const auto key = QStringLiteral("constraints");
	const QJsonValue legacy = json.value(key);
	if (legacy.isUndefined())
		return step;

	QJsonObject group = legacy.toObject();
	const QJsonValue when = group.take(QStringLiteral("when"));
	const QJsonValue because = group.take(QStringLiteral("because"));
	const QJsonArray comparisons = when.toArray();
	if (step.metadata.contains(key) || !legacy.isObject()
		|| (!when.isUndefined() && !when.isArray()) || (!because.isUndefined() && !because.isString())
		|| !group.isEmpty()
		|| (because.isString() && comparisons.size() != 1 && step.metadata.contains(QStringLiteral("legacyBecause")))) {
		step.metadata.insert(key, QJsonObject{
			{ QStringLiteral("step.constraints"), legacy },
			{ QStringLiteral("metadata.constraints"), step.metadata.value(key) }
		});
		return step;
	}
	QJsonArray items;
	for (const auto& comparison : comparisons) {
		QJsonObject item{ { QStringLiteral("when"), comparison } };
		if (comparisons.size() == 1 && because.isString())
			item.insert(QStringLiteral("because"), because);
		items.append(item);
	}
	if (comparisons.size() != 1 && because.isString())
		step.metadata.insert(QStringLiteral("legacyBecause"), because);
	if (!items.isEmpty())
		step.metadata.insert(key, items);
	return step;
}

QJsonArray ChainBranch::toJson() const
{
	QJsonArray stepArray;
	for (const ChainStep& step : steps)
		stepArray.append(step.toJson());
	return stepArray;
}

ChainBranch ChainBranch::fromJson(const QJsonArray& json)
{
	ChainBranch branch;
	for (const QJsonValue& value : json)
		branch.steps.append(ChainStep::fromJson(value.toObject()));
	return branch;
}

bool IntentChain::isEmpty() const
{
	for (const ChainBranch& branch : branches) {
		if (!branch.steps.isEmpty())
			return false;
	}
	return true;
}

QJsonArray IntentChain::toJson() const
{
	QJsonArray branchArray;
	for (const ChainBranch& branch : branches)
		branchArray.append(branch.toJson());
	return branchArray;
}

IntentChain IntentChain::fromJson(const QJsonValue& json)
{
	IntentChain chain;
	if (json.isUndefined() || json.isNull())
		return chain;
	if (json.isObject()) {
		// 旧单链 {"steps":[...]} 读成一条链；旧空链不产生分支。
		const QJsonValue stepsValue = json.toObject().value(QStringLiteral("steps"));
		if (!stepsValue.isUndefined() && !stepsValue.isArray()) {
			chain.shapeError = QStringLiteral("chain.steps must be an array");
			return chain;
		}
		const QJsonArray steps = stepsValue.toArray();
		for (int i = 0; i < steps.size(); ++i) {
			if (!steps.at(i).isObject()) {
				chain.shapeError = QStringLiteral("chain.steps[%1] must be an object").arg(i);
				return chain;
			}
		}
		if (!steps.isEmpty())
			chain.branches.append(ChainBranch::fromJson(steps));
	} else if (json.isArray()) {
		// 新平级链：[[step, ...], [step, ...]]，从 branches[0] 进入。
		const QJsonArray branchArray = json.toArray();
		for (int b = 0; b < branchArray.size(); ++b) {
			if (!branchArray.at(b).isArray()) {
				chain.shapeError = QStringLiteral("chain[%1] must be a step array").arg(b);
				return chain;
			}
			const QJsonArray branchSteps = branchArray.at(b).toArray();
			for (int s = 0; s < branchSteps.size(); ++s) {
				if (!branchSteps.at(s).isObject()) {
					chain.shapeError = QStringLiteral("chain[%1][%2] must be an object").arg(b).arg(s);
					return chain;
				}
			}
			chain.branches.append(ChainBranch::fromJson(branchSteps));
		}
	} else {
		chain.shapeError = QStringLiteral("chain must be an array of step arrays");
		return chain;
	}

	// 步骤 id 缺失时跨全部分支补确定性默认值，避免重名。
	QSet<QString> usedIds;
	for (const ChainBranch& branch : chain.branches) {
		for (const ChainStep& step : branch.steps) {
			if (!step.id.trimmed().isEmpty())
				usedIds.insert(step.id);
		}
	}
	int nextId = 1;
	for (ChainBranch& branch : chain.branches) {
		for (ChainStep& step : branch.steps) {
			if (!step.id.trimmed().isEmpty())
				continue;
			QString id;
			do {
				id = QStringLiteral("step_%1").arg(nextId++);
			} while (usedIds.contains(id));
			step.id = id;
			usedIds.insert(id);
		}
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
	intent.chain = IntentChain::fromJson(json.value(QStringLiteral("chain")));
	return intent;
}
} // namespace UlinCore
