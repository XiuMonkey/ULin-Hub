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

#include <cmath>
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
	config.mode = Intuition::SchemaIntuitionMode::Weighted;

	// 测试基线显式使用旧的平缓参数，不依赖产品的稳定默认档。
	config.familiarityDiscount = 0.12;
	config.familiarityHalfLifeTokens = 6000.0;
	config.familiarityGrace = 1.0;
	config.familiarityResetStreakOnNonUse = true;
	config.familiarityMaxLogDiscount = 1e9;
	config.exposureBudgetRatio = 0.5;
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
	const Intuition::SchemaIntuitionDiagnostics& diagnostics = intuition.diagnostics();
	QVERIFY(diagnostics.familiarityThresholdHits >= 1);
	QVERIFY(diagnostics.familiarityReducedItems >= 1);
	QVERIFY(diagnostics.familiaritySlotsRemoved >= 1);
	QVERIFY(diagnostics.reducedByItem.value(save) >= 1);
	QVERIFY(diagnostics.maxStreak >= 2);
}

void TestSchemaIntuition::optimizedFamiliarityIgnoresUnrelatedCallsAndCaps()
{
	const QJsonArray tools = builtinTools();
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.familiarityDiscount = 0.15;
	config.familiarityHalfLifeTokens = 6000.0;
	config.familiarityGrace = 1.0;
	config.familiarityResetStreakOnNonUse = false;
	config.familiarityMaxLogDiscount = 0.6931471805599453;
	Intuition::UlinCoreSchemaIntuition intuition;
	QString error;
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	const QString save = Intuition::schemaTagMetadataKey(QStringLiteral("save"));
	const double beforeRatio = intuition.exposureRatios().value(save);
	const QJsonObject metadata{{ QStringLiteral("tags"), QJsonArray{QStringLiteral("save")}} };
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
		qPrintable(error));

	// optimized 下，无关的成功调用不会清零该项的连续使用次数。
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("read_file"), QJsonObject{}, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
		qPrintable(error));
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	QVERIFY(intuition.exposureRatios().value(save) < beforeRatio);
	QVERIFY(intuition.diagnostics().familiarityReducedItems >= 1);

	for (int i = 0; i < 30; ++i) {
		QVERIFY2(intuition.observeSuccessfulUse(QStringLiteral("write_file"), metadata, 0, &error),
			qPrintable(error));
	}
	QVERIFY2(intuition.refresh(tools, config, 0, &error), qPrintable(error));
	const double cappedRatio = intuition.exposureRatios().value(save);

	// 熟悉度影响有上限：最多把约一半的完整名额拿掉，不会把该项压到零。
	QVERIFY(cappedRatio > 0.0);
	QVERIFY(cappedRatio < beforeRatio);
	QVERIFY(cappedRatio >= beforeRatio * 0.4);
}

void TestSchemaIntuition::exposureBudgetCanBeTightened()
{
	const QJsonArray tools = builtinTools();
	auto countFull = [](const Intuition::UlinCoreSchemaIntuition& intuition, int* total) {
		int full = 0;
		*total = 0;
		for (auto intent = intuition.marks().constBegin(); intent != intuition.marks().constEnd(); ++intent) {
			for (auto item = intent->metadata.constBegin(); item != intent->metadata.constEnd(); ++item) {
				++*total;
				if (item->expose)
					++full;
			}
		}
		return full;
	};
	Intuition::SchemaIntuitionConfig config = weightedConfig();
	config.familiarityEnabled = false;
	Intuition::UlinCoreSchemaIntuition half;
	QString error;
	QVERIFY2(half.refresh(tools, config, 0, &error), qPrintable(error));
	int total = 0;
	const int fullAtHalf = countFull(half, &total);
	QVERIFY(total > 0);
	QCOMPARE(fullAtHalf, int(std::ceil(double(total) * 0.5)));

	config.exposureBudgetRatio = 0.4;
	Intuition::UlinCoreSchemaIntuition tighter;
	QVERIFY2(tighter.refresh(tools, config, 0, &error), qPrintable(error));
	int tighterTotal = 0;
	const int fullAtForty = countFull(tighter, &tighterTotal);
	QCOMPARE(tighterTotal, total);
	QCOMPARE(fullAtForty, int(std::ceil(double(total) * 0.4)));
	QVERIFY(fullAtForty < fullAtHalf);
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
	QCOMPARE(loaded.consecutiveStreaks(), intuition.consecutiveStreaks());
	QCOMPARE(loaded.diagnostics().refreshes, intuition.diagnostics().refreshes);
	QCOMPARE(loaded.diagnostics().weightedRefreshes, intuition.diagnostics().weightedRefreshes);
	QCOMPARE(loaded.diagnostics().familiarityThresholdHits, intuition.diagnostics().familiarityThresholdHits);
	QCOMPARE(loaded.diagnostics().familiarityReducedItems, intuition.diagnostics().familiarityReducedItems);
	QCOMPARE(loaded.diagnostics().reducedByItem, intuition.diagnostics().reducedByItem);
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
	options.schemaIntuition.mode = Intuition::SchemaIntuitionMode::Weighted;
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

void TestSchemaIntuition::familiarityStrengthMapsToOptimizationProfiles()
{
	const Intuition::SchemaIntuitionConfig off = Intuition::schemaIntuitionConfigForStrength(0.0);
	QVERIFY(!off.familiarityEnabled);
	QCOMPARE(off.exposureBudgetRatio, 0.5);

	const Intuition::SchemaIntuitionConfig first = Intuition::schemaIntuitionConfigForStrength(0.5);
	QVERIFY(first.familiarityEnabled);
	QVERIFY(std::abs(first.familiarityDiscount - 0.15) < 1e-12);
	QCOMPARE(first.familiarityHalfLifeTokens, 6000.0);
	QCOMPARE(first.familiarityGrace, 1.0);
	QVERIFY(!first.familiarityResetStreakOnNonUse);
	QVERIFY(std::abs(first.familiarityMaxLogDiscount - 0.6931471805599453) < 1e-12);
	QCOMPARE(first.exposureBudgetRatio, 0.5);

	const Intuition::SchemaIntuitionConfig second = Intuition::schemaIntuitionConfigForStrength(1.0);
	QVERIFY(second.familiarityEnabled);
	QVERIFY(std::abs(second.familiarityDiscount - 0.20) < 1e-12);
	QCOMPARE(second.familiarityHalfLifeTokens, 12000.0);
	QVERIFY(std::abs(second.familiarityMaxLogDiscount - 0.916290731874155) < 1e-12);
	QCOMPARE(second.exposureBudgetRatio, 0.4);

	const Intuition::SchemaIntuitionConfig mid = Intuition::schemaIntuitionConfigForStrength(0.75);
	QVERIFY(mid.familiarityEnabled);
	QVERIFY(mid.familiarityDiscount > first.familiarityDiscount && mid.familiarityDiscount < second.familiarityDiscount);
	QVERIFY(mid.familiarityHalfLifeTokens > first.familiarityHalfLifeTokens && mid.familiarityHalfLifeTokens < second.familiarityHalfLifeTokens);
	QVERIFY(mid.exposureBudgetRatio < first.exposureBudgetRatio && mid.exposureBudgetRatio > second.exposureBudgetRatio);
}
