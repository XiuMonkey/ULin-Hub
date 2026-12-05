#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/prompt/PromptContract.h"

#include <QByteArray>

namespace UlinCore::Protocol
{
QString wireName(const QString& intentName)
{
	// 合法且不会和编码前缀混淆的名字原样保留，模型更容易选择工具。
	bool needsEscape = intentName.startsWith(QStringLiteral("intent_"));
	if (!needsEscape) {
		for (const QChar ch : intentName) {
			const ushort u = ch.unicode();
			const bool ok = (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z')
				|| (u >= '0' && u <= '9') || u == '_' || u == '-';
			if (!ok) {
				needsEscape = true;
				break;
			}
		}
	}
	if (!needsEscape)
		return intentName;

	return QStringLiteral("intent_")
		+ QString::fromLatin1(intentName.toUtf8().toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

QString intentNameFromWire(const QString& wire)
{
	if (!wire.startsWith(QStringLiteral("intent_")))
		return wire;
	const QByteArray bytes = QByteArray::fromBase64(wire.mid(7).toLatin1(), QByteArray::Base64UrlEncoding);
	return bytes.isEmpty() ? wire : QString::fromUtf8(bytes);
}

QJsonObject metadataSchema(bool full)
{
	if (!full) {
		// Chat 普通工具只需要调用身份和标签；Intent/defConst/defVar authoring 走 intent。
		return QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"),
				QStringLiteral("Optional metadata for this call: caller, stepId, tags. "
					"Intent authoring (Intent, defConst, defVar) goes through the unified intent tool.") },
			{ QStringLiteral("properties"), QJsonObject{
				{ QStringLiteral("caller"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("string") },
					{ QStringLiteral("enum"), QJsonArray{ QStringLiteral("agent") } }
				} },
				{ QStringLiteral("stepId"), QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } } },
				{ QStringLiteral("tags"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("array") },
					{ QStringLiteral("items"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} }
				} }
			} },
			{ QStringLiteral("additionalProperties"), true }
		};
	}

	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("description"),
			QStringLiteral("Optional ULin protocol metadata: tags, caller, Intent, defConst, defVar.") },
		{ QStringLiteral("properties"), QJsonObject{
			{ QStringLiteral("caller"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("enum"), QJsonArray{ QStringLiteral("user"), QStringLiteral("agent"), QStringLiteral("chain"), QStringLiteral("filler") } },
				{ QStringLiteral("description"), QStringLiteral("Caller identity; normally injected/validated by the Kernel.") }
			} },
			{ QStringLiteral("stepId"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("description"), QStringLiteral("Stable agent-chosen step id for traceability and $ref steps.<id>.") }
			} },
			{ QStringLiteral("tags"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("array") },
				{ QStringLiteral("items"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
				{ QStringLiteral("description"), QStringLiteral("Execution/generation tags; withSkill requires asPrompt; rawGen requires agentDependent and conflicts with execution/definition tags; genSkill requires a skill.") }
			} },
			{ QStringLiteral("Intent"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("description"), QStringLiteral("Complete Intent definition. Native executor IDs include builtin.js; a reusable JS script can be stored as a parameter default.") },
				{ QStringLiteral("properties"), QJsonObject{
					{ QStringLiteral("executor"), QJsonObject{
						{ QStringLiteral("type"), QStringLiteral("string") },
						{ QStringLiteral("enum"), QJsonArray{
							QStringLiteral("builtin.read_file"), QStringLiteral("builtin.list_dir"),
							QStringLiteral("builtin.write_file"), QStringLiteral("builtin.search_text"),
							QStringLiteral("builtin.output"), QStringLiteral("builtin.js"),
							QStringLiteral("builtin.terminal")
						} },
						{ QStringLiteral("description"), QStringLiteral("Native executor ID. Use builtin.js for pure in-memory computation/transformation; it has no filesystem, process, or network APIs.") }
					} }
				} }
			} },
			{ QStringLiteral("defConst"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("array") },
				{ QStringLiteral("items"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("object") },
					{ QStringLiteral("properties"), QJsonObject{
						{ QStringLiteral("name"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
						{ QStringLiteral("value"), QJsonObject{} },
						{ QStringLiteral("description"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
						{ QStringLiteral("forceConst"), QJsonObject{
							{ QStringLiteral("type"), QStringLiteral("boolean") },
							{ QStringLiteral("description"), QStringLiteral("Set true only when this independent constant is fixed and must not vary with an input of the same name/value.") }
						} }
					} },
					{ QStringLiteral("required"), QJsonArray{ QStringLiteral("name"), QStringLiteral("value") } },
					{ QStringLiteral("additionalProperties"), true }
				} }
			} },
			{ QStringLiteral("defVar"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("array") },
				{ QStringLiteral("items"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("object") },
					{ QStringLiteral("properties"), QJsonObject{
						{ QStringLiteral("name"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
						{ QStringLiteral("type"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
						{ QStringLiteral("description"), QJsonObject{} },
						{ QStringLiteral("value"), QJsonObject{
							{ QStringLiteral("description"), QStringLiteral("Current-call sample or filler value; stripped from saved Intent definitions.") }
						} },
						{ QStringLiteral("source"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("object") }} }
					} },
					{ QStringLiteral("required"), QJsonArray{ QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("description") } },
					{ QStringLiteral("additionalProperties"), true }
				} }
			} }
		} },
		{ QStringLiteral("additionalProperties"), true }
	};
}

QJsonArray encodeToolSchemas(const QJsonArray& tools, bool fullMetadata)
{
	// 每个工具都补一个 metadata 字段，承载 tags 与内联 Intent 定义。
	QJsonArray out;
	for (const QJsonValue& value : tools) {
		QJsonObject tool = value.toObject();
		QJsonObject function = tool.value(QStringLiteral("function")).toObject();
		const QString rawName = function.value(QStringLiteral("name")).toString();
		if (!rawName.isEmpty())
			function.insert(QStringLiteral("name"), wireName(rawName));
		QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
		QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
		if (!properties.contains(QString::fromLatin1(kMetadataKey))) {
			const bool full = fullMetadata || rawName == QStringLiteral("intent");
			properties.insert(QString::fromLatin1(kMetadataKey), metadataSchema(full));
			parameters.insert(QStringLiteral("properties"), properties);
			function.insert(QStringLiteral("parameters"), parameters);
			tool.insert(QStringLiteral("function"), function);
		}
		out.append(tool);
	}
	return out;
}

QJsonObject encodeToolArguments(const QJsonObject& arguments, const QJsonObject& metadata)
{
	if (metadata.isEmpty())
		return arguments;
	QJsonObject out = arguments;
	out.insert(QString::fromLatin1(kMetadataKey), metadata);
	return out;
}

QJsonObject decodeToolArguments(const QJsonObject& arguments, QJsonObject* metadata)
{
	QJsonObject out = arguments;
	const QString key = QString::fromLatin1(kMetadataKey);
	const QJsonValue value = out.value(key);
	if (metadata)
		*metadata = value.isObject() ? value.toObject() : QJsonObject();
	out.remove(key);
	return out;
}
} // namespace UlinCore::Protocol
