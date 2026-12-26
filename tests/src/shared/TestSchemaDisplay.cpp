#include "TestSchemaDisplay.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/model/OpenAiModel.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QTest>

#include <memory>

using namespace UlinCore;

// Schema 展示策略测试不依赖 UI、网络或真实模型，分为三层：
// 1. plan*：调用 schema 直觉的 refresh（仅内存路径），核对 L0 全量、L1 位置交替
//    （FSFS…/SFSF…）、单适用工具保留完整、最近完整参照与等距优先前一份、自带元数据的
//    专用 Schema 不参与交替，以及参照文字使用实际发送的 wire name。
// 2. encode*：核对默认两参数调用、空方案与改动前输出完全一致；L1 从同一份完整
//    generationMetadata 派生简版，只删除 Schema 节点的 description，保留字段、类型、
//    required、enum、additionalProperties 等结构约束，业务参数和 stepId 不变；
//    Chat/Filler（fullToolMetadata=false）忽略展示方案。
// 3. kernel*：用真实 UlinCoreKernel + CaptureModel 发起生成请求，确认 ModelRequest
//    携带的独立 SchemaIntuitionMarks 与 Kernel::Options::schemaIntuition 一致，再用 buildChatRequestBody
//    核对最终 /chat/completions JSON 的 tools 数组；普通 Chat 不计算方案。
// CaptureModel 只记录请求、不返回模型结果；每个场景在请求到达后立刻 cancel()，
// 因此不需要模型响应、临时工作区或网络，能在测试控制台里快速执行。
// schemaShape/schemaDescriptionCount 只沿 properties/items 递归，避免把名为
// description 的业务字段定义误当成 description 关键字删除。
// 测试中固定使用的 10 个工具只覆盖分配算法本身：L0 全部为 F；
// L1 从完整开始时为 F S F S F S F S F S，从简版开始时为 S F S F S F S F S F。
// 简版的根 description 必须含参照工具的 wire name，且除根之外不再有 description；
// 业务 description、业务参数、required、stepId 在 L0/L1 两种编码中必须逐项相等。
// 专用 Schema 的检查同时覆盖“不进入方案”和“编码后 metadata 原样保留”两点。
// buildChatRequestBody 是 OpenAiModel::start 实际使用的 body 组装函数，
// 因此 kernel 用例不仅验证编码器返回值，也验证最终工具数组会进入线上请求。
// 这些用例默认不触碰网络、qrc 资源或任何用户数据目录。
namespace
{
// 公共元数据在 wire 上的键名由协议模块提供，测试不重复硬编码。
QString metaKey()
{
	return QString::fromLatin1(Protocol::kMetadataKey);
}

// 构造带业务参数和业务 description 的最小工具；可选注入专用 Schema 或额外属性。
QJsonObject makeTool(const QString& name, const QJsonObject& extraProperties = {})
{
	QJsonObject properties{
		{ QStringLiteral("path"), QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("string") },
			{ QStringLiteral("description"), QStringLiteral("Business path parameter.") }
		} }
	};
	for (auto it = extraProperties.begin(); it != extraProperties.end(); ++it)
		properties.insert(it.key(), it.value());
	QJsonObject function{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("description"), QStringLiteral("Business description of ") + name },
		{ QStringLiteral("parameters"), QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("properties"), properties },
			{ QStringLiteral("required"), QJsonArray{ QStringLiteral("path") } }
		} }
	};
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("function") },
		{ QStringLiteral("function"), function }
	};
}

// 批量生成固定顺序的适用工具，工具名含两位序号便于断言参照目标。
QJsonArray makeTools(int count)
{
	QJsonArray tools;
	for (int i = 0; i < count; ++i)
		tools.append(makeTool(QStringLiteral("tool_%1").arg(i, 2, 10, QLatin1Char('0'))));
	return tools;
}

// 取出发送前 request.tools 里的原始 function name（可能含点号，需要 wire 编码）。
QStringList rawToolNames(const QJsonArray& tools)
{
	QStringList names;
	for (const QJsonValue& value : tools)
		names.append(value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString());
	return names;
}

// 在编码后的 tools 中按实际发送的 wire name 查 function 对象。
QJsonObject encodedFunction(const QJsonArray& encodedTools, const QString& wireToolName)
{
	for (const QJsonValue& value : encodedTools) {
		const QJsonObject function = value.toObject().value(QStringLiteral("function")).toObject();
		if (function.value(QStringLiteral("name")).toString() == wireToolName)
			return function;
	}
	return {};
}

// 取工具 parameters.properties.__ulincore_meta 对应的 Schema 节点。
QJsonObject metadataOf(const QJsonObject& function)
{
	return function.value(QStringLiteral("parameters")).toObject()
		.value(QStringLiteral("properties")).toObject()
		.value(metaKey()).toObject();
}

// 只递归 Schema 节点里的 description 关键字；properties 下名为 description 的字段定义必须保留。
QJsonValue schemaShape(const QJsonValue& value)
{
	if (!value.isObject())
		return value;
	QJsonObject object = value.toObject();
	object.remove(QStringLiteral("description"));
	if (object.value(QStringLiteral("properties")).isObject()) {
		QJsonObject properties = object.value(QStringLiteral("properties")).toObject();
		for (auto it = properties.begin(); it != properties.end(); ++it) {
			if (it.value().isObject())
				it.value() = schemaShape(it.value().toObject());
		}
		object.insert(QStringLiteral("properties"), properties);
	}
	if (object.value(QStringLiteral("items")).isObject())
		object.insert(QStringLiteral("items"), schemaShape(object.value(QStringLiteral("items")).toObject()));
	return object;
}

// 统计 Schema 节点树中 description 说明的个数（不算 properties 映射里的同名字段）。
int schemaDescriptionCount(const QJsonObject& node)
{
	int count = node.value(QStringLiteral("description")).isString() ? 1 : 0;
	const QJsonObject properties = node.value(QStringLiteral("properties")).toObject();
	for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
		if (it.value().isObject())
			count += schemaDescriptionCount(it.value().toObject());
	}
	if (node.value(QStringLiteral("items")).isObject())
		count += schemaDescriptionCount(node.value(QStringLiteral("items")).toObject());
	return count;
}

// 只捕获第一次 ModelRequest 的脚本模型；测试不需要模型回复，请求到达后 cancel。
class CaptureModel : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;
	ModelCallbacks pending;

	QString name() const override { return QStringLiteral("schema-capture"); }
	void start(const ModelRequest& request, const ModelCallbacks& callbacks) override
	{
		requests.append(request);
		pending = callbacks;
	}
	void cancel() override {}
};
}

Intuition::SchemaIntuitionMarks marksFor(const QJsonArray& tools,
	const Intuition::SchemaIntuitionConfig& config)
{
	Intuition::UlinCoreSchemaIntuition intuition;
	const bool ok = intuition.refresh(tools, config);
	Q_ASSERT(ok);
	Q_UNUSED(ok);
	return intuition.marks();
}

// L0 标记：所有工具暴露，自动注入公共元数据的工具保持完整，参照目标为空。
void TestSchemaDisplay::planL0KeepsEveryToolFull()
{
	const QJsonArray tools = makeTools(10);
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L0Full;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	QCOMPARE(marks.size(), 10);
	for (const QString& name : rawToolNames(tools)) {
		const Intuition::SchemaIntuitionMark mark = marks.value(name);
		QVERIFY(mark.expose);
		QVERIFY(mark.fullMetadata);
		QVERIFY(mark.metadataReference.isEmpty());
	}
}

// L1 按适用工具的位置交替：默认从完整开始，10 个工具应为 F S F S …。
void TestSchemaDisplay::planL1AlternatesByPosition()
{
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const QJsonArray tools = makeTools(10);
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	QCOMPARE(marks.size(), 10);
	const QStringList names = rawToolNames(tools);
	for (int i = 0; i < names.size(); ++i) {
		const Intuition::SchemaIntuitionMark mark = marks.value(names.at(i));
		const bool shouldBeFull = i % 2 == 0;
		QCOMPARE(mark.fullMetadata, shouldBeFull);
		if (shouldBeFull)
			QVERIFY(mark.metadataReference.isEmpty());
		else
			QCOMPARE(mark.metadataReference, Protocol::wireName(names.at(i - 1)));
	}
}

// L1 也可以从简版开始（S F S F …）；单个适用工具必须保留完整，不能出现没有完整参照的简版。
void TestSchemaDisplay::planL1CanStartSimplifiedAndHandlesSingleTool()
{
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	config.startWithFull = false;
	const QJsonArray tools = makeTools(10);
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	const QStringList names = rawToolNames(tools);
	QCOMPARE(marks.size(), names.size());
	for (int i = 0; i < names.size(); ++i) {
		const Intuition::SchemaIntuitionMark mark = marks.value(names.at(i));
		const bool shouldBeFull = i % 2 == 1;
		QCOMPARE(mark.fullMetadata, shouldBeFull);
		if (!shouldBeFull)
			QVERIFY(!mark.metadataReference.isEmpty());
	}
	QCOMPARE(marks.value(names.at(0)).metadataReference, Protocol::wireName(names.at(1)));

	const QJsonArray single = makeTools(1);
	const Intuition::SchemaIntuitionMarks singleMarks = marksFor(single, config);
	QCOMPARE(singleMarks.size(), 1);
	QVERIFY(singleMarks.value(rawToolNames(single).at(0)).fullMetadata);
	QVERIFY(singleMarks.value(rawToolNames(single).at(0)).metadataReference.isEmpty());
}

// 简版指向最近的完整定义；前后等距时必须优先前一份（允许首项向后指）。
void TestSchemaDisplay::planL1PrefersNearestPreviousFullOnTie()
{
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	config.startWithFull = false;
	const QJsonArray tools = makeTools(10);
	const QStringList names = rawToolNames(tools);
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	QCOMPARE(marks.value(names.at(0)).metadataReference, Protocol::wireName(names.at(1)));
	QCOMPARE(marks.value(names.at(2)).metadataReference, Protocol::wireName(names.at(1)));
	QCOMPARE(marks.value(names.at(4)).metadataReference, Protocol::wireName(names.at(3)));
	QCOMPARE(marks.value(names.at(6)).metadataReference, Protocol::wireName(names.at(5)));
	QCOMPARE(marks.value(names.at(8)).metadataReference, Protocol::wireName(names.at(7)));

	Intuition::SchemaIntuitionConfig fullFirst;
	fullFirst.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks fullMarks = marksFor(tools, fullFirst);
	QCOMPARE(fullMarks.value(names.at(1)).metadataReference, Protocol::wireName(names.at(0)));
	QCOMPARE(fullMarks.value(names.at(3)).metadataReference, Protocol::wireName(names.at(2)));
}

// 自带 __ulincore_meta 的专用 Schema 不参与 L1 交替，也不计入位置比例；但仍可有暴露标记。
void TestSchemaDisplay::planSkipsToolsWithDedicatedMetadata()
{
	const QJsonObject dedicatedMeta{
		{ metaKey(), QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"), QStringLiteral("Dedicated schema, must stay untouched.") }
		} }
	};
	QJsonArray tools;
	tools.append(makeTool(QStringLiteral("alpha")));
	tools.append(makeTool(QStringLiteral("dedicated"), dedicatedMeta));
	tools.append(makeTool(QStringLiteral("beta")));
	tools.append(makeTool(QStringLiteral("gamma")));
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	QCOMPARE(marks.size(), 4);
	QVERIFY(marks.value(QStringLiteral("alpha")).fullMetadata);
	QVERIFY(!marks.value(QStringLiteral("beta")).fullMetadata);
	QVERIFY(marks.value(QStringLiteral("gamma")).fullMetadata);
	const Intuition::SchemaIntuitionMark dedicated = marks.value(QStringLiteral("dedicated"));
	QVERIFY(dedicated.expose);
	QVERIFY(dedicated.fullMetadata);
	QVERIFY(dedicated.metadataReference.isEmpty());
	QCOMPARE(marks.value(QStringLiteral("beta")).metadataReference, Protocol::wireName(QStringLiteral("alpha")));
}

// 参照目标写的是实际发送的 wire name，不是含点号等需要转义的原始 Intent 名。
void TestSchemaDisplay::planReferencesUseWireNames()
{
	QJsonArray tools;
	tools.append(makeTool(QStringLiteral("my.tool")));
	tools.append(makeTool(QStringLiteral("other.tool")));
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	const Intuition::SchemaIntuitionMark first = marks.value(QStringLiteral("my.tool"));
	const Intuition::SchemaIntuitionMark second = marks.value(QStringLiteral("other.tool"));
	QVERIFY(first.fullMetadata);
	QVERIFY(!second.fullMetadata);
	QVERIFY(first.metadataReference.isEmpty());
	QCOMPARE(second.metadataReference, Protocol::wireName(QStringLiteral("my.tool")));
	QVERIFY(second.metadataReference.startsWith(QStringLiteral("intent_")));

	const QJsonArray encoded = Protocol::encodeToolSchemas(tools, true, marks);
	const QJsonObject simplified = metadataOf(encodedFunction(encoded, Protocol::wireName(QStringLiteral("other.tool"))));
	QVERIFY(simplified.value(QStringLiteral("description")).toString().contains(second.metadataReference));
}

// L0 标记必须与老的两参数编码一致；Chat/Filler 的 fullMetadata=false 路径忽略详略标记。
void TestSchemaDisplay::encodeL0MatchesLegacyAndIgnoresPlanForNonGeneration()
{
	QJsonArray tools = makeTools(5);
	const QJsonArray legacyFull = Protocol::encodeToolSchemas(tools, true);
	Intuition::SchemaIntuitionConfig l0Config;
	l0Config.level = Intuition::SchemaIntuitionLevel::L0Full;
	const Intuition::SchemaIntuitionMarks l0 = marksFor(tools, l0Config);
	QCOMPARE(Protocol::encodeToolSchemas(tools, true, l0), legacyFull);
	QCOMPARE(Protocol::encodeToolSchemas(tools, true), legacyFull);
	QCOMPARE(Protocol::encodeToolSchemas(tools, false, l0), Protocol::encodeToolSchemas(tools, false));

	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks l1 = marksFor(tools, config);
	QCOMPARE(Protocol::encodeToolSchemas(tools, false, l1), Protocol::encodeToolSchemas(tools, false));

	QJsonArray mixed;
	mixed.append(makeTool(QStringLiteral("intent")));
	mixed.append(makeTool(QStringLiteral("tool_00")));
	const Intuition::SchemaIntuitionMarks mixedL1 = marksFor(mixed, config);
	QCOMPARE(Protocol::encodeToolSchemas(mixed, false, mixedL1), Protocol::encodeToolSchemas(mixed, false));
}

// 简版从同一份完整元数据派生：只移除 Schema 节点的字段说明，结构约束全部保留，
// 并在根 description 指向本次请求中最近的完整定义。
void TestSchemaDisplay::encodeL1StripsOnlyMetadataDescriptions()
{
	QJsonArray tools;
	tools.append(makeTool(QStringLiteral("full_tool")));
	tools.append(makeTool(QStringLiteral("simple_tool")));
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	const QJsonArray encoded = Protocol::encodeToolSchemas(tools, true, marks);
	const QString fullWire = Protocol::wireName(QStringLiteral("full_tool"));
	const QString simpleWire = Protocol::wireName(QStringLiteral("simple_tool"));
	const QJsonObject full = metadataOf(encodedFunction(encoded, fullWire));
	const QJsonObject simplified = metadataOf(encodedFunction(encoded, simpleWire));

	QCOMPARE(schemaShape(full), schemaShape(simplified));
	QVERIFY(schemaDescriptionCount(full) > 1);
	QCOMPARE(schemaDescriptionCount(simplified), 1);
	const QString pointer = simplified.value(QStringLiteral("description")).toString();
	QVERIFY(pointer.contains(QStringLiteral("Simplified __ulincore_meta schema")));
	QVERIFY(pointer.contains(fullWire));
	QVERIFY(QJsonDocument(simplified).toJson(QJsonDocument::Compact).size()
		< QJsonDocument(full).toJson(QJsonDocument::Compact).size());
	QVERIFY(simplified.value(QStringLiteral("properties")).toObject().contains(QStringLiteral("defConst")));
	QVERIFY(simplified.value(QStringLiteral("properties")).toObject().contains(QStringLiteral("constraints")));
}

// 简版的三种进一步形态：keys 只保留顶层字段名；reference 只保留类型和完整定义指针；
// omit 不再给该工具注入 __ulincore_meta。它们只作用于 L1 的简版位置。
void TestSchemaDisplay::simplifiedSchemaShapesProgressivelyDropStructure()
{
	const QJsonArray tools = makeTools(4);
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);

	const QJsonArray skeletonEncoded = Protocol::encodeToolSchemas(tools, true, marks, config.simplifiedShape);
	const QJsonObject fullMeta = metadataOf(encodedFunction(skeletonEncoded, QStringLiteral("tool_00")));

	config.simplifiedShape = Intuition::SimplifiedSchemaShape::TopLevelKeys;
	const QJsonArray keyEncoded = Protocol::encodeToolSchemas(tools, true, marks, config.simplifiedShape);
	const QJsonObject keyMeta = metadataOf(encodedFunction(keyEncoded, QStringLiteral("tool_01")));
	QCOMPARE(keyMeta.value(QStringLiteral("properties")).toObject().keys(),
		fullMeta.value(QStringLiteral("properties")).toObject().keys());
	for (const QJsonValue& value : keyMeta.value(QStringLiteral("properties")).toObject()) {
		QVERIFY(value.isObject());
		QVERIFY(value.toObject().isEmpty());
	}
	QVERIFY(!keyMeta.contains(QStringLiteral("required")));
	QVERIFY(!keyMeta.contains(QStringLiteral("additionalProperties")));
	QVERIFY(keyMeta.value(QStringLiteral("description")).toString().contains(QStringLiteral("tool_00")));

	config.simplifiedShape = Intuition::SimplifiedSchemaShape::ReferenceOnly;
	const QJsonArray referenceEncoded = Protocol::encodeToolSchemas(tools, true, marks, config.simplifiedShape);
	const QJsonObject referenceMeta = metadataOf(encodedFunction(referenceEncoded, QStringLiteral("tool_01")));
	QCOMPARE(referenceMeta.keys(), QStringList({ QStringLiteral("description"), QStringLiteral("type") }));
	QVERIFY(referenceMeta.value(QStringLiteral("description")).toString().contains(QStringLiteral("tool_00")));
	QVERIFY(!metadataOf(encodedFunction(referenceEncoded, QStringLiteral("tool_00"))).isEmpty());

	config.simplifiedShape = Intuition::SimplifiedSchemaShape::OmitMetadata;
	const QJsonArray omittedEncoded = Protocol::encodeToolSchemas(tools, true, marks, config.simplifiedShape);
	const QJsonObject omittedParameters = encodedFunction(omittedEncoded, QStringLiteral("tool_01"))
		.value(QStringLiteral("parameters")).toObject().value(QStringLiteral("properties")).toObject();
	QVERIFY(!omittedParameters.contains(metaKey()));
	QVERIFY(omittedParameters.contains(QStringLiteral("stepId")));
	QVERIFY(!metadataOf(encodedFunction(omittedEncoded, QStringLiteral("tool_00"))).isEmpty());
}

void TestSchemaDisplay::encodeL1LeavesBusinessParametersUnchanged()
{
	const QJsonObject dedicatedMeta{
		{ metaKey(), QJsonObject{ { QStringLiteral("type"), QStringLiteral("object") },
			{ QStringLiteral("description"), QStringLiteral("Dedicated schema.") } } }
	};
	QJsonArray tools;
	tools.append(makeTool(QStringLiteral("alpha")));
	tools.append(makeTool(QStringLiteral("dedicated"), dedicatedMeta));
	tools.append(makeTool(QStringLiteral("beta")));
	tools.append(makeTool(QStringLiteral("gamma")));
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	const QJsonArray l0Encoded = Protocol::encodeToolSchemas(tools, true);
	const QJsonArray l1Encoded = Protocol::encodeToolSchemas(tools, true, marks);
	QCOMPARE(l1Encoded.size(), l0Encoded.size());
	for (int i = 0; i < l1Encoded.size(); ++i) {
		const QJsonObject l0Function = l0Encoded.at(i).toObject().value(QStringLiteral("function")).toObject();
		const QJsonObject l1Function = l1Encoded.at(i).toObject().value(QStringLiteral("function")).toObject();
		QCOMPARE(l1Function.value(QStringLiteral("name")), l0Function.value(QStringLiteral("name")));
		QCOMPARE(l1Function.value(QStringLiteral("description")), l0Function.value(QStringLiteral("description")));
		QJsonObject l0Parameters = l0Function.value(QStringLiteral("parameters")).toObject();
		QJsonObject l1Parameters = l1Function.value(QStringLiteral("parameters")).toObject();
		QJsonObject l0Meta = metadataOf(l0Function);
		QJsonObject l1Meta = metadataOf(l1Function);
		l0Parameters.remove(QStringLiteral("properties"));
		l1Parameters.remove(QStringLiteral("properties"));
		QCOMPARE(l1Parameters, l0Parameters);
		QJsonObject l0Props = l0Function.value(QStringLiteral("parameters")).toObject()
			.value(QStringLiteral("properties")).toObject();
		QJsonObject l1Props = l1Function.value(QStringLiteral("parameters")).toObject()
			.value(QStringLiteral("properties")).toObject();
		l0Props.remove(metaKey());
		l1Props.remove(metaKey());
		QCOMPARE(l1Props, l0Props);
		if (l0Function.value(QStringLiteral("name")).toString() != Protocol::wireName(QStringLiteral("dedicated")))
			continue;
		QCOMPARE(l1Meta, l0Meta);
	}
}

// 生成期真实请求携带按 intent 名关联的 L1 直觉标记；编码后的工具列表按标记决定详略。
void TestSchemaDisplay::kernelGenerationRequestCarriesL1Plan()
{
	auto model = std::make_shared<CaptureModel>();
	UlinCoreKernel kernel;
	kernel.setModel(model);
	UlinCoreKernel::Options options = kernel.options();
	options.schemaIntuition.level = Intuition::SchemaIntuitionLevel::L1Alternating;
	options.schemaIntuition.startWithFull = false;
	kernel.setOptions(options);
	kernel.run(QStringLiteral(
		R"(/it schema_capture {} -> {tags:["save"],generationMode:"snapshot",prompt:"capture"})"));
	QTRY_COMPARE(model->requests.size(), 1);
	const ModelRequest request = model->requests.first();
	kernel.cancel();

	QVERIFY(request.fullToolMetadata);
	QVERIFY(request.tools.size() > 2);
	QCOMPARE(request.schemaIntuition.size(), request.tools.size());
	int simplifiedCount = 0;
	for (int i = 0; i < request.tools.size(); ++i) {
		const QString rawName = request.tools.at(i).toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		const Intuition::SchemaIntuitionMark mark = request.schemaIntuition.value(rawName);
		QVERIFY(mark.expose);
		QCOMPARE(mark.fullMetadata, i % 2 == 1);
		if (!mark.fullMetadata) {
			++simplifiedCount;
			QVERIFY(!mark.metadataReference.isEmpty());
		} else {
			QVERIFY(mark.metadataReference.isEmpty());
		}
	}
	QVERIFY(simplifiedCount > 0);

	const QJsonArray encoded = Protocol::encodeToolSchemas(request.tools, request.fullToolMetadata,
		request.schemaIntuition, request.simplifiedSchemaShape);
	QCOMPARE(encoded.size(), request.tools.size());
	OpenAiModelConfig modelConfig;
	modelConfig.model = QStringLiteral("schema-test-model");
	const QJsonObject body = buildChatRequestBody(request, modelConfig);
	QCOMPARE(body.value(QStringLiteral("tools")).toArray(), encoded);
	for (const QJsonValue& value : request.tools) {
		const QString rawName = value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		const Intuition::SchemaIntuitionMark mark = request.schemaIntuition.value(rawName);
		const QJsonObject metadata = metadataOf(encodedFunction(encoded, Protocol::wireName(rawName)));
		if (mark.fullMetadata) {
			QVERIFY(metadata.value(QStringLiteral("description")).toString()
				.contains(QStringLiteral("<metadata_rules>")));
		} else {
			QVERIFY(metadata.value(QStringLiteral("description")).toString()
				.contains(mark.metadataReference));
		}
	}
}

// 默认配置是 L1 交错（从完整开始）；普通 Chat 也携带暴露标记，但不套用生成期详略。
void TestSchemaDisplay::kernelDefaultsToL1AndChatIgnoresSchemaDetail()
{
	{
		auto model = std::make_shared<CaptureModel>();
		UlinCoreKernel kernel;
		kernel.setModel(model);
		kernel.run(QStringLiteral(
			R"(/it default_capture {} -> {tags:["save"],generationMode:"snapshot",prompt:"capture"})"));
		QTRY_COMPARE(model->requests.size(), 1);
		const ModelRequest request = model->requests.first();
		kernel.cancel();
		QVERIFY(request.fullToolMetadata);
		QVERIFY(!request.schemaIntuition.isEmpty());
		for (int i = 0; i < request.tools.size(); ++i) {
			const QString rawName = request.tools.at(i).toObject().value(QStringLiteral("function")).toObject()
				.value(QStringLiteral("name")).toString();
			const Intuition::SchemaIntuitionMark mark = request.schemaIntuition.value(rawName);
			QCOMPARE(mark.fullMetadata, i % 2 == 0);
			QCOMPARE(mark.metadataReference.isEmpty(), i % 2 == 0);
		}
		QVERIFY(Protocol::encodeToolSchemas(request.tools, true, request.schemaIntuition,
			request.simplifiedSchemaShape) != Protocol::encodeToolSchemas(request.tools, true));
	}
	{
		auto model = std::make_shared<CaptureModel>();
		UlinCoreKernel kernel;
		kernel.setModel(model);
		UlinCoreKernel::Options options = kernel.options();
		options.schemaIntuition.level = Intuition::SchemaIntuitionLevel::L1Alternating;
		options.schemaIntuition.startWithFull = false;
		kernel.setOptions(options);
		kernel.run(QStringLiteral("hello"));
		QTRY_COMPARE(model->requests.size(), 1);
		const ModelRequest request = model->requests.first();
		kernel.cancel();
		QVERIFY(!request.fullToolMetadata);
		QVERIFY(!request.schemaIntuition.isEmpty());
		QCOMPARE(Protocol::encodeToolSchemas(request.tools, request.fullToolMetadata,
			request.schemaIntuition, request.simplifiedSchemaShape),
			Protocol::encodeToolSchemas(request.tools, request.fullToolMetadata));
	}
}
