#include "common/agent/ulincore/intuition/SchemaIntuition.h"

#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QSaveFile>

#include <algorithm>
#include <cmath>
#include <limits>

namespace UlinCore::Intuition
{
SchemaIntuitionConfig schemaIntuitionConfigForStrength(double familiarityStrength)
{
	const double strength = std::min(1.0, std::max(0.0, familiarityStrength));
	SchemaIntuitionConfig config;
	config.familiarityEnabled = strength > 0.0;
	config.familiarityGrace = 1.0;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	config.familiarityResetStreakOnNonUse = false;
#endif
	config.familiarityDiscount = 0.10 + 0.10 * strength;
	config.familiarityHalfLifeTokens = 12000.0 * strength;
	constexpr double kLn2 = 0.6931471805599453;
	constexpr double kLn25 = 0.916290731874155;
	if (strength <= 0.5) {
		config.familiarityMaxLogDiscount = strength * 2.0 * kLn2;
		config.exposureBudgetRatio = 0.5;
	} else {
		const double between = (strength - 0.5) * 2.0;
		config.familiarityMaxLogDiscount = kLn2 + between * (kLn25 - kLn2);
		config.exposureBudgetRatio = 0.5 - between * 0.1;
	}
	return config;
}

namespace
{
constexpr double kCustomInitialBaseWeight = 0.8;
constexpr double kBasePriorStrength = 4.0;

QStringList tagNames()
{
	return { QStringLiteral("save"), QStringLiteral("defineOnly"), QStringLiteral("generateOnly"),
		QStringLiteral("genSkill"), QStringLiteral("rawGen"), QStringLiteral("getDef"),
		QStringLiteral("asPrompt"), QStringLiteral("asSkill"), QStringLiteral("withSkill") };
}

QHash<QString, QHash<QString, double>> builtinWeights()
{
	QHash<QString, QHash<QString, double>> table;
	auto tagsWith = [](double value) {
		QHash<QString, double> result;
		for (const QString& tag : tagNames())
			result.insert(schemaTagMetadataKey(tag), value);
		return result;
	};
	auto add = [&](const QString& name, double intent, double defConst, double defVar,
		double constraints, double tags = 0.05) {
		QHash<QString, double> weights = tagsWith(tags);
		weights.insert(QStringLiteral("Intent"), intent);
		weights.insert(QStringLiteral("defConst"), defConst);
		weights.insert(QStringLiteral("defVar"), defVar);
		weights.insert(QStringLiteral("constraints"), constraints);
		table.insert(name, weights);
	};
	// 内置工具按其对公共元数据的实际用途给基权：普通读取/写入偏 value 与条件；
	// 写文件/终端重度依赖约束；null 只用于 defConst/defVar；统一入口 intent 偏 authoring。
	add(QStringLiteral("read_file"), 0.05, 0.05, 0.80, 0.45);
	add(QStringLiteral("list_dir"), 0.05, 0.05, 0.65, 0.40);
	add(QStringLiteral("write_file"), 0.05, 0.10, 0.65, 1.00);
	add(QStringLiteral("search_text"), 0.05, 0.05, 0.65, 0.40);
	add(QStringLiteral("null"), 0.05, 1.00, 1.00, 0.05);
	add(QStringLiteral("output"), 0.05, 0.10, 0.80, 0.70);
	add(QStringLiteral("terminal"), 0.05, 0.05, 0.50, 1.00);
	add(QStringLiteral("web_search"), 0.05, 0.05, 0.65, 0.45);
	add(QStringLiteral("ask"), 0.05, 0.05, 0.55, 0.40);

	// synthetic 的 intent 统一入口是 authoring/investigation 入口：各类元数据需求都高，
	// 每个标签仍按自己的用途单独赋权（不是把 tags 当整体）。
	add(QStringLiteral("intent"), 1.00, 1.00, 1.00, 0.90, 0.05);
	QHash<QString, double>& intentWeights = table[QStringLiteral("intent")];
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("save")), 1.00);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("defineOnly")), 0.60);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("generateOnly")), 0.55);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("genSkill")), 0.65);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("rawGen")), 0.75);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("getDef")), 0.85);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("asPrompt")), 0.70);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("asSkill")), 0.70);
	intentWeights.insert(schemaTagMetadataKey(QStringLiteral("withSkill")), 0.65);
	return table;
}

bool readBool(const QJsonObject& object, const QString& key, bool defaultValue, bool* value)
{
	const QJsonValue raw = object.value(key);
	if (raw.isUndefined()) {
		*value = defaultValue;
		return true;
	}
	if (!raw.isBool())
		return false;
	*value = raw.toBool();
	return true;
}

}

QString schemaTagMetadataKey(const QString& tag)
{
	return QStringLiteral("tags.") + tag;
}

QStringList schemaMetadataItemKeys()
{
	QStringList keys{
		QStringLiteral("Intent"), QStringLiteral("defConst"),
		QStringLiteral("defVar"), QStringLiteral("constraints")
	};
	for (const QString& tag : tagNames())
		keys.append(schemaTagMetadataKey(tag));
	return keys;
}

bool isBuiltinSchemaIntuitionIntent(const QString& intentName)
{
	static const QStringList names{
		QStringLiteral("read_file"), QStringLiteral("list_dir"), QStringLiteral("write_file"),
		QStringLiteral("search_text"), QStringLiteral("null"), QStringLiteral("output"),
		QStringLiteral("terminal"), QStringLiteral("web_search"), QStringLiteral("ask"),
		QStringLiteral("intent")
	};
	return names.contains(intentName);
}

UlinCoreSchemaIntuition::UlinCoreSchemaIntuition(QString filePath)
	: m_filePath(std::move(filePath))
{
}

void UlinCoreSchemaIntuition::setFilePath(const QString& filePath)
{
	m_filePath = filePath;
}

void UlinCoreSchemaIntuition::clear()
{
	m_marks.clear();
	m_order.clear();
	m_exposureRatios.clear();
	m_globalFamiliarity.clear();
	m_familiarityStreak.clear();
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	m_diagnostics = SchemaIntuitionDiagnostics();
#endif
	m_familiarityTokenAnchor = 0;
	m_baseWeights.clear();
	m_usage.clear();
}

bool UlinCoreSchemaIntuition::load(QString* error)
{
	clear();
	if (m_filePath.isEmpty())
		return true;
	QFile file(m_filePath);
	if (!file.exists())
		return true;
	if (!file.open(QIODevice::ReadOnly)) {
		if (error)
			*error = QStringLiteral("cannot open schema intuition marks: %1").arg(m_filePath);
		return false;
	}
	QJsonParseError parseError;
	const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
		if (error)
			*error = QStringLiteral("invalid schema intuition marks %1: %2")
				.arg(m_filePath, parseError.errorString());
		return false;
	}
	const QJsonObject root = document.object();
	const int version = root.value(QStringLiteral("version")).toInt(1);
	if (version < 1 || version > 2) {
		if (error)
			*error = QStringLiteral("unsupported schema intuition marks version in %1").arg(m_filePath);
		return false;
	}
	if (version == 1) {
		// v1 只有旧的 intent 级 full/simplified 标记；缺少基权/熟悉度，重新起算。
		return true;
	}

	const QJsonObject storedMarks = root.value(QStringLiteral("marks")).toObject();
	for (auto it = storedMarks.constBegin(); it != storedMarks.constEnd(); ++it) {
		if (!it.value().isObject()) {
			if (error)
				*error = QStringLiteral("invalid schema intuition mark for %1: expected object").arg(it.key());
			clear();
			return false;
		}
		const QJsonObject object = it.value().toObject();
		SchemaIntuitionMark mark;
		if (!readBool(object, QStringLiteral("expose"), true, &mark.expose)) {
			if (error)
				*error = QStringLiteral("invalid schema intuition mark for %1: expose must be boolean").arg(it.key());
			clear();
			return false;
		}
		mark.order = object.value(QStringLiteral("order")).toInt(-1);
		const QJsonObject metadata = object.value(QStringLiteral("metadata")).toObject();
		for (auto md = metadata.constBegin(); md != metadata.constEnd(); ++md) {
			if (!md.value().isObject())
				continue;
			const QJsonObject mdObject = md.value().toObject();
			SchemaMetadataMark metadataMark;
			if (!readBool(mdObject, QStringLiteral("expose"), true, &metadataMark.expose))
				continue;
			const QJsonValue reference = mdObject.value(QStringLiteral("metadataReference"));
			if (reference.isString())
				metadataMark.metadataReference = reference.toString();
			mark.metadata.insert(md.key(), metadataMark);
		}
		m_marks.insert(it.key(), mark);
	}

	const QJsonObject storedWeights = root.value(QStringLiteral("baseWeights")).toObject();
	for (auto intent = storedWeights.constBegin(); intent != storedWeights.constEnd(); ++intent) {
		if (!intent.value().isObject())
			continue;
		const QJsonObject weights = intent.value().toObject();
		for (auto it = weights.constBegin(); it != weights.constEnd(); ++it) {
			if (it.value().isDouble())
				m_baseWeights[intent.key()].insert(it.key(), it.value().toDouble());
		}
	}
	const QJsonObject familiarity = root.value(QStringLiteral("familiarity")).toObject();
	for (auto it = familiarity.constBegin(); it != familiarity.constEnd(); ++it) {
		if (it.value().isDouble())
			m_globalFamiliarity.insert(it.key(), it.value().toDouble());
	}
	const QJsonObject streaks = root.value(QStringLiteral("familiarityStreak")).toObject();
	for (auto it = streaks.constBegin(); it != streaks.constEnd(); ++it) {
		const int streak = it.value().toInt(0);
		if (streak > 0)
			m_familiarityStreak.insert(it.key(), streak);
	}
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	const QJsonObject diagnostics = root.value(QStringLiteral("diagnostics")).toObject();
	m_diagnostics.refreshes = diagnostics.value(QStringLiteral("refreshes")).toInt(0);
	m_diagnostics.weightedRefreshes = diagnostics.value(QStringLiteral("weightedRefreshes")).toInt(0);
	m_diagnostics.familiarityThresholdHits = diagnostics.value(QStringLiteral("familiarityThresholdHits")).toInt(0);
	m_diagnostics.familiarityReducedItems = diagnostics.value(QStringLiteral("familiarityReducedItems")).toInt(0);
	m_diagnostics.familiaritySlotsRemoved = diagnostics.value(QStringLiteral("familiaritySlotsRemoved")).toInt(0);
	m_diagnostics.maxStreak = diagnostics.value(QStringLiteral("maxStreak")).toInt(0);
	const QJsonObject reducedByItem = diagnostics.value(QStringLiteral("reducedByItem")).toObject();
	for (auto it = reducedByItem.constBegin(); it != reducedByItem.constEnd(); ++it)
		m_diagnostics.reducedByItem.insert(it.key(), it.value().toInt(0));
#endif
	m_familiarityTokenAnchor = root.value(QStringLiteral("familiarityTokenAnchor")).toInt(0);
	m_order.clear();
	for (const QJsonValue& value : root.value(QStringLiteral("order")).toArray()) {
		if (value.isString())
			m_order.append(value.toString());
	}

	const QJsonObject usage = root.value(QStringLiteral("usage")).toObject();
	for (auto intent = usage.constBegin(); intent != usage.constEnd(); ++intent) {
		if (!intent.value().isObject())
			continue;
		const QJsonObject items = intent.value().toObject();
		for (auto it = items.constBegin(); it != items.constEnd(); ++it) {
			if (!it.value().isObject())
				continue;
			const QJsonObject object = it.value().toObject();
			SchemaMetadataUsageStats stats;
			stats.fullFilled = object.value(QStringLiteral("fullFilled")).toInt(0);
			stats.fullSeen = object.value(QStringLiteral("fullSeen")).toInt(0);
			stats.simplifiedFilled = object.value(QStringLiteral("simplifiedFilled")).toInt(0);
			stats.simplifiedSeen = object.value(QStringLiteral("simplifiedSeen")).toInt(0);
			m_usage[intent.key()].insert(it.key(), stats);
		}
	}
	return true;
}

bool UlinCoreSchemaIntuition::save(QString* error) const
{
	if (m_filePath.isEmpty())
		return true;
	const QFileInfo info(m_filePath);
	if (!info.absoluteDir().exists() && !QDir().mkpath(info.absolutePath())) {
		if (error)
			*error = QStringLiteral("cannot create schema intuition marks dir: %1").arg(info.absolutePath());
		return false;
	}

	QJsonObject marksObject;
	QStringList intentNames = m_marks.keys();
	intentNames.sort();
	for (const QString& intentName : intentNames) {
		const SchemaIntuitionMark& mark = m_marks.value(intentName);
		QJsonObject metadata;
		QStringList metadataKeys = mark.metadata.keys();
		metadataKeys.sort();
		for (const QString& key : metadataKeys) {
			const SchemaMetadataMark& item = mark.metadata.value(key);
			QJsonObject object{{ QStringLiteral("expose"), item.expose }};
			if (!item.metadataReference.isEmpty())
				object.insert(QStringLiteral("metadataReference"), item.metadataReference);
			metadata.insert(key, object);
		}
		marksObject.insert(intentName, QJsonObject{
			{ QStringLiteral("expose"), mark.expose },
			{ QStringLiteral("order"), mark.order },
			{ QStringLiteral("metadata"), metadata }
		});
	}

	QJsonObject baseWeights;
	for (auto intent = m_baseWeights.constBegin(); intent != m_baseWeights.constEnd(); ++intent) {
		QJsonObject weights;
		for (auto it = intent.value().constBegin(); it != intent.value().constEnd(); ++it)
			weights.insert(it.key(), it.value());
		baseWeights.insert(intent.key(), weights);
	}
	QJsonObject familiarity;
	for (auto it = m_globalFamiliarity.constBegin(); it != m_globalFamiliarity.constEnd(); ++it)
		familiarity.insert(it.key(), it.value());
	QJsonObject familiarityStreak;
	for (auto it = m_familiarityStreak.constBegin(); it != m_familiarityStreak.constEnd(); ++it)
		familiarityStreak.insert(it.key(), it.value());
	QJsonObject usage;
	for (auto intent = m_usage.constBegin(); intent != m_usage.constEnd(); ++intent) {
		QJsonObject items;
		for (auto it = intent.value().constBegin(); it != intent.value().constEnd(); ++it) {
			const SchemaMetadataUsageStats& stats = it.value();
			items.insert(it.key(), QJsonObject{
				{ QStringLiteral("fullFilled"), stats.fullFilled },
				{ QStringLiteral("fullSeen"), stats.fullSeen },
				{ QStringLiteral("simplifiedFilled"), stats.simplifiedFilled },
				{ QStringLiteral("simplifiedSeen"), stats.simplifiedSeen }
			});
		}
		usage.insert(intent.key(), items);
	}
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	QJsonObject reducedByItem;
	for (auto it = m_diagnostics.reducedByItem.constBegin();
		it != m_diagnostics.reducedByItem.constEnd(); ++it)
		reducedByItem.insert(it.key(), it.value());
	const QJsonObject diagnostics{
		{ QStringLiteral("refreshes"), m_diagnostics.refreshes },
		{ QStringLiteral("weightedRefreshes"), m_diagnostics.weightedRefreshes },
		{ QStringLiteral("familiarityThresholdHits"), m_diagnostics.familiarityThresholdHits },
		{ QStringLiteral("familiarityReducedItems"), m_diagnostics.familiarityReducedItems },
		{ QStringLiteral("familiaritySlotsRemoved"), m_diagnostics.familiaritySlotsRemoved },
		{ QStringLiteral("maxStreak"), m_diagnostics.maxStreak },
		{ QStringLiteral("reducedByItem"), reducedByItem }
	};
#endif

	QJsonObject root{
		{ QStringLiteral("version"), 2 },
		{ QStringLiteral("marks"), marksObject },
		{ QStringLiteral("baseWeights"), baseWeights },
		{ QStringLiteral("familiarity"), familiarity },
		{ QStringLiteral("familiarityStreak"), familiarityStreak },
		{ QStringLiteral("familiarityTokenAnchor"), m_familiarityTokenAnchor },
		{ QStringLiteral("order"), QJsonArray::fromStringList(m_order) },
		{ QStringLiteral("usage"), usage }
	};
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	root.insert(QStringLiteral("diagnostics"), diagnostics);
#endif
	QSaveFile file(m_filePath);
	if (!file.open(QIODevice::WriteOnly)) {
		if (error)
			*error = QStringLiteral("cannot write schema intuition marks: %1").arg(m_filePath);
		return false;
	}
	const QByteArray contents = QJsonDocument(root).toJson(QJsonDocument::Indented);
	if (file.write(contents) != contents.size()) {
		if (error)
			*error = QStringLiteral("cannot write schema intuition marks %1: %2")
				.arg(m_filePath, file.errorString());
		file.cancelWriting();
		return false;
	}
	if (!file.commit()) {
		if (error)
			*error = QStringLiteral("cannot commit schema intuition marks %1: %2")
				.arg(m_filePath, file.errorString());
		return false;
	}
	return true;
}

double UlinCoreSchemaIntuition::baseWeight(const QString& intentName, const QString& item) const
{
	static const QHash<QString, QHash<QString, double>> builtins = builtinWeights();
	if (builtins.contains(intentName))
		return builtins.value(intentName).value(item, kCustomInitialBaseWeight);
	return m_baseWeights.value(intentName).value(item, kCustomInitialBaseWeight);
}

double UlinCoreSchemaIntuition::effectiveWeight(const QString& intentName, const QString& item) const
{
	// 权重只表示长期需求；熟悉度只调整暴露名额（ratio），不改 effectiveWeight。
	return baseWeight(intentName, item);
}

void UlinCoreSchemaIntuition::decayFamiliarity(int contextTokens)
{
	contextTokens = std::max(0, contextTokens);
	if (contextTokens < m_familiarityTokenAnchor) {
		// 会话清空/恢复后原先在上下文中的成功示例已经不可见，不再贡献熟悉度。
		m_globalFamiliarity.clear();
		m_familiarityStreak.clear();
	} else if (contextTokens > m_familiarityTokenAnchor) {
		const double distance = contextTokens - m_familiarityTokenAnchor;
		if (m_familiarityHalfLifeTokens <= 0.0)
			return;
		const double factor = std::pow(0.5, distance / m_familiarityHalfLifeTokens);
		for (auto it = m_globalFamiliarity.begin(); it != m_globalFamiliarity.end();) {
			it.value() *= factor;
			if (it.value() < 1e-6)
				it = m_globalFamiliarity.erase(it);
			else
				++it;
		}
	}
	m_familiarityTokenAnchor = contextTokens;
}

QStringList UlinCoreSchemaIntuition::metadataItemsUsed(const QJsonObject& metadata) const
{
	QStringList used;
	const auto hasArray = [&](const char* key) {
		const QJsonValue value = metadata.value(QLatin1String(key));
		return value.isArray() && !value.toArray().isEmpty();
	};
	if (metadata.value(QStringLiteral("Intent")).isObject()
		&& !metadata.value(QStringLiteral("Intent")).toObject().isEmpty())
		used.append(QStringLiteral("Intent"));
	if (hasArray("defConst"))
		used.append(QStringLiteral("defConst"));
	if (hasArray("defVar"))
		used.append(QStringLiteral("defVar"));
	if (hasArray("constraints"))
		used.append(QStringLiteral("constraints"));
	const QJsonArray tags = metadata.value(QStringLiteral("tags")).toArray();
	for (const QJsonValue& value : tags) {
		if (!value.isString())
			continue;
		const QString key = schemaTagMetadataKey(value.toString());
		if (schemaMetadataItemKeys().contains(key) && !used.contains(key))
			used.append(key);
	}
	return used;
}

bool UlinCoreSchemaIntuition::refresh(const QJsonArray& tools, const SchemaIntuitionConfig& config,
	int contextTokens, QString* error)
{
	m_familiarityEnabled = config.familiarityEnabled;
	m_familiarityDiscount = config.familiarityDiscount;
	m_familiarityHalfLifeTokens = config.familiarityHalfLifeTokens;
	m_familiarityGrace = config.familiarityGrace;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	m_familiarityResetStreakOnNonUse = config.familiarityResetStreakOnNonUse;
#endif
	m_familiarityMaxLogDiscount = config.familiarityMaxLogDiscount;
	if (m_familiarityEnabled)
		decayFamiliarity(contextTokens);
	m_order.clear();
	m_exposureRatios.clear();
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	++m_diagnostics.refreshes;
#endif

#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	if (config.mode != SchemaIntuitionMode::Weighted)
		return refreshAlternating(tools, config, error);
#endif
	if (!refreshWeighted(tools, config, error))
		return false;
	return save(error);
}

#ifdef ULINCORE_TEST_SCHEMA_VARIANTS  // 测试工程专用对照档；Release 不编译 Full/Alternating。
bool UlinCoreSchemaIntuition::refreshAlternating(const QJsonArray& tools,
	const SchemaIntuitionConfig& config, QString* error)
{
	QStringList eligible;
	QJsonArray names;
	for (const QJsonValue& value : tools) {
		const QJsonObject tool = value.toObject();
		const QString rawName = tool.value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		if (rawName.isEmpty())
			continue;
		names.append(rawName);
		if (Protocol::acceptsGeneratedMetadata(tool))
			eligible.append(rawName);
	}

	SchemaIntuitionMarks next;
	for (int i = 0; i < names.size(); ++i)
		next.insert(names.at(i).toString(), SchemaIntuitionMark());
	for (const QString& name : eligible) {
		SchemaIntuitionMark& mark = next[name];
		for (const QString& key : schemaMetadataItemKeys())
			mark.metadata.insert(key, SchemaMetadataMark());
	}
	if (config.mode == SchemaIntuitionMode::Alternating && eligible.size() > 1) {
		QVector<int> fullIndexes;
		for (int i = 0; i < eligible.size(); ++i) {
			const bool full = ((i % 2) == 0) == config.startWithFull;
			if (full)
				fullIndexes.append(i);
			SchemaIntuitionMark& mark = next[eligible.at(i)];
			for (auto it = mark.metadata.begin(); it != mark.metadata.end(); ++it)
				it.value().expose = full;
		}
		for (int i = 0; i < eligible.size(); ++i) {
			SchemaIntuitionMark& mark = next[eligible.at(i)];
			if (mark.metadata.isEmpty() || mark.metadata.constBegin().value().expose)
				continue;
			int best = -1;
			int bestDistance = std::numeric_limits<int>::max();
			for (int fullIndex : fullIndexes) {
				const int distance = std::abs(fullIndex - i);
				if (distance < bestDistance || (distance == bestDistance && fullIndex < i && best > i)) {
					bestDistance = distance;
					best = fullIndex;
				}
			}
			if (best >= 0) {
				for (auto it = mark.metadata.begin(); it != mark.metadata.end(); ++it)
					it.value().metadataReference = Protocol::wireName(eligible.at(best));
			}
		}
	}
	for (int i = 0; i < names.size(); ++i)
		next[names.at(i).toString()].order = i;
	for (const QJsonValue& value : names)
		m_order.append(value.toString());
	const double ratio = eligible.isEmpty() ? 0.0 : 1.0;
	if (config.mode == SchemaIntuitionMode::Alternating && eligible.size() > 1) {
		for (const QString& key : schemaMetadataItemKeys())
			m_exposureRatios.insert(key, config.startWithFull
				? double((eligible.size() + 1) / 2) / eligible.size()
				: double(eligible.size() / 2) / eligible.size());
	} else {
		for (const QString& key : schemaMetadataItemKeys())
			m_exposureRatios.insert(key, ratio);
	}
	m_marks = next;
	return save(error);
}
#endif

bool UlinCoreSchemaIntuition::refreshWeighted(const QJsonArray& tools,
	const SchemaIntuitionConfig& config, QString* error)
{
	Q_UNUSED(error);
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	++m_diagnostics.weightedRefreshes;
#endif
	const QStringList keys = schemaMetadataItemKeys();
	const int itemCount = keys.size();

	struct ToolInfo
	{
		QString name;
		bool acceptsMetadata = false;
	};
	QVector<ToolInfo> allTools;
	QVector<int> eligibleToolIndexes;
	QVector<QString> eligible;
	for (const QJsonValue& value : tools) {
		const QJsonObject tool = value.toObject();
		const QString rawName = tool.value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		if (rawName.isEmpty())
			continue;
		ToolInfo info;
		info.name = rawName;
		info.acceptsMetadata = Protocol::acceptsGeneratedMetadata(tool);
		if (info.acceptsMetadata) {
			eligibleToolIndexes.append(allTools.size());
			eligible.append(rawName);
		}
		allTools.append(info);
	}
	SchemaIntuitionMarks next;
	for (const ToolInfo& info : allTools)
		next.insert(info.name, SchemaIntuitionMark());

	const int N = eligible.size();
	if (N == 0) {
		for (int i = 0; i < allTools.size(); ++i)
			next[allTools.at(i).name].order = i;
		m_marks = next;
		for (const ToolInfo& info : allTools)
			m_order.append(info.name);
		for (const QString& key : keys)
			m_exposureRatios.insert(key, 0.0);
		return true;
	}
	if (N == 1) {
		for (const QString& name : eligible) {
			SchemaIntuitionMark& mark = next[name];
			for (const QString& key : keys)
				mark.metadata.insert(key, SchemaMetadataMark());
		}
		for (int i = 0; i < allTools.size(); ++i)
			next[allTools.at(i).name].order = i;
		m_marks = next;
		for (const ToolInfo& info : allTools)
			m_order.append(info.name);
		for (const QString& key : keys)
			m_exposureRatios.insert(key, 1.0);
		return true;
	}

	QVector<QVector<double>> effective(N, QVector<double>(itemCount, 0.0));
	QVector<double> demand(itemCount, 0.0);
	for (int i = 0; i < N; ++i) {
		for (int k = 0; k < itemCount; ++k) {
			effective[i][k] = effectiveWeight(eligible.at(i), keys.at(k));
			demand[k] += effective[i][k];
		}
	}
	// 加权模式默认总完整展示名额约一半；最终二次优化可把它收紧到 40% 以节省 token。
	const double budgetRatio = std::min(1.0, std::max(0.0, config.exposureBudgetRatio));
	const int targetFull = std::min(N * itemCount,
		int(std::ceil(double(N * itemCount) * budgetRatio - 1e-9)));
	QVector<int> fullCount(itemCount, 0);
	int remaining = targetFull;
	while (remaining > 0) {
		QVector<int> active;
		double activeDemand = 0.0;
		for (int k = 0; k < itemCount; ++k) {
			if (fullCount[k] >= N)
				continue;
			active.append(k);
			activeDemand += demand[k];
		}
		if (active.isEmpty())
			break;
		if (activeDemand <= 0.0) {
			for (int k : active) {
				if (remaining <= 0)
					break;
				++fullCount[k];
				--remaining;
			}
			continue;
		}
		QVector<double> share(itemCount, 0.0);
		int added = 0;
		for (int k : active) {
			share[k] = double(remaining) * demand[k] / activeDemand;
			const int add = std::min(N - fullCount[k], int(std::floor(share[k] + 1e-9)));
			fullCount[k] += add;
			remaining -= add;
			added += add;
		}
		if (added > 0)
			continue;
		// 所有活跃项的需求都不足 1 个名额时，按小数部分给不同项各补 1，
		// 避免重复把余数集中给同一个元数据项。
		QVector<int> rank = active;
		std::stable_sort(rank.begin(), rank.end(), [&](int a, int b) {
			const double fa = share.at(a) - std::floor(share.at(a));
			const double fb = share.at(b) - std::floor(share.at(b));
			if (std::abs(fa - fb) > 1e-12)
				return fa > fb;
			return a < b;
		});
		for (int i = 0; i < rank.size() && remaining > 0; ++i) {
			++fullCount[rank.at(i)];
			--remaining;
		}
	}
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	if (config.fixedExposureRatio >= 0.0) {
		const double ratio = std::min(1.0, std::max(0.0, config.fixedExposureRatio));
		for (int k = 0; k < itemCount; ++k)
			fullCount[k] = std::min(N, std::max(0, int(std::floor(N * ratio + 0.5))));
	}
#endif
	if (m_familiarityEnabled) {
		// 只有连续的多次成功使用（grace 次免费，之后才计数）才降低该项的暴露比；
		// 权重或“哪些 intent 有权完整暴露”的排序完全不受熟悉度影响。
		const int threshold = std::max(1, int(std::floor(m_familiarityGrace)) + 1);
		for (int k = 0; k < itemCount; ++k) {
			const int streak = m_familiarityStreak.value(keys.at(k), 0);
			if (streak < threshold)
				continue;
			const double familiarity = m_globalFamiliarity.value(keys.at(k), 0.0);
			const double excess = std::max(0.0, familiarity - m_familiarityGrace);
			if (excess <= 0.0)
				continue;
			const double logDiscount = std::min(m_familiarityDiscount * excess,
				std::max(0.0, m_familiarityMaxLogDiscount));
			const double reduced = (double(fullCount.at(k)) / N) * std::exp(-logDiscount);
			const int beforeCount = fullCount.at(k);
			fullCount[k] = std::min(N, std::max(0, int(std::floor(reduced * N + 1e-9))));
			if (fullCount.at(k) < beforeCount) {
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
				++m_diagnostics.familiarityReducedItems;
				m_diagnostics.familiaritySlotsRemoved += beforeCount - fullCount.at(k);
				++m_diagnostics.reducedByItem[keys.at(k)];
#endif
			}
		}
	}

	QVector<QVector<bool>> full(N, QVector<bool>(itemCount, false));
	QVector<QVector<bool>> baseline(itemCount, QVector<bool>(N, false));
	for (int k = 0; k < itemCount; ++k) {
		const int count = fullCount[k];
		if (count <= 0)
			continue;
		if (count >= N) {
			for (int i = 0; i < N; ++i) {
				full[i][k] = true;
				baseline[k][i] = true;
			}
			continue;
		}
		// 交错基线：按位置尽量均匀地选出 count 个；每个元数据项轮换相位，
		// 相同权重时不同项落在不同工具上，避免所有全量堆在同一批工具。
		const int phase = ((config.startWithFull ? 0 : 1) + k) % N;
		for (int j = 0; j < count; ++j)
			baseline[k][(j * N / count + phase) % N] = true;
		QVector<int> candidates(N);
		for (int i = 0; i < N; ++i)
			candidates[i] = i;
		std::stable_sort(candidates.begin(), candidates.end(), [&](int a, int b) {
			const double wa = effective.at(a).at(k);
			const double wb = effective.at(b).at(k);
			if (std::abs(wa - wb) > 1e-12)
				return wa > wb;
			if (baseline.at(k).at(a) != baseline.at(k).at(b))
				return baseline.at(k).at(a);
			return a < b;
		});
		for (int j = 0; j < count; ++j)
			full[candidates.at(j)][k] = true;
	}

	// 先按权重/交错基线完成所有暴露选择，再找工具排列，使每项的完整暴露尽量均匀分布。
	QVector<int> permutation(N);
	for (int i = 0; i < N; ++i)
		permutation[i] = i;
	auto orderScore = [&](const QVector<int>& order) {
		double score = 0.0;
		for (int k = 0; k < itemCount; ++k) {
			const int count = fullCount[k];
			if (count <= 0 || count >= N)
				continue;
			QVector<int> positions;
			for (int p = 0; p < N; ++p) {
				if (full.at(order.at(p)).at(k))
					positions.append(p);
			}
			const double targetGap = double(N) / positions.size();
			for (int j = 0; j < positions.size(); ++j) {
				int next = positions.at((j + 1) % positions.size());
				int gap = next - positions.at(j);
				if (gap <= 0)
					gap += N;
				const double diff = (gap - targetGap) / targetGap;
				score += diff * diff;
			}
		}
		return score;
	};
	double bestScore = orderScore(permutation);
	const int maxPasses = config.reorderEnabled ? std::min(80, N * 3) : 0;
	for (int pass = 0; pass < maxPasses; ++pass) {
		int bestA = -1;
		int bestB = -1;
		double bestSwapScore = bestScore;
		for (int a = 0; a < N; ++a) {
			for (int b = a + 1; b < N; ++b) {
				std::swap(permutation[a], permutation[b]);
				const double score = orderScore(permutation);
				std::swap(permutation[a], permutation[b]);
				if (score + 1e-9 < bestSwapScore) {
					bestSwapScore = score;
					bestA = a;
					bestB = b;
				}
			}
		}
		if (bestA < 0)
			break;
		std::swap(permutation[bestA], permutation[bestB]);
		bestScore = bestSwapScore;
	}

	for (int i = 0; i < N; ++i) {
		SchemaIntuitionMark& mark = next[eligible.at(i)];
		for (int k = 0; k < itemCount; ++k)
			mark.metadata.insert(keys.at(k), SchemaMetadataMark{ full.at(i).at(k), {} });
		mark.order = -1;
	}
	for (int position = 0; position < N; ++position) {
		const int eligibleIndex = permutation.at(position);
		next[eligible.at(eligibleIndex)].order = position;
	}
	int nextOrder = N;
	for (int i = 0; i < allTools.size(); ++i) {
		if (!allTools.at(i).acceptsMetadata)
			next[allTools.at(i).name].order = nextOrder++;
	}

	for (int k = 0; k < itemCount; ++k) {
		const int count = fullCount[k];
		m_exposureRatios.insert(keys.at(k), double(count) / N);
		if (count <= 0 || count >= N)
			continue;
		QVector<int> fullPositions;
		for (int p = 0; p < N; ++p) {
			if (full.at(permutation.at(p)).at(k))
				fullPositions.append(p);
		}
		for (int p = 0; p < N; ++p) {
			const int eligibleIndex = permutation.at(p);
			if (full.at(eligibleIndex).at(k))
				continue;
			int bestPosition = -1;
			int bestDistance = std::numeric_limits<int>::max();
			for (int fp : fullPositions) {
				const int distance = std::abs(fp - p);
				if (distance < bestDistance || (distance == bestDistance && fp < p && bestPosition > p)) {
					bestDistance = distance;
					bestPosition = fp;
				}
			}
			if (bestPosition >= 0) {
				next[eligible.at(eligibleIndex)].metadata[keys.at(k)].metadataReference =
					Protocol::wireName(eligible.at(permutation.at(bestPosition)));
			}
		}
	}

	m_order.clear();
	for (int position = 0; position < N; ++position)
		m_order.append(eligible.at(permutation.at(position)));
	for (const ToolInfo& info : allTools) {
		if (!info.acceptsMetadata)
			m_order.append(info.name);
	}
	m_marks = next;
	return true;
}

bool UlinCoreSchemaIntuition::observeSuccessfulUse(const QString& intentName,
	const QJsonObject& metadata, int contextTokens, QString* error)
{
	if (m_familiarityEnabled)
		decayFamiliarity(contextTokens);
	const QStringList usedItems = metadataItemsUsed(metadata);
	const QStringList keys = schemaMetadataItemKeys();
	const auto markIt = m_marks.constFind(intentName);
	bool changed = false;

	for (const QString& key : keys) {
		const bool used = usedItems.contains(key);
		if (m_familiarityEnabled) {
			if (used) {
				m_globalFamiliarity[key] = m_globalFamiliarity.value(key, 0.0) + 1.0;
				const int streak = m_familiarityStreak.value(key, 0) + 1;
				m_familiarityStreak[key] = streak;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
				m_diagnostics.maxStreak = std::max(m_diagnostics.maxStreak, streak);
#endif
				const int threshold = std::max(1, int(std::floor(m_familiarityGrace)) + 1);
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
				if (streak == threshold)
					++m_diagnostics.familiarityThresholdHits;
#endif
				changed = true;
			}
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
			else if (m_familiarityResetStreakOnNonUse && m_familiarityStreak.contains(key)) {
				// 连续成功使用才考虑降低暴露比；一次未填写即中断该连续性。
				m_familiarityStreak.remove(key);
				changed = true;
			}
#endif
		}
		if (markIt == m_marks.constEnd())
			continue;
		if (markIt->metadata.isEmpty())
			continue;   // 专用 Schema 的 metadata 不归 Schema 直觉逐项管理
		const SchemaMetadataMark mark = markIt->metadata.value(key, SchemaMetadataMark());
		SchemaMetadataUsageStats& stats = m_usage[intentName][key];
		if (mark.expose) {
			++stats.fullSeen;
			if (used)
				++stats.fullFilled;
		} else {
			++stats.simplifiedSeen;
			if (used)
				++stats.simplifiedFilled;
		}
		changed = true;
		if (!isBuiltinSchemaIntuitionIntent(intentName) && mark.expose) {
			// 仅用完整暴露下的成功样本估计需求；简版漏填不能把基权学低。
			const double numerator = kBasePriorStrength * kCustomInitialBaseWeight + stats.fullFilled;
			const double denominator = kBasePriorStrength + stats.fullSeen;
			m_baseWeights[intentName][key] = numerator / denominator;
		}
	}
	return changed ? save(error) : true;
}
}
