#pragma once

// InterfaceType = "com" 的执行器：JSON 传参调用 COM 自动化；组件在 regulation.json5 的 "Com" 段白名单声明。
// Linux 无 IDispatch：invoke 恒失败并说明原因，接口形状与 Windows 版一致。

#include <QJsonObject>
#include <QString>

namespace comcall
{
	// 执行一次 COM 调用。成功返回 true 并把结果写入 result；失败返回 false 且 error 携带错误信息。
	bool invoke(const QJsonObject& comConfig, const QJsonObject& args, QJsonObject& result, QString& error);
} // namespace comcall
