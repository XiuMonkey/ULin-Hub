#pragma once

// 自研 Agent 内核的基础数据类型。
//
// 这里刻意不依赖 DSH 的 wire 格式：dsh/ 适配层负责把 DSH 的 session/event 翻译成
// Message / IntentCall / IntentResult，内核只认这些类型。这样换模型、换传输、做单测时，
// 内核本身不用改。

#include <QJsonObject>
#include <QList>
#include <QMetaType>
#include <QString>

namespace UlinCore
{
enum class Role
{
	System,
	User,
	Assistant,
	IntentResponse
};

QString roleName(Role role);
Role roleFromName(const QString& name);

struct IntentCall
{
	QString id;
	QString name;
	QJsonObject arguments;
	QJsonObject metadata;   // tags / Intent；由 ULin 自有工具协议携带
	QString stepId;         // 生成链的步骤名；id 用于配对模型工具回包

	// 兼容旧调用与历史中的 metadata.stepId。
	bool readStepId(const QJsonValue& value, QString* error);

	QJsonObject toJson() const;
	static IntentCall fromJson(const QJsonObject& json);
};

struct Message
{
	Role role = Role::User;
	QString text;
	QString thinking;
	QList<IntentCall> intentCalls;   // Assistant 消息里的 Intent 履行请求
	QString intentCallId;          // Tool 消息对应哪次调用
	QString intentName;
	bool isError = false;
	qint64 createdAt = 0;

	QJsonObject toJson() const;
	static Message fromJson(const QJsonObject& json);

	static Message user(const QString& text);
	static Message assistant(const QString& text, const QString& thinking = QString());
	static Message intentResult(const QString& callId, const QString& name, const QString& text, bool isError);
};

struct Usage
{
	int promptTokens = 0;
	int completionTokens = 0;

	int totalTokens() const { return promptTokens + completionTokens; }
	void add(const Usage& other);
	QJsonObject toJson() const;
	static Usage fromJson(const QJsonObject& json);
};

struct ExecuteResult
{
	bool ok = false;
	QString content;
	QJsonObject data;
	QString error;
	QString kind = QStringLiteral("text"); // text / file / search / list / write / output / error

	static ExecuteResult success(const QString& content, const QJsonObject& data = {},
		const QString& kind = QStringLiteral("text"));
	static ExecuteResult failure(const QString& error);
};

struct IntentResult
{
	bool ok = false;
	QString content;
	QJsonObject data;
	QString error;
	QString errorCode = QStringLiteral("intent_error");
	QJsonObject errorDetails;
	QString display;   // 人类可读展示；空时 UI 回退到 content
	QString kind = QStringLiteral("text");

	static IntentResult success(const QString& content, const QJsonObject& data = {},
		const QString& kind = QStringLiteral("text"));
	static IntentResult failure(const QString& error);

	// 给模型/值池使用的结构化结果：{ ok, data, error }。
	// data 为空时把 content 放进 data.text，避免文本结果丢失。
	QJsonObject toJson() const;
	QJsonObject toJson(int maxChars) const;
};

struct TurnResult
{
	bool ok = false;
	bool cancelled = false;
	QString error;
	QString finalText;
	int steps = 0;
	Usage usage;
};
} // namespace UlinCore

Q_DECLARE_METATYPE(UlinCore::IntentCall)
Q_DECLARE_METATYPE(UlinCore::Message)
Q_DECLARE_METATYPE(UlinCore::Usage)
Q_DECLARE_METATYPE(UlinCore::IntentResult)
Q_DECLARE_METATYPE(UlinCore::TurnResult)
