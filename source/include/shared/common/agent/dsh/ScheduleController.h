#pragma once

// 自动化任务（DSH Schedule）的数据面：schedule/catalog、schedule/delete 的请求/回包与行格式化。
// 页面开合等纯 UI 状态仍由 QmlBridge 持有；本类不依赖 qmlbridge。

#include <QObject>
#include <QString>
#include <QVariantList>

class DshApiClient;
class SessionListModel;

class ScheduleController : public QObject
{
	Q_OBJECT
	Q_PROPERTY(QVariantList tasks READ tasks NOTIFY changed)
	Q_PROPERTY(bool busy READ busy NOTIFY changed)
	Q_PROPERTY(QString status READ status NOTIFY changed)

public:
	explicit ScheduleController(DshApiClient* api, SessionListModel* sessions, QObject* parent = nullptr);

	QVariantList tasks() const { return m_tasks; }
	bool busy() const { return m_busy; }
	QString status() const { return m_status; }

	void refresh();
	void removeTask(const QString& id, const QString& sessionId);

signals:
	void changed();

private:
	DshApiClient* m_api = nullptr;
	SessionListModel* m_sessions = nullptr;
	QVariantList m_tasks;
	bool m_busy = false;
	QString m_status;
};
