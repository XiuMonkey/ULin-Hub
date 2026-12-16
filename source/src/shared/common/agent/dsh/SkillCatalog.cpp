#include "common/agent/dsh/SkillCatalog.h"

#include "common/ClientInfo.h"
#include "common/agent/dsh/DshApiClient.h"
#include "common/appearance/TranslationManager.h"

#include <QDir>
#include <QDebug>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonObject>
#include <QProcess>
#include <QVariantMap>

SkillCatalog::SkillCatalog(DshApiClient* api, QObject* parent)
	: QObject(parent)
	, m_api(api)
{
}

void SkillCatalog::refresh(const QString& sessionId)
{
	if (sessionId.isEmpty()) {
		m_skills.clear();
		m_busy = false;
		m_status = qtTrId("skillfilter_no_session");
		emit changed();
		return;
	}
	if (!m_api) {
		m_busy = false;
		m_status = qtTrId("toolfilter_server_not_ready");
		emit changed();
		return;
	}

	m_busy = true;
	m_status = qtTrId("toolfilter_loading");
	emit changed();

	QJsonObject request;
	request.insert(QStringLiteral("sessionId"), sessionId);
	QJsonObject args;
	args.insert(QStringLiteral("request"), request);
	m_api->callMethod(QStringLiteral("skills/list"), args,
		[this](const QJsonObject& result) {
			const QJsonArray items = result.value(QStringLiteral("skills")).toArray();
			QVariantList skills;
			skills.reserve(items.size());
			for (const QJsonValue& value : items) {
				const QJsonObject item = value.toObject();
				const QString name = item.value(QStringLiteral("name")).toString();
				if (name.isEmpty())
					continue;
				QVariantMap row;
				row.insert(QStringLiteral("name"), name);
				row.insert(QStringLiteral("description"), item.value(QStringLiteral("description")).toString());
				row.insert(QStringLiteral("whenToUse"), item.value(QStringLiteral("whenToUse")).toString());
				row.insert(QStringLiteral("modelInvocable"), item.value(QStringLiteral("modelInvocable")).toBool(true));
				row.insert(QStringLiteral("path"), item.value(QStringLiteral("path")).toString());
				skills.append(row);
			}
			m_skills = skills;
			m_busy = false;
			m_status = skills.isEmpty() ? qtTrId("skillfilter_empty") : QString();
			emit changed();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Skills] skills/list failed:" << error.code << error.message;
			m_busy = false;
			m_status = qtTrId("skillfilter_load_failed");
			emit changed();
		});
}

QString SkillCatalog::readText(const QString& path) const
{
	if (path.isEmpty())
		return QString();
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return QString();
	constexpr qint64 kMaxBytes = 512 * 1024;
	QByteArray data = file.read(kMaxBytes + 1);
	const bool truncated = data.size() > kMaxBytes;
	if (truncated)
		data.truncate(kMaxBytes);
	QString text = QString::fromUtf8(data);
	if (truncated)
		text += QStringLiteral("\n\n[...truncated...]");
	return text;
}

void SkillCatalog::openPath(const QString& path) const
{
	if (path.isEmpty())
		return;

	// 不要在主线程同步走 QDesktopServices：.md 的默认处理程序可能是 Electron/DDE 应用，
	// 它卡住时 ShellExecute 会把 ULin Hub 一起拖成未响应。改用独立的系统命令，宿主立刻返回。
	const QString target = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
	const QString platform = QString::fromLatin1(ClientInfo::kPlatform);
	bool launched = false;
	if (platform.startsWith(QLatin1String("Windows")))
		launched = QProcess::startDetached(QStringLiteral("cmd.exe"),
			{ QStringLiteral("/c"), QStringLiteral("start"), QString(), target });
	else if (platform.startsWith(QLatin1String("macOS")))
		launched = QProcess::startDetached(QStringLiteral("open"), { target });
	else
		launched = QProcess::startDetached(QStringLiteral("xdg-open"), { target });
	if (!launched)
		qWarning().noquote() << "[Skills] failed to launch shell handler for" << target;
}
