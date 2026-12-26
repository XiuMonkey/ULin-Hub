#include "common/agent/ulincore/intuition/ContextInjector.h"

#include "common/agent/ulincore/core/Session.h"

#include <QVector>

namespace UlinCore::Intuition
{
UlinCoreContextInjector::UlinCoreContextInjector(UlinCoreSession* session)
{
	setSession(session);
}

void UlinCoreContextInjector::setSession(UlinCoreSession* session)
{
	if (m_session == session)
		return;
	m_entries.clear();
	m_session = session;
	m_sessionRevision = session ? session->historyRevision() : 0;
}

void UlinCoreContextInjector::dropIfSessionChanged()
{
	const quint64 revision = m_session ? m_session->historyRevision() : 0;
	if (revision == m_sessionRevision)
		return;
	m_entries.clear();
	m_sessionRevision = revision;
}

ContextInjectionId UlinCoreContextInjector::addEntry(const Message& message,
	const QString& source, int anchor, bool afterCurrentOutput)
{
	Entry entry;
	entry.id = m_nextId++;
	entry.message = message;
	entry.source = source;
	entry.anchor = anchor;
	entry.afterCurrentOutput = afterCurrentOutput;
	m_entries.append(entry);
	return entry.id;
}

ContextInjectionId UlinCoreContextInjector::injectBeforeNextModelOutput(const Message& message,
	const QString& source)
{
	dropIfSessionChanged();
	return addEntry(message, source, -1, false);
}

ContextInjectionId UlinCoreContextInjector::injectAfterCurrentOutput(const Message& message,
	const QString& source)
{
	dropIfSessionChanged();
	if (!m_session)
		return InvalidContextInjectionId;
	const QList<Message> messages = m_session->messages();
	int index = messages.size() - 1;
	while (index >= 0 && messages.at(index).role == Role::IntentResponse)
		--index;
	if (index < 0 || messages.at(index).role != Role::Assistant)
		return InvalidContextInjectionId;
	return addEntry(message, source, index + 1, true);
}

ContextInjectionId UlinCoreContextInjector::injectAfterContextMessage(int historyIndex,
	const Message& message, const QString& source)
{
	dropIfSessionChanged();
	if (!m_session || historyIndex < 0 || historyIndex >= m_session->messages().size())
		return InvalidContextInjectionId;
	return addEntry(message, source, historyIndex + 1, false);
}

bool UlinCoreContextInjector::remove(ContextInjectionId id)
{
	dropIfSessionChanged();
	for (int i = 0; i < m_entries.size(); ++i) {
		if (m_entries.at(i).id != id)
			continue;
		m_entries.removeAt(i);
		return true;
	}
	return false;
}

void UlinCoreContextInjector::clear()
{
	dropIfSessionChanged();
	m_entries.clear();
}

int UlinCoreContextInjector::pendingCount()
{
	dropIfSessionChanged();
	return m_entries.size();
}

QList<Message> UlinCoreContextInjector::apply(const QList<Message>& history)
{
	dropIfSessionChanged();
	QVector<QList<Message>> insertions(history.size() + 1);
	for (Entry& entry : m_entries) {
		int slot = entry.anchor;
		if (slot < 0) {
			slot = history.size();
			entry.anchor = slot;
		} else {
			if (entry.afterCurrentOutput) {
				while (slot < history.size() && history.at(slot).role == Role::IntentResponse)
					++slot;
			}
			slot = qBound(0, slot, history.size());
			entry.anchor = slot;
		}
		insertions[slot].append(entry.message);
	}

	QList<Message> result;
	result.reserve(history.size() + m_entries.size());
	for (int i = 0; i <= history.size(); ++i) {
		result.append(insertions.at(i));
		if (i < history.size())
			result.append(history.at(i));
	}
	return result;
}
}
