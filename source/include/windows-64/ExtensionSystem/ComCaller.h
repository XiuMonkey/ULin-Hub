#pragma once

// InterfaceType = "com" 的执行器：JSON 传参调用 COM 自动化；组件在 regulation.json5 的 "Com" 段白名单声明。
// 仅支持无状态的一次一调，结果写入 value；失败返回 false 并由 error 给出原因。

#include <QJsonObject>
#include <QString>

namespace comcall
{
	// 执行一次 COM 调用。成功返回 true 并把结果写入 result；失败返回 false 且 error 携带错误信息。
	bool invoke(const QJsonObject& comConfig, const QJsonObject& args, QJsonObject& result, QString& error);
} // namespace comcall
