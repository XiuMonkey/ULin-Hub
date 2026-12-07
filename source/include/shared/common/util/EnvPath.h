#pragma once

// 路径型环境变量的统一写入口：Windows 的 qputenv 走本地 8 位编码，toUtf8() 写中文路径会乱码并让 WebEngine qFatal。
// 只用于路径；开关 / 标志串（QTWEBENGINE_CHROMIUM_FLAGS 等）不走这里。

#include <QDir>
#include <QString>
#include <QtGlobal>

inline void setEnvPath(const char* name, const QString& path)  // 设置一个路径型环境变量。内部做两件事：统一 Windows 风格分隔符；按本地 8 位编码写。
{
	qputenv(name, QDir::toNativeSeparators(path).toLocal8Bit());
}
