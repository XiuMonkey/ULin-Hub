#include "TestSchemaIntuition.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

using namespace UlinCore;

namespace
{
QJsonObject simpleTool(const QString& name, bool dedicatedMetadata = false)
{
	QJsonObject properties{
		{ QStringLiteral("path"), QJsonObject{{ QStringLiteral("type"), QStringLiteral("string") }} }
	};
	if (dedicatedMetadata) {
		properties.insert(QLatin1String(Protocol::kMetadataKey),
			QJsonObject{{ QStringLiteral("type"), QStringLiteral("object") }});
	}
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("function") },
		{ QStringLiteral("function"), QJsonObject{
			{ QStringLiteral("name"), name },
			{ QStringLiteral("description"), QStringLiteral("Business tool ") + name },
			{ QStringLiteral("parameters"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("properties"), properties }
			} }
		} }
	};
}

QJsonArray simpleTools(const QStringList& names)
{
	QJsonArray result;
	for (const QString& name : names)
		result.append(simpleTool(name));
	return result;
}

QJsonArray builtinTools()
{
	return simpleTools({ QStringLiteral("read_file"), QStringLiteral("list_dir"),
		QStringLiteral("write_file"), QStringLiteral("search_text"), QStringLiteral("null"),
		QStringLiteral("output"), QStringLiteral("terminal"), QStringLiteral("web_search"),
		QStringLiteral("ask"), QStringLiteral("intent") });
}

Intuition::SchemaIntuitionConfig weightedConfig()
{
	Intuition::SchemaIntuitionConfig config;
	config.level = Intuition::SchemaIntuitionLevel::L2Weighted;
	return config;
}

int fullCount(const Intuition::SchemaIntuitionMarks& marks, const QString& key)
{
	int count = 0;
	for (const auto& mark : marks) {
		if (mark.metadata.value(key).expose)
			++count;
	}
	return count;
}

QJsonObject metadataForItem(const QString& key)
{
	if (key == QStringLiteral("Intent"))
		return QJsonObject{{ QStringLiteral("Intent"), QJsonObject{{ QStringLiteral("name"), QStringLiteral("x") }} }};
	if (key == QStringLiteral("defConst"))
		return QJsonObject{{ QStringLiteral("defConst"), QJsonArray{QJsonObject{{ QStringLiteral("name"), QStringLiteral("c") }}} }};
	if (key == QStringLiteral("defVar"))
		return QJsonObject{{ QStringLiteral("defVar"), QJsonArray{QJsonObject{{ QStringLiteral("name"), QStringLiteral("v") }}} }};
	if (key == QStringLiteral("constraints"))
		return QJsonObject{{ QStringLiteral("constraints"), QJsonArray{QStringLiteral("x")} }};
	if (key.startsWith(QStringLiteral("tags.")))
		return QJsonObject{{ QStringLiteral("tags"), QJsonArray{key.mid(5)} }};
	return {};
}

class SchemaIntuitionCaptureModel final : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;
	QString name() const override { return QStringLiteral("schema-intuition-capture"); }
	void start(const ModelRequest& request, const ModelCallbacks&) override { requests.append(request); }
	void cancel() override {}
};
}

void TestSchemaIntuition::weightedExposureUsesBaseWeightsAndQuota()
{
	Intuition::UlinCoreSchemaIntuition intuition;
	QVERIFY(intuition.baseWeight(QStringLiteral("write_file"), QStringLiteral("constraints"))
		> intuition.baseWeight(QStringLiteral("read_file"), QStringLiteral("constraints")));
	QCOMPARE(intuition.baseWeight(QStringLiteral("custom_x"), QStringLiteral("Intent")), 0.8);
	QVERIFY(intuition.baseWeight(QStringLiteral("intent"), Intuition::schemaTagMetadataKey(QStringLiteral("save")))
		> intuition.baseWeight(QStringLiteral("intent"), Intuition::schemaTagMetadataKey(QStringLiteral("defineOnly"))));

	const QJsonArray tools = builtinTools();
	QString error;
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	const auto& marks = intuition.marks();
	QCOMPARE(marks.size(), tools.size());
	int totalFull = 0;
	for (const QString& key : Intuition::schemaMetadataItemKeys()) {
		const int count = fullCount(marks, key);
		QVERIFY(count >= 0 && count <= tools.size());
		QCOMPARE(intuition.exposureRatios().value(key), double(count) / tools.size());
		totalFull += count;
	}
	QCOMPARE(totalFull, (tools.size() * Intuition::schemaMetadataItemKeys().size() + 1) / 2);
	QVERIFY(!intuition.lastOrder().isEmpty());
	// 高需求元数据可以满额，低需求项只得到较少的完整暴露。
	QVERIFY(intuition.exposureRatios().value(QStringLiteral("constraints"))
		> intuition.exposureRatios().value(Intuition::schemaTagMetadataKey(QStringLiteral("defineOnly"))));
}

void TestSchemaIntuition::tagsAreWeightedAndObservedIndividually()
{
	const QJsonArray tools = simpleTools({ QStringLiteral("intent"), QStringLiteral("write_file") });
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	const auto save = Intuition::schemaTagMetadataKey(QStringLiteral("save"));
	const auto defineOnly = Intuition::schemaTagMetadataKey(QStringLiteral("defineOnly"));
	QVERIFY(intuition.marks().value(QStringLiteral("intent")).metadata.contains(save));
	QVERIFY(intuition.marks().value(QStringLiteral("intent")).metadata.contains(defineOnly));
	QVERIFY(intuition.marks().value(QStringLiteral("intent")).metadata.value(save).expose);
	QVERIFY(!intuition.marks().value(QStringLiteral("intent")).metadata.value(defineOnly).expose);

	QVERIFY(intuition.observeSuccessfulUse(QStringLiteral("write_file"),
		QJsonObject{{ QStringLiteral("tags"), QJsonArray{QStringLiteral("save")}}}, 0, &error));
	QCOMPARE(intuition.globalFamiliarity().value(save), 1.0);
	QVERIFY(!intuition.globalFamiliarity().contains(defineOnly));
	const Intuition::SchemaMetadataUsageStats stats = intuition.usageStats()
		.value(QStringLiteral("write_file")).value(defineOnly);
	QCOMPARE(stats.fullSeen + stats.simplifiedSeen, 1);
}

void TestSchemaIntuition::familiarityLowersExposureAndDecays()
{
	const QJsonArray tools = builtinTools();
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	const QString save = Intuition::schemaTagMetadataKey(QStringLiteral("save"));
	const double beforeWeight = intuition.effectiveWeight(QStringLiteral("write_file"), save);
	const double beforeRatio = intuition.exposureRatios().value(save);
	const QJsonObject metadata{{ QStringLiteral("tags"), QJsonArray{QStringLiteral("save")}} };
	for (int i = 0; i < 5; ++i) {
		QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"),
			metadata, 0, &error), qPrintable(error));
	}
	QCOMPARE(intuition.globalFamiliarity().value(save), 5.0);
	QCOMPARE(intuition.effectiveWeight(QStringLiteral("write_file"), save), beforeWeight);
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	QVERIFY(intuition.exposureRatios().value(save) < beforeRatio);

	QVERIFY2(intuition.refresh(tools, weightedConfig(), 2000, &error), qPrintable(error));
	const double half = intuition.globalFamiliarity().value(save);
	QVERIFY(half > 3.0 && half < 4.0);
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	QVERIFY(intuition.globalFamiliarity().isEmpty());
	QCOMPARE(intuition.exposureRatios().value(save), beforeRatio);
}

void TestSchemaIntuition::gentleFamiliarityRequiresRepeatedUse()
{
	const QJsonArray tools = builtinTools();
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.familiarityGrace = 1.0;
	config.familiarityDiscount = 0.12;
	config.familiarityHalfLifeTokens = 6000.0;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	const QString save = Intuition::schemaTagMetadataKey(QStringLiteral("save"));
	const double beforeWeight = intuition.effectiveWeight(QStringLiteral("write_file"), save);
	const double beforeRatio = intuition.exposureRatios().value(save);
	const QJsonObject metadata{{ QStringLiteral("tags"), QJsonArray{QStringLiteral("save")}} };
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QCOMPARE(intuition.exposureRatios().value(save), beforeRatio);
	// 一次未填写该元数据的成功调用会中断连续次数：即使总 familiarity 已 >= 2，也不降暴露比。
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), QJsonObject{}, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QCOMPARE(intuition.exposureRatios().value(save), beforeRatio);
	QCOMPARE(intuition.effectiveWeight(QStringLiteral("write_file"), save), beforeWeight);
	// 连续第 2 次成功使用后，才轻微降低该元数据的暴露比；权重不变。
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QVERIFY(intuition.exposureRatios().value(save) < beforeRatio);
	QCOMPARE(intuition.effectiveWeight(QStringLiteral("write_file"), save), beforeWeight);
}

void TestSchemaIntuition::familiarityCanBeDisabled()
{
	const QJsonArray tools = builtinTools();
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.familiarityEnabled = false;
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	const QString save = Intuition::schemaTagMetadataKey(QStringLiteral("save"));
	const double beforeWeight = intuition.effectiveWeight(QStringLiteral("write_file"), save);
	const double beforeRatio = intuition.exposureRatios().value(save);
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"),
		QJsonObject{{ QStringLiteral("tags"), QJsonArray{QStringLiteral("save")}}}, 0, &error),
		qPrintable(error));
	QVERIFY(intuition.globalFamiliarity().isEmpty());
	QCOMPARE(intuition.effectiveWeight(QStringLiteral("write_file"), save), beforeWeight);
	const auto stats = intuition.usageStats().value(QStringLiteral("write_file")).value(save);
	QCOMPARE(stats.fullSeen + stats.simplifiedSeen, 1);
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QCOMPARE(intuition.exposureRatios().value(save), beforeRatio);
}

void TestSchemaIntuition::reorderCanBeDisabled()
{
	const QJsonArray tools = builtinTools();
	QStringList originalNames;
	for (const QJsonValue& value : tools)
		originalNames.append(value.toObject().value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString());
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.reorderEnabled = false;
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QCOMPARE(intuition.lastOrder(), originalNames);
	for (int i = 0; i < originalNames.size(); ++i)
		QCOMPARE(intuition.marks().value(originalNames.at(i)).order, i);
}

void TestSchemaIntuition::fixedExposureRatioOverridesWeightedQuota()
{
	const QJsonArray tools = builtinTools();
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.reorderEnabled = false;
	config.fixedExposureRatio = 0.5;
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	for (const QString& key : Intuition::schemaMetadataItemKeys()) {
		QCOMPARE(intuition.exposureRatios().value(key), 0.5);
		QCOMPARE(fullCount(intuition.marks(), key), 5);
	}
}

void TestSchemaIntuition::customWeightsLearnFromFullExposureSuccesses()
{
	const QJsonArray tools = simpleTools({ QStringLiteral("custom_a"), QStringLiteral("custom_b"),
		QStringLiteral("custom_c"), QStringLiteral("custom_d") });
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	const Intuition::SchemaIntuitionMark mark = intuition.marks().value(QStringLiteral("custom_a"));
	QString usedKey;
	QString unusedKey;
	QString simplifiedKey;
	for (const QString& key : Intuition::schemaMetadataItemKeys()) {
		const bool exposed = mark.metadata.value(key).expose;
		if (exposed && usedKey.isEmpty())
			usedKey = key;
		else if (exposed && unusedKey.isEmpty())
			unusedKey = key;
		else if (!exposed && simplifiedKey.isEmpty())
			simplifiedKey = key;
	}
	QVERIFY(!usedKey.isEmpty());
	QVERIFY(!unusedKey.isEmpty());
	QVERIFY(!simplifiedKey.isEmpty());
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("custom_a"), metadataForItem(usedKey), 0, &error),
		qPrintable(error));

	const auto& weights = intuition.baseWeights().value(QStringLiteral("custom_a"));
	QVERIFY(weights.contains(usedKey));
	QVERIFY(weights.contains(unusedKey));
	QCOMPARE(weights.value(usedKey), (4.0 * 0.8 + 1.0) / 5.0);
	QCOMPARE(weights.value(unusedKey), (4.0 * 0.8) / 5.0);
	QCOMPARE(weights.value(simplifiedKey, 0.8), 0.8);
	const auto& stats = intuition.usageStats().value(QStringLiteral("custom_a"));
	QCOMPARE(stats.value(usedKey).fullSeen, 1);
	QCOMPARE(stats.value(usedKey).fullFilled, 1);
	QCOMPARE(stats.value(unusedKey).fullFilled, 0);
	QCOMPARE(stats.value(simplifiedKey).simplifiedSeen, 1);
	QCOMPARE(stats.value(simplifiedKey).simplifiedFilled, 0);
}

void TestSchemaIntuition::marksWeightsAndFamiliarityPersistSeparately()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	const QString path = dir.filePath(QStringLiteral("schema-intuition.json"));
	const QJsonArray tools = simpleTools({ QStringLiteral("custom_a"), QStringLiteral("read_file"),
		QStringLiteral("write_file") });
	Intuition::UlinCoreSchemaIntuition intuition(path);
	QString error;
	QVERIFY2(intuition.refresh(tools, weightedConfig(), 0, &error), qPrintable(error));
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("custom_a"),
		QJsonObject{{ QStringLiteral("constraints"), QJsonArray{QStringLiteral("x")}}}, 0, &error),
		qPrintable(error));

	Intuition::UlinCoreSchemaIntuition loaded(path);
	QVERIFY2(loaded.load(&error), qPrintable(error));
	QCOMPARE(loaded.marks().size(), intuition.marks().size());
	QCOMPARE(loaded.lastOrder(), intuition.lastOrder());
	QCOMPARE(loaded.globalFamiliarity(), intuition.globalFamiliarity());
	QCOMPARE(loaded.baseWeights(), intuition.baseWeights());
	QCOMPARE(loaded.usageStats().value(QStringLiteral("custom_a")).value(QStringLiteral("constraints")).fullSeen, 1);
	QCOMPARE(loaded.marks().value(QStringLiteral("custom_a")).metadata.size(),
		Intuition::schemaMetadataItemKeys().size());
	QVERIFY(QFile::exists(path));
	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QJsonObject document = QJsonDocument::fromJson(file.readAll()).object();
	QCOMPARE(document.value(QStringLiteral("version")).toInt(), 2);
	QVERIFY(document.value(QStringLiteral("marks")).toObject()
		.value(QStringLiteral("custom_a")).toObject()
		.value(QStringLiteral("metadata")).toObject().contains(QStringLiteral("tags.save")));
}

void TestSchemaIntuition::kernelPersistsMarksWithoutChangingIntent()
{
	QTemporaryDir dir;
	QVERIFY(dir.isValid());
	auto model = std::make_shared<SchemaIntuitionCaptureModel>();
	UlinCoreKernel kernel;
	kernel.setModel(model);
	UlinCoreKernel::Options options = kernel.options();
	options.schemaIntuition.level = Intuition::SchemaIntuitionLevel::L2Weighted;
	kernel.setOptions(options);
	kernel.setIntentsPath(dir.filePath(QStringLiteral("intents.json")));
	kernel.setSchemaIntuitionPath(dir.filePath(QStringLiteral("schema-intuition.json")));
	kernel.run(QStringLiteral("hello"));
	QTRY_COMPARE(model->requests.size(), 1);
	const ModelRequest request = model->requests.first();
	kernel.cancel();

	QVERIFY(request.tools.size() > 2);
	QVERIFY(!request.schemaIntuition.isEmpty());
	const Intuition::SchemaIntuitionMark intent = request.schemaIntuition.value(QStringLiteral("intent"));
	QCOMPARE(intent.metadata.size(), Intuition::schemaMetadataItemKeys().size());
	for (const QString& key : Intuition::schemaMetadataItemKeys())
		QVERIFY(intent.metadata.contains(key));
	for (const Intent& definition : kernel.intents().all())
		QVERIFY(!definition.toJson().contains(QStringLiteral("schemaIntuition")));
	QFile markFile(dir.filePath(QStringLiteral("schema-intuition.json")));
	QVERIFY(markFile.exists());
}
