#pragma once

// 会话栏底部扩展停靠位的 QML 桥：扫描 QML 注入项元数据、计算溢出并调用入口。
// 元数据与溢出规则属扩展停靠位协议，放在桥里避免每个风格包复制一份。

#include <QMetaObject>
#include <QObject>
#include <QPointer>
#include <QVariantList>
#include <QVector>

class QQuickItem;

class SessionFooterBridge : public QObject
{
	Q_OBJECT
	Q_PROPERTY(int inlineCount READ inlineCount NOTIFY changed)
	Q_PROPERTY(QVariantList overflowEntries READ overflowEntries NOTIFY changed)

public:
	explicit SessionFooterBridge(QObject* parent = nullptr);

	int inlineCount() const { return m_inlineCount; }
	QVariantList overflowEntries() const { return m_overflowEntries; }

	// actionRow / extDock 由 QML 传入：统计官方入口、切分扩展入口的内联/溢出并写回可见性。
	Q_INVOKABLE void bind(QObject* actionRow, QObject* extDock, int totalInlineLimit);
	// 按 overflowEntries 的顺序调用对应入口的 clicked / trigger / invoke。
	Q_INVOKABLE void invokeEntry(int index);

signals:
	void changed();

private:
	void refresh();
	void clearBindings();
	static bool invokeItem(QObject* item, int depth);

	QPointer<QQuickItem> m_actionRow;
	QPointer<QQuickItem> m_extDock;
	QVector<QMetaObject::Connection> m_connections;
	QVector<QPointer<QObject>> m_invokeTargets;
	QVariantList m_overflowEntries;
	int m_inlineCount = 0;
	int m_totalInlineLimit = 5;
};
