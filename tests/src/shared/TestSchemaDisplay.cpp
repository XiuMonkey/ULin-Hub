#include "TestSchemaDisplay.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/model/OpenAiModel.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <algorithm>
#include <memory>

using namespace UlinCore;

namespace
{
QString metaKey()
{
	return QString::fromLatin1(Protocol::kMetadataKey);
}

QJsonObject makeTool(const QString& name, const QJsonObject& extraProperties = {})
{
	QJsonObject properties{
		{ QStringLiteral("path"), QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } } }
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
	return QJsonObject{{ QStringLiteral("type"), QStringLiteral("function") },
		{ QStringLiteral("function"), function }};
}

QJsonArray makeTools(int count)
{
	QJsonArray tools;
	for (int i = 0; i < count; ++i)
		tools.append(makeTool(QStringLiteral("tool_%1").arg(i, 2, 10, QLatin1Char('0'))));
	return tools;
}

QStringList rawToolNames(const QJsonArray& tools)
{
	QStringList names;
	for (const QJsonValue& value : tools)
		names.append(value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString());
	return names;
}

QJsonObject encodedFunction(const QJsonArray& encodedTools, const QString& wireToolName)
{
	for (const QJsonValue& value : encodedTools) {
		const QJsonObject function = value.toObject().value(QStringLiteral("function")).toObject();
		if (function.value(QStringLiteral("name")).toString() == wireToolName)
			return function;
	}
	return {};
}

QJsonObject metadataOf(const QJsonObject& function)
{
	return function.value(QStringLiteral("parameters")).toObject()
		.value(QStringLiteral("properties")).toObject().value(metaKey()).toObject();
}

Intuition::SchemaIntuitionMarks marksFor(const QJsonArray& tools,
	const Intuition::SchemaIntuitionConfig& config)
{
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	const bool ok = intuition.refresh(tools, config, 0, &error);
	Q_ASSERT(ok);
	Q_UNUSED(ok);
	return intuition.marks();
}

QStringList orderByMarks(const QJsonArray& tools, const Intuition::SchemaIntuitionMarks& marks)
{
	QStringList names = rawToolNames(tools);
	std::stable_sort(names.begin(), names.end(), [&](const QString& left, const QString& right) {
		const int lo = marks.value(left).order;
		const int ro = marks.value(right).order;
		if (lo < 0 && ro < 0) return false;
		if (lo < 0) return false;
		if (ro < 0) return true;
		return lo < ro;
	});
	return names;
}

class CaptureModel final : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;
	QString name() const override { return QStringLiteral("schema-intuition-capture"); }
	void start(const ModelRequest& request, const ModelCallbacks&) override { requests.append(request); }
	void cancel() override {}
};
}

void TestSchemaDisplay::fullMetadataItemsExposed()
{
	Intuition::SchemaIntuitionConfig config;
	config.mode = Intuition::SchemaIntuitionMode::Full;
	const QJsonArray tools = makeTools(5);
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	for (const QString& name : rawToolNames(tools)) {
		const Intuition::SchemaIntuitionMark mark = intuition.marks().value(name);
		QVERIFY(mark.expose);
		for (const QString& key : Intuition::schemaMetadataItemKeys())
			QVERIFY(mark.metadata.value(key).expose);
	}
	for (double ratio : intuition.exposureRatios())
		QCOMPARE(ratio, 1.0);
}

void TestSchemaDisplay::alternatingModeAlternatesWholeTools()
{
	Intuition::SchemaIntuitionConfig config;
	config.mode = Intuition::SchemaIntuitionMode::Alternating;
	const QJsonArray tools = makeTools(4);
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	const QStringList names = rawToolNames(tools);
	for (int i = 0; i < names.size(); ++i) {
		const Intuition::SchemaIntuitionMark mark = marks.value(names.at(i));
		QCOMPARE(mark.order, i);
		for (const QString& key : Intuition::schemaMetadataItemKeys()) {
			const bool shouldBeFull = i % 2 == 0;
			QCOMPARE(mark.metadata.value(key).expose, shouldBeFull);
			if (!shouldBeFull)
				QCOMPARE(mark.metadata.value(key).metadataReference,
					Protocol::wireName(names.at(i - 1)));
		}
	}
}

void TestSchemaDisplay::alternatingModeSkipsDedicatedMetadata()
{
	const QJsonObject dedicatedMeta{
		{ metaKey(), QJsonObject{{ QStringLiteral("type"), QStringLiteral("object") }} }
	};
	QJsonArray tools;
	tools.append(makeTool(QStringLiteral("alpha")));
	tools.append(makeTool(QStringLiteral("dedicated"), dedicatedMeta));
	tools.append(makeTool(QStringLiteral("beta")));
	tools.append(makeTool(QStringLiteral("gamma")));
	Intuition::SchemaIntuitionConfig config;
	config.mode = Intuition::SchemaIntuitionMode::Alternating;
	const Intuition::SchemaIntuitionMarks marks = marksFor(tools, config);
	QVERIFY(marks.value(QStringLiteral("dedicated")).metadata.isEmpty());
	QVERIFY(!marks.value(QStringLiteral("dedicated")).expose || marks.size() == 4);
	QVERIFY(marks.value(QStringLiteral("alpha")).metadata.value(QStringLiteral("constraints")).expose);
	QVERIFY(!marks.value(QStringLiteral("beta")).metadata.value(QStringLiteral("constraints")).expose);
	QVERIFY(marks.value(QStringLiteral("gamma")).metadata.value(QStringLiteral("constraints")).expose);
}

void TestSchemaDisplay::encodeHonorsPerItemExposuresAndTags()
{
	const QJsonArray tools = makeTools(2);
	Intuition::SchemaIntuitionMarks marks;
	Intuition::SchemaIntuitionMark first;
	first.order = 1;
	for (const QString& key : Intuition::schemaMetadataItemKeys())
		first.metadata.insert(key, Intuition::SchemaMetadataMark{ false, {} });
	first.metadata[QStringLiteral("constraints")].expose = true;
	first.metadata[Intuition::schemaTagMetadataKey(QStringLiteral("save"))].expose = true;
	marks.insert(QStringLiteral("tool_00"), first);
	Intuition::SchemaIntuitionMark second;
	second.order = 0;
	for (const QString& key : Intuition::schemaMetadataItemKeys())
		second.metadata.insert(key, Intuition::SchemaMetadataMark{ false, {} });
	second.metadata[QStringLiteral("Intent")].expose = true;
	marks.insert(QStringLiteral("tool_01"), second);

	const QJsonArray encoded = Protocol::encodeToolSchemas(tools, true, marks);
	QStringList names;
	for (const QJsonValue& value : encoded)
		names.append(value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString());
	QCOMPARE(names, QStringList({ QStringLiteral("tool_01"), QStringLiteral("tool_00") }));

	const QJsonObject firstMeta = metadataOf(encodedFunction(encoded, QStringLiteral("tool_00")));
	const QJsonObject firstProps = firstMeta.value(QStringLiteral("properties")).toObject();
	QVERIFY(firstProps.value(QStringLiteral("constraints")).toObject()
		.value(QStringLiteral("description")).isString());
	QVERIFY(!firstProps.value(QStringLiteral("Intent")).toObject().contains(QStringLiteral("description")));
	const QString tagsDescription = firstProps.value(QStringLiteral("tags")).toObject()
		.value(QStringLiteral("description")).toString();
	QVERIFY(tagsDescription.contains(QStringLiteral("save")));
	QVERIFY(!tagsDescription.contains(QStringLiteral("getDef")));

	const QJsonObject secondMeta = metadataOf(encodedFunction(encoded, QStringLiteral("tool_01")));
	QVERIFY(secondMeta.value(QStringLiteral("properties")).toObject()
		.value(QStringLiteral("Intent")).toObject().value(QStringLiteral("description")).isString());
}

void TestSchemaDisplay::kernelWeightedRequestCarriesMarksAndOrder()
{
	auto model = std::make_shared<CaptureModel>();
	UlinCoreKernel kernel;
	kernel.setModel(model);
	UlinCoreKernel::Options options = kernel.options();
	options.schemaIntuition.mode = Intuition::SchemaIntuitionMode::Weighted;
	kernel.setOptions(options);
	kernel.run(QStringLiteral(
		R"(/it schema_capture {} -> {tags:["save"],generationMode:"snapshot",prompt:"capture"})"));
	QTRY_COMPARE(model->requests.size(), 1);
	const ModelRequest request = model->requests.first();
	kernel.cancel();
	QVERIFY(request.fullToolMetadata);
	QVERIFY(request.tools.size() > 2);
	QVERIFY(!request.schemaIntuition.isEmpty());
	QVERIFY(request.schemaIntuition.value(QStringLiteral("intent")).metadata.size()
		== Intuition::schemaMetadataItemKeys().size());
	QCOMPARE(orderByMarks(request.tools, request.schemaIntuition).size(), request.tools.size());
	bool sawFullGroup = false;
	bool sawSimpleGroup = false;
	for (const auto& mark : request.schemaIntuition) {
		for (const auto& item : mark.metadata) {
			if (item.expose) sawFullGroup = true;
			else sawSimpleGroup = true;
		}
	}
	QVERIFY(sawFullGroup);
	QVERIFY(sawSimpleGroup);
}
