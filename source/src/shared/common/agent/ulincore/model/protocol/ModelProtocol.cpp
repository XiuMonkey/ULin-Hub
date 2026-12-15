#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/intent/Intent.h"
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

static QJsonObject constraintsSchema()
{
	const QJsonObject operand{
		{ QStringLiteral("description"), QStringLiteral(
			"A permitted JSON literal or a single $ref object, e.g. {\"$ref\":\"steps.readIndex.content\"}. "
			"Use inputs, available constants, earlier variables or earlier results.") }
	};
	const QJsonObject when{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("description"), QStringLiteral("One comparison evaluated before this action runs.") },
		{ QStringLiteral("properties"), QJsonObject{
			{ QStringLiteral("left"), operand },
			{ QStringLiteral("op"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("enum"), kConstraintOperators },
				{ QStringLiteral("description"), QStringLiteral(
					"== and != compare JSON values. contains checks substring or array membership. "
					"Ordering comparisons require numbers on both sides.") }
			} },
			{ QStringLiteral("right"), operand }
		} },
		{ QStringLiteral("required"), QJsonArray{ QStringLiteral("left"), QStringLiteral("op"), QStringLiteral("right") } },
		{ QStringLiteral("additionalProperties"), false }
	};
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("array") },
		{ QStringLiteral("description"), QStringLiteral(
			"Generation work calls only. Omit for unconditional actions and filler calls. "
			"Put prerequisites on the action they govern, even if satisfied now. "
			"All must hold before execution. A false condition stops replay.") },
		{ QStringLiteral("items"), QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("properties"), QJsonObject{
				{ QStringLiteral("when"), when },
				{ QStringLiteral("because"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("string") },
					{ QStringLiteral("description"), QStringLiteral(
						"Optional reason shown if this condition fails. Include only when the reason needs explanation.") }
				} }
			} },
			{ QStringLiteral("required"), QJsonArray{ QStringLiteral("when") } },
			{ QStringLiteral("additionalProperties"), false }
		} }
	};
}

QJsonObject metadataSchema(bool full, bool allowConstraints)
{
	if (!full) {
		// Chat 普通工具只需要调用身份和标签；Intent/defConst/defVar authoring 走 intent。
		return QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"),
				QStringLiteral("Optional metadata for this call: caller, tags. "
					"Intent authoring (Intent, defConst, defVar) goes through the unified intent tool.") },
			{ QStringLiteral("properties"), QJsonObject{
				{ QStringLiteral("caller"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("string") },
					{ QStringLiteral("enum"), QJsonArray{ QStringLiteral("agent") } }
				} },
				{ QStringLiteral("tags"), QJsonObject{
					{ QStringLiteral("type"), QStringLiteral("array") },
					{ QStringLiteral("items"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} }
				} }
			} },
			{ QStringLiteral("additionalProperties"), true }
		};
	}

	QJsonObject schema{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("description"),
			QStringLiteral("Optional ULin protocol metadata: tags, caller, Intent, defConst, defVar. "
				"Only generation work calls may add direct constraints.") },
		{ QStringLiteral("properties"), QJsonObject{
			{ QStringLiteral("caller"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("enum"), QJsonArray{ QStringLiteral("user"), QStringLiteral("agent"), QStringLiteral("chain"), QStringLiteral("filler") } },
				{ QStringLiteral("description"), QStringLiteral("Caller identity; normally injected/validated by the Kernel.") }
			} },
			{ QStringLiteral("tags"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("array") },
				{ QStringLiteral("items"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
				{ QStringLiteral("description"), QStringLiteral("Execution/generation tags; withSkill requires asPrompt; rawGen requires agentDependent and conflicts with execution/definition tags; genSkill requires a skill.") }
			} },
			{ QStringLiteral("Intent"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("description"), QStringLiteral(
					"Complete Intent definition. For conditional steps, put an array in chain.steps[].metadata.constraints. "
					"Each item requires one when object {left,op,right} and may include a because string. "
					"All conditions must pass before executing the step.") },
				{ QStringLiteral("properties"), QJsonObject{
					{ QStringLiteral("executor"), QJsonObject{
						{ QStringLiteral("type"), QStringLiteral("string") },
						{ QStringLiteral("enum"), QJsonArray{
							QStringLiteral("builtin.read_file"), QStringLiteral("builtin.list_dir"),
							QStringLiteral("builtin.write_file"), QStringLiteral("builtin.search_text"),
							QStringLiteral("builtin.output"), QStringLiteral("builtin.js"),
							QStringLiteral("builtin.terminal"), QStringLiteral("builtin.web_search"),
							QStringLiteral("builtin.ask")
						} },
						{ QStringLiteral("description"), QStringLiteral("Native executor ID.") }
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
	if (allowConstraints) {
		auto properties = schema.value(QStringLiteral("properties")).toObject();
		properties.insert(QStringLiteral("constraints"), constraintsSchema());
		schema.insert(QStringLiteral("properties"), properties);
	}
	return schema;
}

QJsonArray encodeToolSchemas(const QJsonArray& tools, bool fullMetadata)
{
	QJsonArray out;
	for (const QJsonValue& value : tools) {
		QJsonObject tool = value.toObject();
		QJsonObject function = tool.value(QStringLiteral("function")).toObject();
		const QString rawName = function.value(QStringLiteral("name")).toString();
		if (!rawName.isEmpty())
			function.insert(QStringLiteral("name"), wireName(rawName));
		QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
		QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
		if (!properties.contains(QStringLiteral("stepId"))) {
			properties.insert(QStringLiteral("stepId"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("description"), QStringLiteral("Optional unique step name for later $ref steps.<stepId> references.") }
			});
		}
		if (!properties.contains(QString::fromLatin1(kMetadataKey))) {
			const bool full = fullMetadata || rawName == QStringLiteral("intent");
			// Chat 的 intent 工具能编写完整定义，但调用本身不接受 constraints。
			properties.insert(QString::fromLatin1(kMetadataKey), metadataSchema(full, fullMetadata));
		}
		parameters.insert(QStringLiteral("properties"), properties);
		function.insert(QStringLiteral("parameters"), parameters);
		tool.insert(QStringLiteral("function"), function);
		out.append(tool);
	}
	return out;
}

QJsonObject encodeToolArguments(const IntentCall& call)
{
	QJsonObject out = call.arguments;
	QJsonObject metadata = call.metadata;
	if (!call.stepId.isEmpty()) {
		// 旧历史可能同时带有同名业务参数和步骤标识，回传时保留二者。
		if (out.contains(QStringLiteral("stepId")))
			metadata.insert(QStringLiteral("stepId"), call.stepId);
		else
			out.insert(QStringLiteral("stepId"), call.stepId);
	}
	if (!metadata.isEmpty())
		out.insert(QString::fromLatin1(kMetadataKey), metadata);
	return out;
}

bool decodeToolArguments(IntentCall& call, const QJsonArray& tools, QString* error)
{
	const auto raw = call.arguments.take(QString::fromLatin1(kMetadataKey));
	if (!raw.isUndefined() && !raw.isObject()) {
		if (error)
			*error = QStringLiteral("__ulincore_meta must be an object");
		return false;
	}
	const QJsonObject metadata = raw.toObject();
	if (!metadata.isEmpty())
		call.metadata = metadata;

	const QString key = QStringLiteral("stepId");
	if (call.arguments.contains(key)) {
		for (const QJsonValue& tool : tools) {
			const QJsonObject function = tool.toObject().value(QStringLiteral("function")).toObject();
			if (function.value(QStringLiteral("name")).toString() != call.name)
				continue;
			const QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
			if (parameters.value(QStringLiteral("properties")).toObject().contains(key))
				return call.readStepId(QJsonValue::Undefined, error);
			break;
		}
	}
	return call.readStepId(call.arguments.take(key), error);
}
} // namespace UlinCore::Protocol
