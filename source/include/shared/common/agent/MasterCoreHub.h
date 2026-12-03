#pragma once

// 通用 MasterCore 注册表：管理所有同级后端（内置 dsh / ulincore / 扩展）。
// 它不依赖 DSH、HTTP、mux 或任何领域 RPC；只负责：
//   - 注册 / 注销 MasterCore；
//   - 保存当前 active core；
//   - 提供 activeSink()，供上层决定是否把出站请求交给接管型 core。
//
// 扩展通过 VirtualApiHost::RegisterMasterAgent(owner, this) 注册；
// core 同时提供 VirtualMasterAgent 与 VirtualApiSink。

#include "VirtualClass/VirtualApiTakeover.h"
#include "VirtualClass/VirtualMasterAgent.h"

#include <QObject>
#include <QHash>
#include <QPointer>
#include <QString>
#include <QVariantList>

class MasterCoreHub : public QObject
{
	Q_OBJECT

public:
	explicit MasterCoreHub(QObject* parent = nullptr);

	// owner = 扩展安装目录名；同一 id 重复注册以最后一次为准。
	bool registerAgent(const QString& owner, QObject* agent);
	// 宿主内置 core（dsh / ulincore）：允许任意 id，不参与扩展 owner 卸载。
	bool registerBuiltinAgent(QObject* agent);
	void unregisterOwner(const QString& owner);

	QVariantList registeredAgents() const;
	QString activeId() const { return m_activeId; }
	VirtualApiSink* activeSink() const;

	// 用户选择的后端（持久化在 AgentSetting.json）；与运行期 activeId 分开。
	QString selectedId() const;
	void setSelectedId(const QString& backendId);

	// 切换 core：先 Deactivate(old)，再 Activate(new)。
	bool activate(const QString& backendId);
	void deactivate();
	void clear();

signals:
	void registeredChanged();
	void activeChanged(const QString& backendId);

private:
	struct Entry
	{
		QString owner;
		QString id;
		QString name;
		QString description;
		bool builtin = false;
		QPointer<QObject> object;
	};
	const Entry* find(const QString& id) const;
	void emitRegistered();

	QHash<QString, Entry> m_entries;
	QString m_activeId;
};
