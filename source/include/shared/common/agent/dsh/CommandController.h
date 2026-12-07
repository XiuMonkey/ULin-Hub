#pragma once

// 斜杠命令的发现/过滤/执行：命令不进模型历史，引擎只追加 command/run 与 command/done 生命周期事件。
// 文法与 RPC 契约同引擎；sessionId 一律入参，本类只记上次拉列表的会话以丢弃换会话后的旧响应。

#include <QObject>
#include <QString>
#include <QVariantList>

#include "VirtualClass/VirtualHostServices.h"

class DshApiClient;

class CommandController : public QObject, public VirtualCommandHost
{
	Q_OBJECT
		Q_INTERFACES(VirtualCommandHost)

	Q_PROPERTY(QVariantList items READ items NOTIFY itemsChanged)  // 当前会话可用的命令：[{ name, description, hint, takesAttachments }]
	Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)

	// 一行里有候选（Composer 据此决定要不要弹菜单）。这里只做文法判定，不认识命令名也算 true ——
	// "认不认识"由引擎裁定（execute 回 undefined），本地不维护第二份命令表。
	Q_PROPERTY(bool available READ available NOTIFY itemsChanged)

public:
	explicit CommandController(DshApiClient* api, QObject* parent = nullptr);

	QVariantList items() const { return m_items; }
	bool busy() const { return m_busy; }
	bool available() const { return !m_items.isEmpty(); }

	// 命令行文法同引擎：斜杠在字节 0，小写名，后接空白或行尾；静态版给 C++ 判命令/模型分流。
	static bool looksLikeCommand(const QString& line);

	QVariantList matching(const QString& text) const;  // 当前输入命中的候选：只在"还在敲命令名"时返回（`/com` 会过滤，`/compact ` 之后不再弹菜单）。

	void refresh(const QString& sessionId);  // 拉当前会话的命令表（会话切换后、或用户刚打出 `/` 时调）

	void clear();  // 清空命令表（切到子代理会话时用：commands/list 只接受普通会话，问了必回 session/agent-busy）

	void execute(const QString& sessionId, const QString& line);  // 执行整条命令行（含参数原文）

	bool CommandAvailable() const override { return available(); }  // VirtualCommandHost：只转调真实函数。
	QVariantList CommandItems() const override { return items(); }
	void CommandRefresh(const QString& sessionId) override { refresh(sessionId); }
	void CommandExecute(const QString& sessionId, const QString& line) override { execute(sessionId, line); }

signals:
	void itemsChanged();
	void busyChanged();

	void executionFinished(bool ok, const QString& text);  // 一次执行收尾。ok=false 时 text 是引擎给的失败原因，或本地判定的"不认识的命令"。

private:
	void setBusy(bool busy);
	void setItems(const QVariantList& items);

	DshApiClient* m_api = nullptr;
	QVariantList m_items;
	QString m_listedSession;   // 最近一次成功发起 list 的会话（用于丢弃过期响应）
	bool m_busy = false;
};
