#pragma once

// 会话权限预设：从 session/projections 里取当前值、校验/拼 /permission 命令、生成菜单与标签。
// 这些是领域规则；QmlBridge 只转发结果与保存当前 UI 状态。

#include <QJsonObject>
#include <QString>
#include <QVariantList>

class SessionPermissions
{
public:
	static QString presetFromProjection(const QJsonObject& values);
	static bool isKnownPreset(const QString& preset);
	static bool isFullAccess(const QString& preset);
	static QString commandForPreset(const QString& preset);
	static QString labelFor(const QString& preset);
	static QVariantList options();
};
