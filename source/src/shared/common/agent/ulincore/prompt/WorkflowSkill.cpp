#include "common/agent/ulincore/prompt/WorkflowSkill.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>

namespace UlinCore
{
QString loadOrReleaseSkill(const QString& skillDir, const QString& fileName, const QString& resourcePath)
{
	const QString path = skillDir + QLatin1Char('/') + fileName;
	if (!QFile::exists(path)) {
		QDir().mkpath(skillDir);
		if (QFile::copy(resourcePath, path)) {
			const QFileDevice::Permissions writable = QFileDevice::ReadOwner | QFileDevice::WriteOwner
				| QFileDevice::ReadUser | QFileDevice::WriteUser
				| QFileDevice::ReadGroup | QFileDevice::ReadOther;
			QFile::setPermissions(path, writable);
		} else {
			qWarning().noquote() << "[UlinCore] 释放内置 skill 失败:" << fileName;
		}
	}
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return QString();
	return QString::fromUtf8(file.readAll());
}

QString selectWorkflowSkill(const QString& fullSkill, const QString& coreSkill, bool generation)
{
	if (generation || coreSkill.isEmpty())
		return fullSkill;
	return coreSkill;
}

QString workflowSkillBlock(const QString& skill)
{
	static const QRegularExpression header(QStringLiteral(
		R"(\A---\r?\nname: ulincore-reusable-intent(?:-core)?\r?\ndescription: [^\r\n]*\r?\n---(?:\r?\n|\z))"));
	QString body = skill.trimmed();
	body.remove(header);
	body = body.trimmed();
	if (body.isEmpty())
		return {};

	static const QRegularExpression examples(QStringLiteral(
		R"(^```json\r?\n([\s\S]*?)^```\r?$)"), QRegularExpression::MultilineOption);
	// 匹配完整字符串并原样保留，只移除字符串外的空格和制表符，保留示例换行。
	static const QRegularExpression spaces(QStringLiteral(R"re(("(?:[^"\\]|\\.)*")|[ \t]+)re"));
	QString result = QStringLiteral("\n\n<workflow_skill>\n");
	qsizetype offset = 0;
	auto matches = examples.globalMatch(body);
	while (matches.hasNext()) {
		const auto match = matches.next();
		QString json = match.captured(1);
		if (QJsonDocument::fromJson(json.toUtf8()).isNull())
			continue;
		result += QStringView(body).mid(offset, match.capturedStart(1) - offset);
		result += json.replace(spaces, QStringLiteral("\\1"));
		offset = match.capturedEnd(1);
	}
	result += QStringView(body).mid(offset);
	return result + QStringLiteral("\n</workflow_skill>\n");
}
}
