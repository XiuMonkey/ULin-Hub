#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/prompt/PromptContract.h"

#include <QByteArray>
#include <QStringList>
#include <QVector>

#include <algorithm>

namespace UlinCore::Protocol
{
using Intuition::SimplifiedSchemaShape;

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
		{ QStringLiteral("description"), QStringLiteral("A permitted JSON literal or a single $ref object.") }
	};
	const QJsonObject when{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("description"), QStringLiteral(
			"Compare before execution. Both sides may reference inputs, available constants, earlier variables "
			"or earlier results, e.g. {\"$ref\":\"steps.readIndex.content\"}.") },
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
			"Generation work calls only. Omit for unconditional actions. "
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
		// Chat 普通工具只需要标签；caller 由入口确定，Intent/defConst/defVar authoring 走 intent。
		return QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"),
				QStringLiteral("Optional tags. Author definitions via intent.") },
			{ QStringLiteral("properties"), QJsonObject{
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
			allowConstraints
				? QStringLiteral("Optional. During generation both dedicated tools and intent accept defConst, defVar and constraints.")
				: QStringLiteral("Optional. Chat conditions belong only in Intent definitions.") },
		{ QStringLiteral("properties"), QJsonObject{
			{ QStringLiteral("tags"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("array") },
				{ QStringLiteral("items"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} },
				{ QStringLiteral("description"), QStringLiteral("Execution/generation tags; withSkill requires asPrompt; rawGen requires agentDependent and conflicts with execution/definition tags; genSkill requires a skill.") }
			} },
			{ QStringLiteral("Intent"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("description"), QStringLiteral(
					"Complete Intent definition. Put conditions in the step's metadata.constraints array. "
					"Each item requires one when object {left,op,right} and may include a because string. "
					"All conditions must pass before executing the step. A conditional step may set a top-level "
					"integer onFalse branch index to jump to that branch's first step; never put onFalse inside metadata.") },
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
							{ QStringLiteral("description"), QStringLiteral("Current sample only. Removed on save.") }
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

namespace
{
struct GenerationMetadata
{
	QJsonObject toolSchema;
	QString rules;
};

// 只处理 Schema 节点上的说明。properties 中名为 description 的业务字段必须保留。
QJsonObject collectMetadataRules(QJsonObject node, const QString& path, QStringList& rules)
{
	if (node.value("description").isString()) {
		const auto description = node.take("description").toString();
		rules.append(path.isEmpty() ? description : path + QStringLiteral(": ") + description);
		if (path.isEmpty())
			node.insert("description", QStringLiteral("Optional. See <metadata_rules> in the system prompt."));
		else if (path == "constraints")
			node.insert("description", QStringLiteral("Put prerequisites on the dependent call, even if satisfied now. All must pass."));
		else if (path == "constraints[].because")
			node.insert("description", QStringLiteral("Explain only non-obvious reasons."));
		else if (path == "constraints[].when.op" || path == "defConst[].forceConst" || path == "defVar[].value")
			node.insert("description", description);
	}
	if (node.value("properties").isObject()) {
		auto properties = node.value("properties").toObject();
		for (auto it = properties.begin(); it != properties.end(); ++it) {
			const auto child = path.isEmpty() ? it.key() : path + '.' + it.key();
			it.value() = collectMetadataRules(it.value().toObject(), child, rules);
		}
		node.insert("properties", properties);
	}
	if (node.value("items").isObject())
		node.insert("items", collectMetadataRules(node.value("items").toObject(), path + "[]", rules));
	return node;
}

const GenerationMetadata& generationMetadata()
{
	static const GenerationMetadata metadata = [] {
		QStringList rules;
		auto schema = collectMetadataRules(metadataSchema(true, true), {}, rules);
		// 各元数据项的短提示留在工具 Schema 中，完整说明仍在 <metadata_rules>。
		// 这样“逐项完整/简版”有可观察的差异，也可按项单独暴露。
		QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
		const auto addShortHint = [&](const QString& key, const QString& hint) {
			QJsonObject property = properties.value(key).toObject();
			if (!property.contains(QStringLiteral("description")))
				property.insert(QStringLiteral("description"), hint);
			properties.insert(key, property);
		};
		addShortHint(QStringLiteral("Intent"),
			QStringLiteral("Optional inline Intent definition for authoring."));
		addShortHint(QStringLiteral("defConst"),
			QStringLiteral("Optional constant declarations."));
		addShortHint(QStringLiteral("defVar"),
			QStringLiteral("Optional variable declarations with a source or sample value."));
		schema.insert(QStringLiteral("properties"), properties);
		return GenerationMetadata{schema, QStringLiteral("\n<metadata_rules>\nShared __ulincore_meta rules for generation tools.\n")
			+ rules.join('\n') + QStringLiteral("\n</metadata_rules>\n")};
	}();
	return metadata;
}

// 从同一份完整公共元数据派生简版：只去掉 Schema 节点的 description，
// 保留字段名、类型、required、enum、additionalProperties 等结构约束。
QJsonObject stripSchemaDescriptions(QJsonObject node)
{
	node.remove(QStringLiteral("description"));
	if (node.value(QStringLiteral("properties")).isObject()) {
		QJsonObject properties = node.value(QStringLiteral("properties")).toObject();
		for (auto it = properties.begin(); it != properties.end(); ++it) {
			if (it.value().isObject())
				it.value() = stripSchemaDescriptions(it.value().toObject());
		}
		node.insert(QStringLiteral("properties"), properties);
	}
	if (node.value(QStringLiteral("items")).isObject())
		node.insert(QStringLiteral("items"), stripSchemaDescriptions(node.value(QStringLiteral("items")).toObject()));
	return node;
}

bool metadataIsDedicated(const QJsonObject& tool)
{
	const QJsonObject function = tool.value(QStringLiteral("function")).toObject();
	if (function.value(QStringLiteral("name")).toString().isEmpty())
		return true;
	return function.value(QStringLiteral("parameters")).toObject()
		.value(QStringLiteral("properties")).toObject().contains(QLatin1String(kMetadataKey));
}

QJsonObject simplifiedGenerationMetadataSchema(const QString& referenceWireName,
	SimplifiedSchemaShape shape)
{
	if (shape == SimplifiedSchemaShape::ReferenceOnly) {
		return QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"),
				QStringLiteral("Simplified __ulincore_meta metadata schema. See the complete "
					"definition on tool \"%1\" in this request.").arg(referenceWireName) }
		};
	}
	if (shape == SimplifiedSchemaShape::TopLevelKeys) {
		QJsonObject properties;
		const QJsonObject fullProperties = generationMetadata().toolSchema
			.value(QStringLiteral("properties")).toObject();
		for (auto it = fullProperties.begin(); it != fullProperties.end(); ++it)
			properties.insert(it.key(), QJsonObject());
		return QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("properties"), properties },
			{ QStringLiteral("description"),
				QStringLiteral("Simplified __ulincore_meta metadata schema (only the top-level "
					"field names are repeated). See the complete definition on tool "
					"\"%1\" in this request.").arg(referenceWireName) }
		};
	}
	static const QJsonObject skeleton = stripSchemaDescriptions(generationMetadata().toolSchema);
	QJsonObject result = skeleton;
	result.insert(QStringLiteral("description"), QStringLiteral(
		"Simplified __ulincore_meta schema (field descriptions omitted; fields and structural constraints remain). "
		"See the complete definition on tool \"%1\" in this request.").arg(referenceWireName));
	return result;
}

QString tagExposureHint(const QString& tag)
{
	if (tag == QStringLiteral("save"))
		return QStringLiteral("save = persist the definition for later reuse");
	if (tag == QStringLiteral("defineOnly"))
		return QStringLiteral("defineOnly = only define (with save), do not execute");
	if (tag == QStringLiteral("generateOnly"))
		return QStringLiteral("generateOnly = generate without executing");
	if (tag == QStringLiteral("genSkill"))
		return QStringLiteral("genSkill = the generated Intent must have a skill");
	if (tag == QStringLiteral("rawGen"))
		return QStringLiteral("rawGen = author with agentDependent; conflicts with execution/definition tags");
	if (tag == QStringLiteral("getDef"))
		return QStringLiteral("getDef = read a saved definition; must be the only tag");
	if (tag == QStringLiteral("asPrompt"))
		return QStringLiteral("asPrompt = treat prompt text as the result");
	if (tag == QStringLiteral("asSkill"))
		return QStringLiteral("asSkill = treat skill text as the result");
	if (tag == QStringLiteral("withSkill"))
		return QStringLiteral("withSkill = requires asPrompt");
	return {};
}

QJsonObject generationMetadataForMark(const Intuition::SchemaIntuitionMark& mark)
{
	static const QJsonObject fullSchema = generationMetadata().toolSchema;
	static const QJsonObject strippedSchema = stripSchemaDescriptions(fullSchema);
	const QJsonObject fullProperties = fullSchema.value(QStringLiteral("properties")).toObject();
	QJsonObject properties = strippedSchema.value(QStringLiteral("properties")).toObject();

	bool allExposed = true;
	for (const char* field : { "Intent", "defConst", "defVar", "constraints" }) {
		const QString key = QString::fromLatin1(field);
		const auto marked = mark.metadata.constFind(key);
		const bool exposed = marked == mark.metadata.constEnd() || marked->expose;
		if (!exposed) {
			allExposed = false;
			QJsonObject simplified = stripSchemaDescriptions(fullProperties.value(key).toObject());
			if (marked != mark.metadata.constEnd() && !marked->metadataReference.isEmpty()) {
				simplified.insert(QStringLiteral("description"), QStringLiteral(
					"Simplified %1 schema. See the complete definition on tool \"%2\" in this request.")
					.arg(key, marked->metadataReference));
			}
			properties.insert(key, simplified);
		} else {
			properties.insert(key, fullProperties.value(key));
		}
	}

	QStringList exposedTagHints;
	for (const QString& key : Intuition::schemaMetadataItemKeys()) {
		if (!key.startsWith(QStringLiteral("tags.")))
			continue;
		const QString tag = key.mid(5);
		const auto marked = mark.metadata.constFind(key);
		const bool exposed = marked == mark.metadata.constEnd() || marked->expose;
		if (!exposed)
			allExposed = false;
		else if (!tagExposureHint(tag).isEmpty())
			exposedTagHints.append(tagExposureHint(tag));
	}
	if (allExposed)
		return fullSchema;

	QJsonObject tags = properties.value(QStringLiteral("tags")).toObject();
	if (!exposedTagHints.isEmpty())
		tags.insert(QStringLiteral("description"),
			QStringLiteral("Exposed tag guidance: ") + exposedTagHints.join(QStringLiteral("; ")));
	properties.insert(QStringLiteral("tags"), tags);

	QJsonObject result = strippedSchema;
	result.insert(QStringLiteral("description"), QStringLiteral(
		"Optional __ulincore_meta. Some fields or tags are simplified; see referenced tools or "
		"<metadata_rules> in the system prompt."));
	result.insert(QStringLiteral("properties"), properties);
	return result;
}
} // namespace

QString generationMetadataRules()
{
	return generationMetadata().rules;
}

QString fillValueType(const QJsonObject& target)
{
	const QString type = target.value("type").toString().trimmed().toLower();
	static const QStringList types{ "string", "boolean", "number", "integer", "array", "object", "null" };
	return types.contains(type) ? type : QString();
}

QJsonArray fillerToolSchemas(const QJsonArray& tools, const QJsonObject& target)
{
	const QJsonObject caller{ {"type", "string"}, {"enum", QJsonArray{"filler"}} };
	const QJsonObject identity{
		{"type", "object"}, {"properties", QJsonObject{{"caller", caller}}}, {"additionalProperties", false}
	};
	QJsonArray result;
	for (const auto& entry : tools) {
		auto tool = entry.toObject();
		auto fn = tool.value("function").toObject();
		auto params = fn.value("parameters").toObject();
		auto props = params.value("properties").toObject();
		if (fn.value("name") == "intent") {
			params.insert("additionalProperties", false);
			fn.insert("description", "Investigate with a listed read-only Intent. Put literal business inputs in arguments.");
			props.insert("name", QJsonObject{{"type", "string"}, {"description", "Name of a listed investigation tool."}});
			props.insert("arguments", QJsonObject{{"type", "object"}});
		}
		props.insert(kMetadataKey, identity);
		params.insert("properties", props);
		fn.insert("parameters", params);
		tool.insert("function", fn);
		result.append(tool);
	}

	QJsonObject value;
	const QString type = fillValueType(target);
	if (!type.isEmpty())
		value.insert("type", type);
	const QJsonObject name{ {"type", "string"}, {"enum", QJsonArray{target.value("name")}} };
	const QJsonObject item{
		{"type", "object"}, {"properties", QJsonObject{{"name", name}, {"value", value}}},
		{"required", QJsonArray{"name", "value"}}, {"additionalProperties", false}
	};
	const QJsonObject defVar{
		{"type", "array"}, {"minItems", 1}, {"maxItems", 1}, {"items", item}
	};
	const QJsonObject metadata{
		{"type", "object"}, {"properties", QJsonObject{{"caller", caller}, {"defVar", defVar}}},
		{"required", QJsonArray{"caller", "defVar"}}, {"additionalProperties", false}
	};
	const QJsonObject params{
		{"type", "object"}, {"properties", QJsonObject{{kMetadataKey, metadata}}},
		{"required", QJsonArray{kMetadataKey}}, {"additionalProperties", false}
	};
	const QJsonObject submit{
		{"name", "null"}, {"description", "Finish by submitting the current variable once, alone."},
		{"parameters", params}
	};
	result.append(QJsonObject{{"type", "function"}, {"function", submit}});
	return result;
}

bool acceptsGeneratedMetadata(const QJsonObject& tool)
{
	return !metadataIsDedicated(tool);
}

QJsonArray encodeToolSchemas(const QJsonArray& tools, bool fullMetadata,
	const Intuition::SchemaIntuitionMarks& schemaIntuition,
	SimplifiedSchemaShape simplifiedShape)
{
	QVector<QJsonObject> ordered;
	ordered.reserve(tools.size());
	for (int i = 0; i < tools.size(); ++i)
		ordered.append(tools.at(i).toObject());
	std::stable_sort(ordered.begin(), ordered.end(), [&](const QJsonObject& left, const QJsonObject& right) {
		const QString leftName = left.value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		const QString rightName = right.value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		const int leftOrder = schemaIntuition.value(leftName).order;
		const int rightOrder = schemaIntuition.value(rightName).order;
		if (leftOrder < 0 && rightOrder < 0)
			return false;
		if (leftOrder < 0)
			return false;
		if (rightOrder < 0)
			return true;
		return leftOrder < rightOrder;
	});
	QJsonArray out;
	for (QJsonObject tool : ordered) {
		QJsonObject function = tool.value(QStringLiteral("function")).toObject();
		const QString rawName = function.value(QStringLiteral("name")).toString();
		const auto mark = schemaIntuition.constFind(rawName);
		// 暴露与否由 schema 直觉标记决定；没有标记的工具（如系统入口）沿用原样暴露。
		if (mark != schemaIntuition.constEnd() && !mark->expose)
			continue;
		if (!rawName.isEmpty())
			function.insert(QStringLiteral("name"), wireName(rawName));
		QJsonObject parameters = function.value(QStringLiteral("parameters")).toObject();
		QJsonObject properties = parameters.value(QStringLiteral("properties")).toObject();
		// 专用 Schema 已提供完整协议字段，不再注入生成步骤的 stepId。
		if (!properties.contains(QString::fromLatin1(kMetadataKey)) && !properties.contains(QStringLiteral("stepId"))) {
			properties.insert(QStringLiteral("stepId"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("string") },
				{ QStringLiteral("description"), QStringLiteral("Optional unique step ID for later $ref steps.<stepId>.") }
			});
		}
		if (!properties.contains(QString::fromLatin1(kMetadataKey))) {
			// Chat 的 intent 工具能编写完整定义，但调用本身不接受 constraints。
			bool allSimplified = false;
			QString legacyReference;
			if (fullMetadata && mark != schemaIntuition.constEnd() && !mark->metadata.isEmpty()) {
				allSimplified = true;
				for (const auto& item : mark->metadata) {
					if (item.expose) {
						allSimplified = false;
						break;
					}
					if (legacyReference.isEmpty() && !item.metadataReference.isEmpty())
						legacyReference = item.metadataReference;
				}
			}
			if (fullMetadata && simplifiedShape == SimplifiedSchemaShape::OmitMetadata && allSimplified) {
				// historical experiment: the whole __ulincore_meta property is omitted.
			} else {
				QJsonObject metadata;
				if (!fullMetadata) {
					metadata = metadataSchema(rawName == QStringLiteral("intent"), false);
				} else if (mark != schemaIntuition.constEnd() && !mark->metadata.isEmpty()) {
					if (simplifiedShape != SimplifiedSchemaShape::DescriptionsStripped
						&& allSimplified && !legacyReference.isEmpty())
						metadata = simplifiedGenerationMetadataSchema(legacyReference, simplifiedShape);
					else
						metadata = generationMetadataForMark(*mark);
				} else {
					metadata = generationMetadata().toolSchema;
				}
				properties.insert(QString::fromLatin1(kMetadataKey), metadata);
			}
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
