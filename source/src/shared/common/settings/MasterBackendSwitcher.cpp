#include "common/settings/MasterBackendSwitcher.h"

#include "common/appearance/TranslationManager.h"
#include "common/settings/SettingsController.h"

#include <QJsonValue>
#include <QTimer>
#include <QVariant>
#include <QVariantMap>

MasterBackendSwitcher::MasterBackendSwitcher(SettingsController* settings, QObject* parent)
	: QObject(parent)
	, m_settings(settings)
{
	m_timeout = new QTimer(this);
	m_timeout->setSingleShot(true);
	connect(m_timeout, &QTimer::timeout, this, [this]() {
		failWithMessage(qtTrId("status_switch_timeout"));
	});
	if (m_settings) {
		connect(m_settings, &SettingsController::masterBackendChangeRequested,
			this, &MasterBackendSwitcher::onBackendChangeRequested);
		connect(m_settings, &SettingsController::masterBackendSwitchFailed, this,
			[this](const QString&, const QString& reason) { fail(reason); });
	}
}

void MasterBackendSwitcher::begin(const QString& backendId)
{
	if (!m_settings)
		return;
	const QString id = backendId.trimmed();
	if (id.isEmpty() || id == m_settings->masterBackend())
		return;
	bool known = false;
	for (const QVariant& value : m_settings->masterBackends()) {
		if (value.toMap().value(QStringLiteral("id")).toString() == id) {
			known = true;
			break;
		}
	}
	if (!known)
		return;

	start(id);
	// 先让遮罩和清空在下一帧画出来，再执行可能卡住 UI 的后端激活。
	QTimer::singleShot(0, this, [this, id]() {
		if (m_switching && m_target == id)
			m_settings->selectMasterBackend(id);
	});
}

void MasterBackendSwitcher::onBackendChangeRequested(const QString& backendId)
{
	const QString id = backendId.trimmed();
	if (id.isEmpty())
		return;
	if (!m_switching)
		start(id);
	emit activateBackendRequested(id);
}

void MasterBackendSwitcher::onServerState(const QString& state)
{
	m_lastServerState = state;
	if (!m_switching || m_target != QLatin1String("dsh") || state != QLatin1String("connected"))
		return;
	QTimer::singleShot(180, this, [this]() {
		if (m_switching && m_target == QLatin1String("dsh")
			&& m_lastServerState == QLatin1String("connected"))
			finish(true);
	});
}

void MasterBackendSwitcher::fail(const QString& reason)
{
	if (!m_switching)
		return;
	failWithMessage(qtTrId("status_switch_failed_fmt").arg(reason));
}

void MasterBackendSwitcher::failWithMessage(const QString& message)
{
	if (!m_switching)
		return;
	emit failed(message);
	finish(false);
}

void MasterBackendSwitcher::start(const QString& backendId)
{
	m_target = backendId.trimmed();
	m_switching = true;
	emit switchingChanged();
	m_timeout->start(15000);
	emit switchStarted(m_target);
}

void MasterBackendSwitcher::finish(bool success)
{
	if (!m_switching)
		return;
	const QString target = m_target;
	m_target.clear();
	if (m_timeout)
		m_timeout->stop();
	m_switching = false;
	emit switchingChanged();
	emit finished(success, target);
}
