#pragma once

// Agent 后端切换状态机：后端名校验、切换遮罩状态、15 秒超时、目标回归、成功/失败收尾。
// 具体停/起内置服务端由 qmlbridge 的 activateBackendRequested 接线执行；本类不依赖 core/qmlbridge。

#include <QObject>
#include <QString>

class SettingsController;
class QTimer;

class MasterBackendSwitcher : public QObject
{
	Q_OBJECT
	Q_PROPERTY(bool switching READ switching NOTIFY switchingChanged)
	Q_PROPERTY(QString target READ target NOTIFY switchingChanged)

public:
	explicit MasterBackendSwitcher(SettingsController* settings, QObject* parent = nullptr);

	bool switching() const { return m_switching; }
	QString target() const { return m_target; }

	void begin(const QString& backendId);
	void onBackendChangeRequested(const QString& backendId);
	void onServerState(const QString& state);
	void fail(const QString& reason);
	void finish(bool success);

signals:
	void switchingChanged();
	void switchStarted(const QString& backendId);
	void activateBackendRequested(const QString& backendId);
	void failed(const QString& message);
	void finished(bool success, const QString& target);

private:
	void start(const QString& backendId);
	void failWithMessage(const QString& message);

	SettingsController* m_settings = nullptr;
	QTimer* m_timeout = nullptr;
	QString m_target;
	QString m_lastServerState;
	bool m_switching = false;
};
