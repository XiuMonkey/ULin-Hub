#pragma once

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace UlinCore::Intuition
{
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
enum class SchemaIntuitionMode
{
	Full,
	Alternating,   // 历史交错对照基线；仅测试工程编译（ULINCORE_TEST_SCHEMA_VARIANTS）
	Weighted       // 当前稳定默认：基权 + 全局熟悉度 -> 每个 intent-元数据项的暴露
};
#endif

// 历史实验开关；当前默认只用 DescriptionsStripped。保留枚举以兼容现有控制台。
enum class SimplifiedSchemaShape
{
	DescriptionsStripped,
	TopLevelKeys,
	ReferenceOnly,
	OmitMetadata
};

struct SchemaIntuitionConfig
{
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	SchemaIntuitionMode mode = SchemaIntuitionMode::Weighted;
#endif
	bool startWithFull = true;
	SimplifiedSchemaShape simplifiedShape = SimplifiedSchemaShape::DescriptionsStripped;
	bool familiarityEnabled = true;   // false：暂停全局熟悉度（仍记录 usage，基权学习照常）
	// 适度放宽的全局熟悉度：前 1 次成功使用不降权，连续第 2 次起轻微降低暴露比；
	// 衰减比原版慢，但仍比原 aggressive 系数谨慎。
double familiarityDiscount = 0.20;
	double familiarityHalfLifeTokens = 12000.0;
	double familiarityGrace = 1.0;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	bool familiarityResetStreakOnNonUse = false;
#endif
	double familiarityMaxLogDiscount = 0.916290731874155;   // 当前稳定默认：ln(2.5)
	bool reorderEnabled = true;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	double fixedExposureRatio = -1.0;   // >=0：所有元数据项强制使用该目标暴露比；否则由权重分配
#endif
	double exposureBudgetRatio = 0.4;   // 加权模式全部元数据项的完整名额占比；最终二次优化用 0.4
};

// 把连续的“熟悉度力度” 0..1 映射为调优参数：0=关闭；0.5≈首次优化；1=二次优化。
SchemaIntuitionConfig schemaIntuitionConfigForStrength(double familiarityStrength);

// 单个 intent-元数据项的直觉标记。expose=true 表示完整暴露；false 表示简版。
// metadataReference 仅简版使用，指向顺序中最近的完整暴露（wire name）。
struct SchemaMetadataMark
{
	bool expose = true;
	QString metadataReference;
};

// 通过 intent 名关联的独立直觉标记。metadata 的键见 schemaMetadataItemKeys()：
// Intent / defConst / defVar / constraints 四个顶级元数据，以及每个标签的 tags.<tag>。
// order 是直觉层给出的工具发送顺序（越小越前）；未参与排序的工具为 -1。
struct SchemaIntuitionMark
{
	bool expose = true;
	int order = -1;
	QHash<QString, SchemaMetadataMark> metadata;
};

using SchemaIntuitionMarks = QHash<QString, SchemaIntuitionMark>;

struct SchemaMetadataUsageStats
{
	int fullFilled = 0;
	int fullSeen = 0;
	int simplifiedFilled = 0;
	int simplifiedSeen = 0;
};

#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
struct SchemaIntuitionDiagnostics
{
	int refreshes = 0;
	int weightedRefreshes = 0;
	int familiarityThresholdHits = 0;
	int familiarityReducedItems = 0;
	int familiaritySlotsRemoved = 0;
	int maxStreak = 0;
	QHash<QString, int> reducedByItem;
};
#endif

// 所有被逐项处理的元数据键：四个非标签字段 + 每个独立标签的 tags.<tag>。
QStringList schemaMetadataItemKeys();
QString schemaTagMetadataKey(const QString& tag);
bool isBuiltinSchemaIntuitionIntent(const QString& intentName);

// schema 直觉：按 intent-元数据维护独立暴露标记、基权和全局熟悉度，并持久化到自己的文件。
class UlinCoreSchemaIntuition final
{
public:
	explicit UlinCoreSchemaIntuition(QString filePath = QString());

	void setFilePath(const QString& filePath);
	QString filePath() const { return m_filePath; }

	bool load(QString* error = nullptr);
	bool save(QString* error = nullptr) const;
	const SchemaIntuitionMarks& marks() const { return m_marks; }
	const QStringList& lastOrder() const { return m_order; }
	const QHash<QString, double>& exposureRatios() const { return m_exposureRatios; }
	const QHash<QString, double>& globalFamiliarity() const { return m_globalFamiliarity; }
	const QHash<QString, QHash<QString, double>>& baseWeights() const { return m_baseWeights; }
	const QHash<QString, QHash<QString, SchemaMetadataUsageStats>>& usageStats() const { return m_usage; }
	const QHash<QString, int>& consecutiveStreaks() const { return m_familiarityStreak; }
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	const SchemaIntuitionDiagnostics& diagnostics() const { return m_diagnostics; }
#endif
	double baseWeight(const QString& intentName, const QString& item) const;
	double effectiveWeight(const QString& intentName, const QString& item) const;

	void clear();

	// 以 tools 的顺序作为候选集计算每个 intent-元数据项的暴露，写标记并给出工具顺序。
	// contextTokens 用于全局熟悉度随可见上下文距离衰减；base weight 只由历史使用更新。
	bool refresh(const QJsonArray& tools, const SchemaIntuitionConfig& config,
		int contextTokens = 0, QString* error = nullptr);

	// 一次成功履行后由 TurnFulfiller 调用。只有模型实际填写的项才增加熟悉度；
	// 非内置 Intent 的基权只从“该项完整暴露”的成功样本估计，简版样本单独记录。
	// metadata 是模型原始 __ulincore_meta；不包含内核自动补齐的字段。
	bool observeSuccessfulUse(const QString& intentName, const QJsonObject& metadata,
		int contextTokens = 0, QString* error = nullptr);

private:
	void decayFamiliarity(int contextTokens);
	bool refreshWeighted(const QJsonArray& tools, const SchemaIntuitionConfig& config, QString* error);
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	bool refreshAlternating(const QJsonArray& tools, const SchemaIntuitionConfig& config, QString* error);
#endif
	QStringList metadataItemsUsed(const QJsonObject& metadata) const;

	QString m_filePath;
	SchemaIntuitionMarks m_marks;
	QStringList m_order;
	QHash<QString, double> m_exposureRatios;
	QHash<QString, double> m_globalFamiliarity;
	QHash<QString, int> m_familiarityStreak;   // 连续成功使用该元数据项的次数
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	SchemaIntuitionDiagnostics m_diagnostics;
#endif
	int m_familiarityTokenAnchor = 0;
	bool m_familiarityEnabled = true;
	double m_familiarityDiscount = 0.20;
	double m_familiarityHalfLifeTokens = 12000.0;
	double m_familiarityGrace = 1.0;
#ifdef ULINCORE_TEST_SCHEMA_VARIANTS
	bool m_familiarityResetStreakOnNonUse = true;
#endif
	double m_familiarityMaxLogDiscount = 0.916290731874155;
	// 只保存自定义（非内置）Intent 的当前基权；内置 Intent 始终使用硬编码表。
	QHash<QString, QHash<QString, double>> m_baseWeights;
	QHash<QString, QHash<QString, SchemaMetadataUsageStats>> m_usage;
};
}
