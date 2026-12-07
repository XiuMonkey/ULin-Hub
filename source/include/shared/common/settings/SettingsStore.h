#pragma once

// server/url 的持久化入口：<exe>/ClientSetting/ServerSetting.json，经 ClientSettings 原子写入。
// 文件名与键名只在此处定义；语言/主题与默认预设分别在 AppearanceSetting.json 和服务端。

#include <QString>

namespace SettingsStore
{
	QString fileName();  // 设置文件名（相对 ClientSettings::dir）

	QString serverUrl();  // 自定义 DSH 服务地址；未设置时返回空串

	void setServerUrl(const QString& url);  // 写入服务地址；传入空串表示删除该键（回到内置服务）

}
