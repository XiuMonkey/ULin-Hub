#pragma once

// 调试/探针环境变量的统一入口：空、0、false 视为关闭，其余非空值视为开启。
// 探针只写日志不参与业务判断；其他模块统一走这里，便于查看与清理命名。

#include <QString>

class Debugger
{
public:
	static bool enabled(const char* envName);
	static QString envValue(const char* envName, const QString& fallback = QString());

	static bool uiProbeEnabled();  // UI：帧级布局/滚动探针（ULINHUB_UI_PROBE）

	static bool attachProbeEnabled();  // 附件/prompt 调试（DSH_ULIN_ATTACH_PROBE）

	static void log(const QString& tag, const QString& detail);  // 统一的探针日志格式：[tag] detail
};
