#include "common/agent/ulincore/intent/resolve/FulfilmentParser.h"

#include <QChar>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>

namespace UlinCore
{
namespace
{
bool isSpace(QChar c)
{
	return c.isSpace();
}

int findMatching(const QString& text, int open)
{
	// 只按 {} 配对，字符串内部的括号不计数。
	if (open < 0 || open >= text.size() || text.at(open) != QLatin1Char('{'))
		return -1;
	int depth = 0;
	bool inString = false;
	bool escape = false;
	for (int i = open; i < text.size(); ++i) {
		const QChar c = text.at(i);
		if (inString) {
			if (escape)
				escape = false;
			else if (c == QLatin1Char('\\'))
				escape = true;
			else if (c == QLatin1Char('"'))
				inString = false;
			continue;
		}
		if (c == QLatin1Char('"')) {
			inString = true;
			continue;
		}
		if (c == QLatin1Char('{'))
			++depth;
		else if (c == QLatin1Char('}')) {
			--depth;
			if (depth == 0)
				return i;
		}
	}
	return -1;
}

// 元数据值里允许出现 JSON object/array（Intent、tags）；按括号配对切出原文。
int findMatchingValue(const QString& text, int open)
{
	if (open < 0 || open >= text.size())
		return -1;
	const QChar opener = text.at(open);
	if (opener != QLatin1Char('{') && opener != QLatin1Char('['))
		return -1;
	const QChar closer = (opener == QLatin1Char('{')) ? QLatin1Char('}') : QLatin1Char(']');
	int depth = 0;
	bool inString = false;
	bool escape = false;
	for (int i = open; i < text.size(); ++i) {
		const QChar c = text.at(i);
		if (inString) {
			if (escape)
				escape = false;
			else if (c == QLatin1Char('\\'))
				escape = true;
			else if (c == QLatin1Char('"'))
				inString = false;
			continue;
		}
		if (c == QLatin1Char('"')) {
			inString = true;
			continue;
		}
		if (c == opener)
			++depth;
		else if (c == closer) {
			--depth;
			if (depth == 0)
				return i;
		}
	}
	return -1;
}

QString unquote(const QString& token)
{
	const QString trimmed = token.trimmed();
	if (trimmed.size() < 2 || !trimmed.startsWith(QLatin1Char('"')) || !trimmed.endsWith(QLatin1Char('"')))
		return trimmed;

	// 手工去引号并处理常见转义；协议里的字符串不需要完整 JSON 解码器。
	QString result = trimmed.mid(1, trimmed.size() - 2);
	result.replace(QStringLiteral("\\\""), QStringLiteral("\""));
	result.replace(QStringLiteral("\\\\"), QStringLiteral("\\"));
	result.replace(QStringLiteral("\\n"), QStringLiteral("\n"));
	result.replace(QStringLiteral("\\t"), QStringLiteral("\t"));
	return result;
}

QJsonValue parseScalar(const QString& token)
{
	const QString trimmed = token.trimmed();
	if (trimmed.startsWith(QLatin1Char('"')) && trimmed.endsWith(QLatin1Char('"')))
		return QJsonValue(unquote(trimmed));
	if (trimmed.compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0)
		return QJsonValue(true);
	if (trimmed.compare(QStringLiteral("false"), Qt::CaseInsensitive) == 0)
		return QJsonValue(false);
	if (trimmed.compare(QStringLiteral("null"), Qt::CaseInsensitive) == 0)
		return QJsonValue(QJsonValue::Null);

	bool ok = false;
	const double number = trimmed.toDouble(&ok);
	if (ok && !trimmed.isEmpty())
		return QJsonValue(number);
	return QJsonValue(trimmed);
}

bool parseKeyValueBody(const QString& body, bool colon, QJsonObject* out, QString* error)
{
	// 解析 key: value 形式的参数体；值是 JSON 对象/数组时整体切出再解析。
	int i = 0;
	const int n = body.size();
	while (i < n) {
		while (i < n && (isSpace(body.at(i)) || body.at(i) == QLatin1Char(',')))
			++i;
		if (i >= n)
			break;

		QString key;
		if (body.at(i) == QLatin1Char('"')) {
			int end = i + 1;
			bool escape = false;
			for (; end < n; ++end) {
				if (escape)
					escape = false;
				else if (body.at(end) == QLatin1Char('\\'))
					escape = true;
				else if (body.at(end) == QLatin1Char('"'))
					break;
			}
			if (end >= n) {
				if (error)
					*error = QStringLiteral("unterminated key string");
				return false;
			}
			key = unquote(body.mid(i, end - i + 1));
			i = end + 1;
		} else {
			const int start = i;
			const QChar delimiter = colon ? QLatin1Char(':') : QLatin1Char('=');
			while (i < n && body.at(i) != delimiter && !isSpace(body.at(i)))
				++i;
			key = body.mid(start, i - start).trimmed();
		}

		while (i < n && isSpace(body.at(i)))
			++i;
		const QChar delimiter = colon ? QLatin1Char(':') : QLatin1Char('=');
		if (i >= n || body.at(i) != delimiter) {
			if (error)
				*error = QStringLiteral("expected '%1' after key %2").arg(delimiter).arg(key);
			return false;
		}
		++i;
		while (i < n && isSpace(body.at(i)))
			++i;

		// tags:["asPrompt"] / Intent:{...}：值本身是结构化 JSON。
		if (i < n && (body.at(i) == QLatin1Char('{') || body.at(i) == QLatin1Char('['))) {
			const int close = findMatchingValue(body, i);
			if (close < 0) {
				if (error)
					*error = QStringLiteral("unterminated structured value for %1").arg(key);
				return false;
			}
			QJsonParseError parseError;
			const QJsonDocument doc = QJsonDocument::fromJson(body.mid(i, close - i + 1).toUtf8(), &parseError);
			if (parseError.error != QJsonParseError::NoError) {
				if (error)
					*error = QStringLiteral("invalid JSON for %1: %2").arg(key, parseError.errorString());
				return false;
			}
			out->insert(key, doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()));
			i = close + 1;
			while (i < n && isSpace(body.at(i)))
				++i;
			if (i < n && body.at(i) == QLatin1Char(','))
				++i;
			continue;
		}

		QString value;
		if (i < n && body.at(i) == QLatin1Char('"')) {
			const int start = i;
			++i;
			bool escape = false;
			while (i < n) {
				if (escape)
					escape = false;
				else if (body.at(i) == QLatin1Char('\\'))
					escape = true;
				else if (body.at(i) == QLatin1Char('"')) {
					++i;
					break;
				}
				++i;
			}
			value = body.mid(start, i - start);
		} else {
			const int start = i;
			while (i < n && body.at(i) != QLatin1Char(','))
				++i;
			value = body.mid(start, i - start).trimmed();
		}

		if (key.isEmpty()) {
			if (error)
				*error = QStringLiteral("empty key");
			return false;
		}
		out->insert(key, parseScalar(value));

		while (i < n && isSpace(body.at(i)))
			++i;
		if (i < n && body.at(i) == QLatin1Char(','))
			++i;
	}
	return true;
}

// 协议里的 tags / Intent 字段大小写不敏感。
QJsonValue valueIgnoreCase(const QJsonObject& object, const QString& key)
{
	for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
		if (it.key().compare(key, Qt::CaseInsensitive) == 0)
			return it.value();
	}
	return QJsonValue(QJsonValue::Undefined);
}

bool boolValue(const QJsonObject& object, const QString& key, bool* has, bool* value)
{
	const QJsonValue json = valueIgnoreCase(object, key);
	if (json.isUndefined())
		return false;
	if (has)
		*has = true;
	if (json.isBool())
		*value = json.toBool();
	else
		*value = json.toString().compare(QStringLiteral("true"), Qt::CaseInsensitive) == 0;
	return true;
}
} // namespace

IntentFulfilmentRequest IntentFulfilmentParser::parse(const QString& rawText)
{
	// 只解析 `/it` 开头的极简履行语法，其余文本原样当提示词。
	IntentFulfilmentRequest fulfilment;
	fulfilment.rawText = rawText;

	const QString text = rawText.trimmed();
	if (!text.startsWith(QStringLiteral("/it"))) {
		fulfilment.kind = FulfilmentKind::Prompt;
		fulfilment.promptText = rawText;
		return fulfilment;
	}

	const QChar next = text.size() > 3 ? text.at(3) : QChar();
	// `/it` 后必须跟空白、`{` 或 `->`，否则当作普通提示词处理。
	if (text.size() > 3 && !next.isSpace() && next != QLatin1Char('{') && next != QLatin1Char('-')) {
		fulfilment.kind = FulfilmentKind::Prompt;
		fulfilment.promptText = rawText;
		return fulfilment;
	}

	QString rest = text.mid(3).trimmed();
	if (rest.isEmpty()) {
		fulfilment.kind = FulfilmentKind::Prompt;
		fulfilment.promptText = rest;
		return fulfilment;
	}

	int pos = 0;
	while (pos < rest.size() && isSpace(rest.at(pos)))
		++pos;
	const int nameStart = pos;
	while (pos < rest.size()) {
		const QChar c = rest.at(pos);
		if (isSpace(c) || c == QLatin1Char('{'))
			break;
		if (c == QLatin1Char('-') && pos + 1 < rest.size() && rest.at(pos + 1) == QLatin1Char('>'))
			break;
		++pos;
	}
	fulfilment.intentName = rest.mid(nameStart, pos - nameStart).trimmed();
	if (fulfilment.intentName.isEmpty()) {
		fulfilment.kind = FulfilmentKind::Prompt;
		fulfilment.promptText = rest;
		return fulfilment;
	}

	// 原始剩余文本，作为未知 intent 的 prompt fallback。
	const QString originalRest = rest;
	while (pos < rest.size() && isSpace(rest.at(pos)))
		++pos;

	if (pos < rest.size() && rest.at(pos) == QLatin1Char('{')) {
		const int close = findMatching(rest, pos);
		if (close < 0) {
			fulfilment.kind = FulfilmentKind::Error;
			fulfilment.error = QStringLiteral("unterminated argument block");
			return fulfilment;
		}
		const QString body = rest.mid(pos + 1, close - pos - 1);
		QString error;
		if (!parseKeyValueBody(body, true, &fulfilment.args, &error)) {
			fulfilment.kind = FulfilmentKind::Error;
			fulfilment.error = error;
			return fulfilment;
		}
		pos = close + 1;
	}

	while (pos < rest.size() && isSpace(rest.at(pos)))
		++pos;

	if (pos + 1 < rest.size() && rest.at(pos) == QLatin1Char('-') && rest.at(pos + 1) == QLatin1Char('>')) {
		pos += 2;
		while (pos < rest.size() && isSpace(rest.at(pos)))
			++pos;
		if (pos >= rest.size() || rest.at(pos) != QLatin1Char('{')) {
			fulfilment.kind = FulfilmentKind::Error;
			fulfilment.error = QStringLiteral("expected '{' after '->'");
			return fulfilment;
		}
		const int close = findMatching(rest, pos);
		if (close < 0) {
			fulfilment.kind = FulfilmentKind::Error;
			fulfilment.error = QStringLiteral("unterminated metadata block");
			return fulfilment;
		}
		QJsonObject metadata;
		QString error;
		if (!parseKeyValueBody(rest.mid(pos + 1, close - pos - 1), true, &metadata, &error)) {
			fulfilment.kind = FulfilmentKind::Error;
			fulfilment.error = error;
			return fulfilment;
		}
		pos = close + 1;

		fulfilment.rawMetadata = metadata;

		const QJsonValue prompt = metadata.value(QStringLiteral("prompt"));
		if (prompt.isString() || prompt.isArray() || prompt.isObject()) {
			fulfilment.promptOverride = prompt;
			fulfilment.hasPromptOverride = true;
		}
		const QJsonValue skill = metadata.value(QStringLiteral("skill"));
		if (skill.isString() || skill.isArray() || skill.isObject()) {
			fulfilment.skillOverride = skill;
			fulfilment.hasSkillOverride = true;
		}
		const QJsonValue callerValue = valueIgnoreCase(metadata, QStringLiteral("caller"));
		if (!callerValue.isUndefined()) {
			if (!callerValue.isString()) {
				fulfilment.kind = FulfilmentKind::Error;
				fulfilment.error = QStringLiteral("caller must be a string");
				return fulfilment;
			}
			fulfilment.caller = callerValue.toString().trimmed();
			fulfilment.hasCaller = true;
		}

		const QJsonValue generationModeValue = valueIgnoreCase(metadata, QStringLiteral("generationMode"));
		if (!generationModeValue.isUndefined()) {
			if (generationModeValue.isObject()) {
				fulfilment.generationRules = generationModeValue.toObject();
				fulfilment.hasGenerationMode = true;
			} else if (generationModeValue.isString()) {
				fulfilment.generationMode = generationModeValue.toString().trimmed();
				fulfilment.hasGenerationMode = true;
			} else {
				fulfilment.kind = FulfilmentKind::Error;
				fulfilment.error = QStringLiteral("generationMode must be a string or rule object");
				return fulfilment;
			}
		}

		const QJsonValue tagsValue = valueIgnoreCase(metadata, QStringLiteral("tags"));
		if (tagsValue.isArray()) {
			for (const QJsonValue& tag : tagsValue.toArray()) {
				if (tag.isString() && !tag.toString().trimmed().isEmpty())
					fulfilment.tags.append(tag.toString().trimmed());
			}
		}

		const QJsonValue definition = valueIgnoreCase(metadata, QStringLiteral("Intent"));
		if (definition.isObject()) {
			fulfilment.definition = Intent::fromJson(definition.toObject());
			fulfilment.hasDefinition = true;
		}

	}

	// 参数/元数据之后剩下的部分不再当作命令参数；有内容就作为 fallback 提示词。
	const QString tail = rest.mid(pos).trimmed();
	fulfilment.promptText = tail.isEmpty() ? originalRest : tail;
	fulfilment.kind = FulfilmentKind::Intent;
	return fulfilment;
}
} // namespace UlinCore
