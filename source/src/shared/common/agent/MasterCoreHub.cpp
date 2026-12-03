#include "common/agent/MasterCoreHub.h"

#include "common/settings/ClientSettings.h"

#include <QDebug>
#include <QJsonObject>
#include <QVariantMap>

MasterCoreHub::MasterCoreHub(QObject* parent)
	: QObject(parent)
{
}

const MasterCoreHub::Entry* MasterCoreHub::find(const QString& id) const
{
	const auto it = m_entries.constFind(id);
	return it == m_entries.constEnd() ? nullptr : &it.value();
}

bool MasterCoreHub::registerAgent(const QString& owner, QObject* agent)
{
	if (!agent)
		return false;
	auto* master = dynamic_cast<VirtualMasterAgent*>(agent);
	auto* sink = qobject_cast<VirtualApiSink*>(agent);
	if (!master || !sink)
		return false;
	const QString id = QString::fromUtf8(master->MasterAgentId()).trimmed();
	if (id.isEmpty() || id == QLatin1String("dsh"))
		return false;

	Entry entry;
	entry.owner = owner;
	entry.id = id;
	entry.name = QString::fromUtf8(master->MasterAgentName()).trimmed();
	entry.description = QString::fromUtf8(master->MasterAgentDescription()).trimmed();
	entry.object = agent;
	m_entries.insert(id, entry);
	qInfo().noquote() << "[MasterCore] registered:" << id << entry.name
		<< "owner=" << owner;
	emitRegistered();
	return true;
}

bool MasterCoreHub::registerBuiltinAgent(QObject* agent)
{
	auto* master = dynamic_cast<VirtualMasterAgent*>(agent);
	auto* sink = qobject_cast<VirtualApiSink*>(agent);
	if (!master || !sink)
		return false;

	const QString id = QString::fromUtf8(master->MasterAgentId()).trimmed();
	if (id.isEmpty())
		return false;

	Entry entry;
	entry.owner = QStringLiteral("builtin");
	entry.id = id;
	entry.name = QString::fromUtf8(master->MasterAgentName()).trimmed();
	entry.description = QString::fromUtf8(master->MasterAgentDescription()).trimmed();
	entry.builtin = true;
	entry.object = agent;
	m_entries.insert(id, entry);

	if (m_activeId.isEmpty())
		m_activeId = id;
	qInfo().noquote() << "[MasterCore] registered:" << id << entry.name
		<< "owner= builtin (core object)";
	emitRegistered();
	return true;
}

void MasterCoreHub::unregisterOwner(const QString& owner)
{
	QStringList removed;
	for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
		if (it->owner == owner && !it->builtin)
			removed << it.key();
	}
	if (removed.isEmpty())
		return;

	if (removed.contains(m_activeId)) {
		m_activeId.clear();
		emit activeChanged(QString());
	}
	for (const QString& id : removed)
		m_entries.remove(id);
	emitRegistered();
}

QVariantList MasterCoreHub::registeredAgents() const
{
	QVariantList rows;
	for (const Entry& entry : m_entries) {
		QVariantMap row;
		row.insert(QStringLiteral("id"), entry.id);
		row.insert(QStringLiteral("name"), entry.name.isEmpty() ? entry.id : entry.name);
		row.insert(QStringLiteral("description"), entry.description);
		rows.append(row);
	}
	return rows;
}

VirtualApiSink* MasterCoreHub::activeSink() const
{
	if (m_activeId.isEmpty())
		return nullptr;
	const Entry* entry = find(m_activeId);
	if (!entry || entry->object.isNull())
		return nullptr;
	return qobject_cast<VirtualApiSink*>(entry->object.data());
}

bool MasterCoreHub::activate(const QString& backendId)
{
	const QString id = backendId.trimmed();
	if (id.isEmpty()) {
		deactivate();
		return true;
	}
	const Entry* entry = find(id);
	if (!entry)
		return false;
	if (entry->object.isNull())
		return false;
	auto* master = dynamic_cast<VirtualMasterAgent*>(entry->object.data());
	if (!master)
		return false;
	if (m_activeId == id)
		return true;

	deactivate();
	m_activeId = id;
	master->ActivateMasterAgent();
	emit activeChanged(id);
	qInfo().noquote() << "[MasterCore] activated:" << id;
	return true;
}

void MasterCoreHub::deactivate()
{
	const QString old = m_activeId;
	if (old.isEmpty())
		return;
	m_activeId.clear();
	if (const Entry* entry = find(old)) {
		if (auto* master = dynamic_cast<VirtualMasterAgent*>(entry->object.data()))
			master->DeactivateMasterAgent();
	}
	emit activeChanged(QString());
	qInfo().noquote() << "[MasterCore] deactivated:" << old;
}

void MasterCoreHub::clear()
{
	deactivate();
	m_entries.clear();
	emitRegistered();
}

void MasterCoreHub::emitRegistered()
{
	emit registeredChanged();
}

QString MasterCoreHub::selectedId() const
{
	const QString saved = ClientSettings::read(QStringLiteral("AgentSetting.json"))
		.value(QStringLiteral("masterBackend")).toString().trimmed();
	return saved.isEmpty() ? QStringLiteral("dsh") : saved;
}

void MasterCoreHub::setSelectedId(const QString& backendId)
{
	const QString id = backendId.trimmed();
	if (id.isEmpty())
		return;
	QJsonObject object = ClientSettings::read(QStringLiteral("AgentSetting.json"));
	object.insert(QStringLiteral("masterBackend"), id);
	ClientSettings::write(QStringLiteral("AgentSetting.json"), object);
}
