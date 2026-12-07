#pragma once

// 插件市场（/dsh-market/*）的 HTTP 客户端（无控件）：只负责请求与解析，失败时自动附带服务端诊断日志。
// GET registry/installed 与 POST install/uninstall/update/restart；分别以 registryLoaded /
// installedLoaded / operationCompleted / operationFailed 通知。

#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

class QNetworkAccessManager;

class PluginMarketClient : public QObject
{
	Q_OBJECT

public:
	explicit PluginMarketClient(QObject* parent = nullptr);

	void setBaseUrl(const QUrl& url);

	// 复用宿主 api 客户端的 QNetworkAccessManager：鉴权 cookie 在它的 cookie jar 里
	// （各用各的 NAM 会拿不到 ⇒ host need authentication）。
	void setNetworkAccessManager(QNetworkAccessManager* nam);

	// 宿主 launch token：所有 /dsh-market/* 请求带上它（见 endpointUrl）。
	void setAuthToken(const QString& token);

	// 各接口路径（也用于让调用方识别失败来源）
	static QString registryPath();
	static QString installedPath();
	static QString statusPath();
	static QString installPath();
	static QString uninstallPath();
	static QString updatePath();
	static QString restartPath();
	static QString approveBuildsPath();

	void fetchRegistry();
	void fetchInstalled();

	// 当前操作的结构化进度（/dsh-market/status：active/phase/done/total/size/downloaded/lastLine…）。
	// 市场包缺失时这个端点 404 —— 失败按"空回包"处理，不刷错误日志（调用方自己决定退回不定态）。
	void fetchStatus();
	void installPlugin(const QString& url);
	void uninstallPlugin(const QString& name);
	void updatePlugin(const QString& name);
	void restartServer();
	void approveBuilds(const QStringList& packages);

signals:
	// registry 拉取成功；source 可能是 "snapshot" / "cache" / 其它（实时数据）
	void registryLoaded(const QJsonArray& plugins, const QString& source);
	void registryFailed(const QString& error, int status);

	// 已安装列表拉取成功（name -> version）
	void installedLoaded(const QJsonObject& installed);

	// /dsh-market/status 的结果；空对象 = 当前没有可用进度（市场包没装 / 请求失败 / 无操作）
	void statusLoaded(const QJsonObject& status);

	// POST 操作成功/失败；path 用于区分具体操作
	void operationCompleted(const QString& path);
	void operationFailed(const QString& path, const QString& error, int status);

	// pnpm 拦下的构建脚本；非空时界面应提供“允许构建脚本并重试”。
	void buildsBlocked(const QStringList& packages);
	void buildsApproved(const QStringList& approved);

private:
	void post(const QString& path, const QJsonObject& body);

	// 诊断：拉取服务端 dshmarket 内存日志（5xx / 传输错误时自动触发）
	void fetchDiagnosticLogs(const QString& reason);

	// 由 baseUrl 只借 scheme/host/port 拼出接口地址（见实现里的说明）
	QUrl endpointUrl(const QString& path) const;

	QUrl m_baseUrl;

	// 宿主 launch token：新版 dshmarket(1.66.x) 要求宿主身份，否则 401
	QString m_authToken;
	QNetworkAccessManager* m_nam = nullptr;
};
