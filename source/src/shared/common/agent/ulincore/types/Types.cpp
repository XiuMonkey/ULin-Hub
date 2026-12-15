#include "common/agent/ulincore/types/Types.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>

namespace UlinCore
{
// 落 JSON 时采用 OpenAI 兼容的角色名，工具结果记为 tool。
QString roleName(Role role)
{
	switch (role) {
	case Role::System:
		return QStringLiteral("system");
	case Role::User:
		return QStringLiteral("user");
	case Role::Assistant:
		return QStringLiteral("assistant");
	case Role::IntentResponse:
		return QStringLiteral("tool");
	}
	return QStringLiteral("user");
}

Role roleFromName(const QString& name)
{
	if (name == QStringLiteral("system"))
		return Role::System;
	if (name == QStringLiteral("assistant"))
		return Role::Assistant;
	if (name == QStringLiteral("tool"))
		return Role::IntentResponse;
	return Role::User;
}

bool IntentCall::readStepId(const QJsonValue& value, QString* error)
{
	const QJsonValue legacy = metadata.take(QStringLiteral("stepId"));
	if ((!value.isUndefined() && !value.isString()) || (!legacy.isUndefined() && !legacy.isString())) {
		*error = QStringLiteral("stepId must be a string");
		return false;
	}
	stepId = value.toString().trimmed();
	const QString oldId = legacy.toString().trimmed();
	if (stepId.isEmpty())
		stepId = oldId;
	else if (!oldId.isEmpty() && oldId != stepId) {
		*error = QStringLiteral("conflicting stepId and metadata.stepId");
		return false;
	}
	return true;
}

QJsonObject IntentCall::toJson() const
{
	QJsonObject object{
		{ QStringLiteral("id"), id },
		{ QStringLiteral("name"), name },
		{ QStringLiteral("arguments"), arguments },
		{ QStringLiteral("metadata"), metadata }
	};
	if (!stepId.isEmpty())
		object.insert(QStringLiteral("stepId"), stepId);
	return object;
}

IntentCall IntentCall::fromJson(const QJsonObject& json)
{
	IntentCall call;
	call.id = json.value(QStringLiteral("id")).toString();
	call.name = json.value(QStringLiteral("name")).toString();
	call.arguments = json.value(QStringLiteral("arguments")).toObject();
	call.metadata = json.value(QStringLiteral("metadata")).toObject();
	QString error;
	if (!call.readStepId(json.value(QStringLiteral("stepId")), &error))
		qWarning().noquote() << "[UlinCore] invalid historical call" << call.id << error;
	return call;
}

QJsonObject Message::toJson() const
{
	QJsonArray calls;
	for (const IntentCall& call : intentCalls)
		calls.append(call.toJson());

	return QJsonObject{
		{ QStringLiteral("role"), roleName(role) },
		{ QStringLiteral("text"), text },
		{ QStringLiteral("thinking"), thinking },
		{ QStringLiteral("intentCalls"), calls },
		{ QStringLiteral("intentCallId"), intentCallId },
		{ QStringLiteral("intentName"), intentName },
		{ QStringLiteral("isError"), isError },
		{ QStringLiteral("createdAt"), createdAt }
	};
}

Message Message::fromJson(const QJsonObject& json)
{
	Message message;
	message.role = roleFromName(json.value(QStringLiteral("role")).toString());
	message.text = json.value(QStringLiteral("text")).toString();
	message.thinking = json.value(QStringLiteral("thinking")).toString();
	const QJsonArray calls = json.value(QStringLiteral("intentCalls")).toArray();
	for (const QJsonValue& value : calls)
		message.intentCalls.append(IntentCall::fromJson(value.toObject()));
	message.intentCallId = json.value(QStringLiteral("intentCallId")).toString();
	message.intentName = json.value(QStringLiteral("intentName")).toString();
	message.isError = json.value(QStringLiteral("isError")).toBool();
	message.createdAt = static_cast<qint64>(json.value(QStringLiteral("createdAt")).toDouble());
	return message;
}

Message Message::user(const QString& text)
{
	Message message;
	message.role = Role::User;
	message.text = text;
	message.createdAt = QDateTime::currentMSecsSinceEpoch();
	return message;
}

Message Message::assistant(const QString& text, const QString& thinking)
{
	Message message;
	message.role = Role::Assistant;
	message.text = text;
	message.thinking = thinking;
	message.createdAt = QDateTime::currentMSecsSinceEpoch();
	return message;
}

Message Message::intentResult(const QString& callId, const QString& name, const QString& text, bool isError)
{
	Message message;
	message.role = Role::IntentResponse;
	message.intentCallId = callId;
	message.intentName = name;
	message.text = text;
	message.isError = isError;
	message.createdAt = QDateTime::currentMSecsSinceEpoch();
	return message;
}

void Usage::add(const Usage& other)
{
	promptTokens += other.promptTokens;
	completionTokens += other.completionTokens;
}

QJsonObject Usage::toJson() const
{
	return QJsonObject{
		{ QStringLiteral("promptTokens"), promptTokens },
		{ QStringLiteral("completionTokens"), completionTokens },
		{ QStringLiteral("totalTokens"), totalTokens() }
	};
}

Usage Usage::fromJson(const QJsonObject& json)
{
	Usage usage;
	usage.promptTokens = json.value(QStringLiteral("promptTokens")).toInt();
	usage.completionTokens = json.value(QStringLiteral("completionTokens")).toInt();
	return usage;
}

ExecuteResult ExecuteResult::success(const QString& content, const QJsonObject& data, const QString& kind)
{
	ExecuteResult result;
	result.ok = true;
	result.content = content;
	result.data = data;
	result.kind = kind;
	return result;
}

// 失败结果同时保留 error 与 "error: ..." 文本，便于直接回灌模型。
ExecuteResult ExecuteResult::failure(const QString& error)
{
	ExecuteResult result;
	result.ok = false;
	result.error = error;
	result.content = QStringLiteral("error: ") + error;
	return result;
}

IntentResult IntentResult::success(const QString& content, const QJsonObject& data, const QString& kind)
{
	IntentResult result;
	result.ok = true;
	result.content = content;
	result.data = data;
	result.kind = kind;
	return result;
}

IntentResult IntentResult::failure(const QString& error)
{
	IntentResult result;
	result.ok = false;
	result.error = error;
	result.kind = QStringLiteral("error");
	result.content = QStringLiteral("error: ") + error;
	return result;
}

namespace
{
int jsonBytes(const QJsonValue& value)
{
	if (value.isObject())
		return QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact).size();
	if (value.isArray())
		return QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact).size();
	if (value.isString())
		return value.toString().toUtf8().size();
	return 16;
}

QJsonValue truncateJson(const QJsonValue& value, int budget, bool* truncated)
{
	if (budget <= 0) {
		*truncated = true;
		return QJsonObject{
			{ QStringLiteral("truncated"), true },
			{ QStringLiteral("originalBytes"), jsonBytes(value) }
		};
	}

	if (value.isString()) {
		const QByteArray bytes = value.toString().toUtf8();
		if (bytes.size() <= budget)
			return value;
		*truncated = true;
		return QJsonObject{
			{ QStringLiteral("text"), QString::fromUtf8(bytes.left(qMax(0, budget / 2))) },
			{ QStringLiteral("truncated"), true },
			{ QStringLiteral("originalBytes"), bytes.size() }
		};
	}

	if (value.isArray()) {
		const QJsonArray array = value.toArray();
		QJsonArray kept;
		int used = 0;
		for (const QJsonValue& item : array) {
			const int itemBytes = jsonBytes(item);
			if (used + itemBytes > budget) {
				*truncated = true;
				break;
			}
			bool childTruncated = false;
			const QJsonValue child = truncateJson(item, qMax(0, budget - used), &childTruncated);
			kept.append(child);
			used += itemBytes;
			if (childTruncated)
				*truncated = true;
		}
		if (!*truncated)
			return value;
		return QJsonObject{
			{ QStringLiteral("items"), kept },
			{ QStringLiteral("truncated"), true },
			{ QStringLiteral("originalCount"), array.size() },
			{ QStringLiteral("returnedCount"), kept.size() }
		};
	}

	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		QJsonObject kept;
		int used = 0;
		bool localTruncated = false;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const int childBytes = jsonBytes(it.value());
			if (used + childBytes > budget) {
				localTruncated = true;
				break;
			}
			bool childTruncated = false;
			const QJsonValue child = truncateJson(it.value(), qMax(0, budget - used), &childTruncated);
			kept.insert(it.key(), child);
			used += childBytes;
			if (childTruncated)
				localTruncated = true;
		}
		if (!localTruncated)
			return value;
		*truncated = true;
		const QString metaKey = kept.contains(QStringLiteral("truncated"))
			? QStringLiteral("__ulincore_truncated") : QStringLiteral("truncated");
		kept.insert(metaKey, true);
		if (!kept.contains(QStringLiteral("originalBytes")))
			kept.insert(QStringLiteral("originalBytes"), jsonBytes(value));
		return kept;
	}

	return value;
}
} // namespace

QJsonObject IntentResult::toJson() const
{
	return toJson(0);
}

QJsonObject IntentResult::toJson(int maxChars) const
{
	QJsonObject payload = data;
	if (payload.isEmpty() && !content.isEmpty())
		payload.insert(QStringLiteral("text"), content);

	QJsonObject errorObject;
	if (!ok) {
		errorObject.insert(QStringLiteral("code"), errorCode.isEmpty() ? QStringLiteral("intent_error") : errorCode);
		errorObject.insert(QStringLiteral("message"), error.isEmpty() ? content : error);
		if (!errorDetails.isEmpty())
			errorObject.insert(QStringLiteral("details"), errorDetails);
	}

	const auto envelope = [&]() {
		QJsonObject object{
			{ QStringLiteral("ok"), ok },
			{ QStringLiteral("data"), payload },
			{ QStringLiteral("error"), errorObject.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(errorObject) }
		};
		if (!display.isEmpty())
			object.insert(QStringLiteral("display"), display);
		return object;
	};

	QJsonObject result = envelope();
	if (maxChars <= 0)
		return result;

	QByteArray bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
	if (bytes.size() <= maxChars)
		return result;

	bool truncated = false;
	const QJsonValue truncatedData = truncateJson(payload, qMax(64, maxChars - 128), &truncated);
	if (truncatedData.isObject())
		payload = truncatedData.toObject();
	result = envelope();
	bytes = QJsonDocument(result).toJson(QJsonDocument::Compact);
	if (bytes.size() <= maxChars)
		return result;

	// 最后的兜底仍然是结构化对象，不返回半个 JSON 字符串。
	const QByteArray full = QJsonDocument(envelope()).toJson(QJsonDocument::Compact);
	payload = QJsonObject{
		{ QStringLiteral("truncated"), true },
		{ QStringLiteral("originalBytes"), full.size() },
		{ QStringLiteral("preview"), QString::fromUtf8(full.left(qMax(0, maxChars / 2))) }
	};
	return envelope();
}
} // namespace UlinCore
