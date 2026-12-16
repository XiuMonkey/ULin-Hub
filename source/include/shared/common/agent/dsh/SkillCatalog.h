#pragma once

// 会话技能目录：skills/list 的拉取与行映射、SKILL.md 文本读取、用系统程序打开文件。
// 页面状态与 QML 绑定由 QmlBridge 转发；本类不依赖 qmlbridge。

#include <QObject>
#include <QString>
#include <QVariantList>

class DshApiClient;

class SkillCatalog : public QObject
{
	Q_OBJECT
	Q_PROPERTY(QVariantList skills READ skills NOTIFY changed)
	Q_PROPERTY(bool busy READ busy NOTIFY changed)
	Q_PROPERTY(QString status READ status NOTIFY changed)

public:
	explicit SkillCatalog(DshApiClient* api, QObject* parent = nullptr);

	QVariantList skills() const { return m_skills; }
	bool busy() const { return m_busy; }
	QString status() const { return m_status; }

	void refresh(const QString& sessionId);
	QString readText(const QString& path) const;
	void openPath(const QString& path) const;

signals:
	void changed();

private:
	DshApiClient* m_api = nullptr;
	QVariantList m_skills;
	bool m_busy = false;
	QString m_status;
};
