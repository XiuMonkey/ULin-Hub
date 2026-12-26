#include "common/agent/ulincore/intuition/SchemaIntuition.h"

#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStringList>

#include <climits>

namespace UlinCore::Intuition
{
namespace
{
bool sameMark(const SchemaIntuitionMark& left, const SchemaIntuitionMark& right)
{
	return left.expose == right.expose
		&& left.fullMetadata == right.fullMetadata
		&& left.metadataReference == right.metadataReference;
}

bool sameMarks(const SchemaIntuitionMarks& left, const SchemaIntuitionMarks& right)
{
	if (left.size() != right.size())
		return false;
	for (auto it = left.constBegin(); it != left.constEnd(); ++it) {
		const auto other = right.constFind(it.key());
		if (other == right.constEnd() || !sameMark(it.value(), other.value()))
			return false;
	}
	return true;
}

bool readOptionalBool(const QJsonObject& object, const QString& key, bool defaultValue,
	bool* value, QString* error, const QString& intentName)
{
	const QJsonValue raw = object.value(key);
	if (raw.isUndefined()) {
		*value = defaultValue;
		return true;
	}
	if (!raw.isBool()) {
		if (error)
			*error = QStringLiteral("invalid schema intuition mark for %1: %2 must be boolean")
				.arg(intentName, key);
		return false;
	}
	*value = raw.toBool();
	return true;
}
}

UlinCoreSchemaIntuition::UlinCoreSchemaIntuition(QString filePath)
	: m_filePath(std::move(filePath))
{
}

void UlinCoreSchemaIntuition::setFilePath(const QString& filePath)
{
	m_filePath = filePath;
}

bool UlinCoreSchemaIntuition::load(QString* error)
{
	m_marks.clear();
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
	if (root.value(QStringLiteral("version")).toInt(1) != 1) {
		if (error)
			*error = QStringLiteral("unsupported schema intuition marks version in %1").arg(m_filePath);
		return false;
	}
	const QJsonObject stored = root.value(QStringLiteral("marks")).toObject();
	for (auto it = stored.constBegin(); it != stored.constEnd(); ++it) {
		if (!it.value().isObject()) {
			if (error)
				*error = QStringLiteral("invalid schema intuition mark for %1: expected object").arg(it.key());
			m_marks.clear();
			return false;
		}
		const QJsonObject object = it.value().toObject();
		SchemaIntuitionMark mark;
		if (!readOptionalBool(object, QStringLiteral("expose"), true, &mark.expose, error, it.key())
			|| !readOptionalBool(object, QStringLiteral("fullMetadata"), true, &mark.fullMetadata,
				error, it.key())) {
			m_marks.clear();
			return false;
		}
		const QJsonValue reference = object.value(QStringLiteral("metadataReference"));
		if (!reference.isUndefined() && !reference.isString()) {
			if (error)
				*error = QStringLiteral("invalid schema intuition mark for %1: metadataReference must be string")
					.arg(it.key());
			m_marks.clear();
			return false;
		}
		mark.metadataReference = reference.toString();
		m_marks.insert(it.key(), mark);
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
	QJsonObject stored;
	QStringList names = m_marks.keys();
	names.sort();
	for (const QString& name : names) {
		const SchemaIntuitionMark& mark = m_marks.value(name);
		QJsonObject object{
			{ QStringLiteral("expose"), mark.expose },
			{ QStringLiteral("fullMetadata"), mark.fullMetadata }
		};
		if (!mark.metadataReference.isEmpty())
			object.insert(QStringLiteral("metadataReference"), mark.metadataReference);
		stored.insert(name, object);
	}
	const QJsonObject root{
		{ QStringLiteral("version"), 1 },
		{ QStringLiteral("marks"), stored }
	};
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

bool UlinCoreSchemaIntuition::refresh(const QJsonArray& tools, const SchemaIntuitionConfig& config,
	QString* error)
{
	SchemaIntuitionMarks next;
	QStringList eligible;
	for (const QJsonValue& value : tools) {
		const QJsonObject tool = value.toObject();
		const QString rawName = tool.value(QStringLiteral("function")).toObject()
			.value(QStringLiteral("name")).toString();
		if (rawName.isEmpty())
			continue;
		next.insert(rawName, SchemaIntuitionMark());
		if (Protocol::acceptsGeneratedMetadata(tool))
			eligible.append(rawName);
	}

	if (config.level == SchemaIntuitionLevel::L1Alternating && eligible.size() > 1) {
		QVector<int> fullIndexes;
		for (int i = 0; i < eligible.size(); ++i) {
			const bool full = ((i % 2) == 0) == config.startWithFull;
			next[eligible.at(i)].fullMetadata = full;
			if (full)
				fullIndexes.append(i);
		}
		for (int i = 0; i < eligible.size(); ++i) {
			if (next[eligible.at(i)].fullMetadata)
				continue;
			int bestIndex = -1;
			int bestDistance = INT_MAX;
			for (int fullIndex : fullIndexes) {
				const int distance = qAbs(fullIndex - i);
				// 等距时优先前一份：与协议原先的参照规则保持一致。
				if (distance < bestDistance || (distance == bestDistance && fullIndex < i && bestIndex > i)) {
					bestIndex = fullIndex;
					bestDistance = distance;
				}
			}
			if (bestIndex >= 0) {
				next[eligible.at(i)].metadataReference = Protocol::wireName(eligible.at(bestIndex));
			}
		}
	}

	const bool changed = !sameMarks(m_marks, next);
	m_marks = next;
	return changed ? save(error) : true;
}
}
