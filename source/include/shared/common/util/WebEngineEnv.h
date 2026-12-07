#pragma once

// WebEngine 的 resources / locales 目录环境变量：运行时数据在 <exe>/resources/webengine，Qt 默认只认 <exe>/resources。
// 这两个值在首次建上下文时被缓存，故 QApplication 前后各设一次；路径写入走 EnvPath.h 收口本地编码问题。

#include "common/util/EnvPath.h"

#include <QFileInfo>
#include <QString>

// <appDir>/resources/webengine 里确实有 qtwebengine_resources.pak 才算数；
// 返回空表示"没有内置副本"，调用方不要设变量，让 Qt 回落到默认的 <exe>/resources。
inline QString bundledWebEngineResourcesDir(const QString& appDir)
{
	if (appDir.isEmpty())
		return QString();
	const QString dir = appDir + QStringLiteral("/resources/webengine");
	return QFileInfo::exists(dir + QStringLiteral("/qtwebengine_resources.pak")) ? dir : QString();
}

inline void applyBundledWebEngineEnv(const QString& appDir)  // 按 appDir 设置 resources / locales 两个环境变量；目录不存在就保持不动。
{
	const QString resources = bundledWebEngineResourcesDir(appDir);
	if (resources.isEmpty())
		return;

	setEnvPath("QTWEBENGINE_RESOURCES_PATH", resources);
	const QString locales = resources + QStringLiteral("/locales");
	if (QFileInfo::exists(locales))
		setEnvPath("QTWEBENGINE_LOCALES_PATH", locales);
}
