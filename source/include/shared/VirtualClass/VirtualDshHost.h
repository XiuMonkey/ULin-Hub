#pragma once

// DSH 专属宿主接口：内置 dsh 才有的传输与地址能力。
// 与 VirtualMain（通用注入面）分开：扩展的通用注入只依赖 VirtualMain，
// 需要带认证 HTTP / 服务器地址时再显式取 kDshHost。
// 由 DshApiClient 实现（登记名 kDshHost）。

#include <QUrl>
#include <qplugin.h>

class QNetworkAccessManager;

class VirtualDshHost
{
public:
	virtual ~VirtualDshHost() = default;

	// 宿主已鉴权的 HTTP 连接（带引擎会话 cookie）。
	virtual QNetworkAccessManager* AuthenticatedHttp() = 0;

	// 服务器地址。
	virtual QUrl ServerBaseUrl() = 0;
	virtual QUrl ServerLaunchUrl() = 0;
};
Q_DECLARE_INTERFACE(VirtualDshHost, "com.ulinhub.VirtualDshHost/1.0")
