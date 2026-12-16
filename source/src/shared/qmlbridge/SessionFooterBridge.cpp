#include "qmlbridge/SessionFooterBridge.h"

#include <QMetaMethod>
#include <QQuickItem>
#include <QStringList>

namespace
{
	bool hasProperty(QObject* object, const char* name)
	{
		return object && object->metaObject()->indexOfProperty(name) >= 0;
	}

	bool isStringProperty(QObject* object, const char* name)
	{
		const QVariant value = object ? object->property(name) : QVariant();
		return value.isValid() && value.metaType().id() == QMetaType::QString;
	}

	QQuickItem* metaSource(QQuickItem* item)
	{
		QQuickItem* current = item;
		for (int depth = 0; depth < 4 && current; ++depth) {
			if (hasProperty(current, "iconSource") || hasProperty(current, "tooltip")
				|| hasProperty(current, "label") || hasProperty(current, "description"))
				return current;
			const QList<QQuickItem*> children = current->childItems();
			if (children.isEmpty())
				break;
			current = children.first();
		}
		return item;
	}

	QString extString(QObject* item, const QList<const char*>& keys)
	{
		QQuickItem* source = metaSource(qobject_cast<QQuickItem*>(item));
		for (const char* key : keys) {
			if (isStringProperty(source, key)) {
				const QString value = source->property(key).toString();
				if (!value.isEmpty())
					return value;
			}
		}
		return QString();
	}

	QString extDescription(QObject* item)
	{
		QQuickItem* source = metaSource(qobject_cast<QQuickItem*>(item));
		if (!source)
			return QString();
		const char* key = hasProperty(source, "description") ? "description" : "subtitle";
		if (!isStringProperty(source, key))
			return QString();
		return source->property(key).toString();
	}

	QVariantMap entryMap(QQuickItem* item)
	{
		QVariantMap map;
		map.insert(QStringLiteral("iconSource"), extString(item, { "iconSource", "icon", "source" }));
		map.insert(QStringLiteral("label"), extString(item, { "tooltip", "label", "text", "title" }));
		map.insert(QStringLiteral("description"), extDescription(item));
		return map;
	}
} // namespace

SessionFooterBridge::SessionFooterBridge(QObject* parent)
	: QObject(parent)
{
}

void SessionFooterBridge::bind(QObject* actionRow, QObject* extDock, int totalInlineLimit)
{
	clearBindings();
	m_actionRow = qobject_cast<QQuickItem*>(actionRow);
	m_extDock = qobject_cast<QQuickItem*>(extDock);
	m_totalInlineLimit = totalInlineLimit;
	if (m_actionRow)
		m_connections.append(connect(m_actionRow, &QQuickItem::childrenChanged, this, &SessionFooterBridge::refresh));
	if (m_extDock)
		m_connections.append(connect(m_extDock, &QQuickItem::childrenChanged, this, &SessionFooterBridge::refresh));
	refresh();
}

void SessionFooterBridge::clearBindings()
{
	for (const QMetaObject::Connection& connection : m_connections)
		disconnect(connection);
	m_connections.clear();
	m_actionRow.clear();
	m_extDock.clear();
}

void SessionFooterBridge::refresh()
{
	int officialCount = 0;
	if (m_actionRow) {
		for (QQuickItem* child : m_actionRow->childItems()) {
			if (child && child->property("officialAction").toBool())
				++officialCount;
		}
	}
	const int inlineExtLimit = qMax(0, m_totalInlineLimit - officialCount);

	QVariantList overflow;
	QVariantList fixedOverflow;
	QVector<QPointer<QObject>> overflowTargets;
	QVector<QPointer<QObject>> fixedTargets;
	int inlineVisible = 0;
	int extensionIndex = 0;
	if (m_extDock) {
		for (QQuickItem* child : m_extDock->childItems()) {
			if (!child)
				continue;
			if (child->property("alwaysOverflow").toBool()) {
				child->setVisible(false);
				fixedOverflow.append(entryMap(child));
				fixedTargets.append(child);
				continue;
			}
			if (child->property("officialAction").toBool()) {
				child->setVisible(true);
				continue;
			}
			if (extensionIndex++ < inlineExtLimit) {
				child->setVisible(true);
				++inlineVisible;
				continue;
			}
			child->setVisible(false);
			overflow.append(entryMap(child));
			overflowTargets.append(child);
		}
	}

	const QVariantList combined = overflow + fixedOverflow;
	m_inlineCount = inlineVisible;
	m_invokeTargets = overflowTargets + fixedTargets;
	m_overflowEntries = combined;
	emit changed();
}

bool SessionFooterBridge::invokeItem(QObject* item, int depth)
{
	if (!item || depth > 4)
		return false;
	const QMetaObject* meta = item->metaObject();
	for (const char* name : { "clicked", "trigger", "invoke" }) {
		for (int i = meta->methodCount() - 1; i >= 0; --i) {
			const QMetaMethod method = meta->method(i);
			if (method.name() != QByteArray(name) || method.parameterCount() != 0)
				continue;
			if (method.invoke(item, Qt::DirectConnection))
				return true;
		}
	}
	if (auto* quickItem = qobject_cast<QQuickItem*>(item)) {
		for (QQuickItem* child : quickItem->childItems()) {
			if (invokeItem(child, depth + 1))
				return true;
		}
	}
	return false;
}

void SessionFooterBridge::invokeEntry(int index)
{
	if (index < 0 || index >= m_invokeTargets.size())
		return;
	invokeItem(m_invokeTargets.at(index).data(), 0);
}
