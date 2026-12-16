#include "common/agent/dsh/SessionPermissions.h"

#include "common/appearance/TranslationManager.h"

#include <QVariantMap>

QString SessionPermissions::presetFromProjection(const QJsonObject& values)
{
	return values.value(QStringLiteral("permissions")).toObject()
		.value(QStringLiteral("currentValue")).toString();
}

bool SessionPermissions::isKnownPreset(const QString& preset)
{
	return preset == QLatin1String("read-only")
		|| preset == QLatin1String("workspace-write")
		|| preset == QLatin1String("danger-full-access");
}

bool SessionPermissions::isFullAccess(const QString& preset)
{
	return preset == QLatin1String("danger-full-access");
}

QString SessionPermissions::commandForPreset(const QString& preset)
{
	return QStringLiteral("/permission ") + preset;
}

QString SessionPermissions::labelFor(const QString& preset)
{
	if (preset == QLatin1String("read-only"))
		return qtTrId("permission_read_only");
	if (preset == QLatin1String("workspace-write"))
		return qtTrId("permission_workspace_write");
	if (preset == QLatin1String("danger-full-access"))
		return qtTrId("permission_full_access");
	return qtTrId("permission_title");
}

QVariantList SessionPermissions::options()
{
	auto option = [](const char* id, const QString& label, const QString& description) {
		QVariantMap row;
		row.insert(QStringLiteral("id"), QString::fromLatin1(id));
		row.insert(QStringLiteral("label"), label);
		row.insert(QStringLiteral("description"), description);
		return row;
	};
	return {
		option("read-only", qtTrId("permission_read_only"), qtTrId("permission_read_only_desc")),
		option("workspace-write", qtTrId("permission_workspace_write"), qtTrId("permission_workspace_write_desc")),
		option("danger-full-access", qtTrId("permission_full_access"), qtTrId("permission_full_access_desc"))
	};
}
