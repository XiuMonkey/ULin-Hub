#pragma once

#include <QHash>
#include <QJsonArray>
#include <QString>

namespace UlinCore::Intuition
{
enum class SchemaIntuitionLevel
{
	L0Full,
	L1Alternating
};

// 实验开关：简版工具的 __ulincore_meta 要保留多少结构。
// 生产默认仍是由 Intuition 标记的“去说明但保留完整结构”的简版。
enum class SimplifiedSchemaShape
{
	DescriptionsStripped,
	TopLevelKeys,
	ReferenceOnly,
	OmitMetadata
};

struct SchemaIntuitionConfig
{
	SchemaIntuitionLevel level = SchemaIntuitionLevel::L1Alternating;
	bool startWithFull = true;
	SimplifiedSchemaShape simplifiedShape = SimplifiedSchemaShape::DescriptionsStripped;
};

// 直觉层给 Intent 的独立标记，通过 intent 名关联，不写进 Intent / IntentStore。
// expose 决定是否作为工具暴露；fullMetadata 决定生成期公共元数据的完整或简版；
// metadataReference 是简版指向的最近完整工具的 wire name。
struct SchemaIntuitionMark
{
	bool expose = true;
	bool fullMetadata = true;
	QString metadataReference;
};

using SchemaIntuitionMarks = QHash<QString, SchemaIntuitionMark>;

// schema 直觉：维护按 Intent 名索引的独立标记，并持久化到自己的 JSON 文件。
class UlinCoreSchemaIntuition final
{
public:
	explicit UlinCoreSchemaIntuition(QString filePath = QString());

	void setFilePath(const QString& filePath);
	QString filePath() const { return m_filePath; }

	bool load(QString* error = nullptr);
	bool save(QString* error = nullptr) const;
	const SchemaIntuitionMarks& marks() const { return m_marks; }
	void clear() { m_marks.clear(); }

	// 当前唯一规则：对会自动注入公共元数据的工具交替给出完整/简版标记；
	// 专有 __ulincore_meta 的工具不参与交替，保持完整。所有正常候选默认 exposed。
	// 标记内容变化时写回自己的标记文件。
	bool refresh(const QJsonArray& tools, const SchemaIntuitionConfig& config,
		QString* error = nullptr);

private:
	QString m_filePath;
	SchemaIntuitionMarks m_marks;
};
}
