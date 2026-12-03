#pragma once

// DSH（DeepSeek Harness）本地 API 的 Qt 客户端（对齐 dsh 0.1.5）：一元 RPC + 认证围栏 + 单条 mux WebSocket 上的逻辑流。
// 陷阱：/api 在浏览器认证栅栏之后（cookie 只能由 GET /?token=<启动令牌> 换到，否则一律 401）；
// 逻辑流 id 必须唯一，重复会让服务端 close(1008) 关掉整条 mux。
//
// 职责边界：
//   · 本类只做 DSH 专属的 HTTP / mux / 认证 / $events / workspace / control 解析 / generic stream / terminal / RPC；
//   · 宿主接口拆成两半：虚拟接管与注入面在 MasterCoreHub（kApiClient / kMainWindow），
//     本类只实现 DSH 专属的 VirtualDshHost（kDshHost：带认证 HTTP + 服务器地址）；
//   · 解析出的领域事件统一经 MasterCoreHub::notify* 进通用层，不再由本类充当扩展宿主。
//
// 用法：setBaseUrl → openStreams → callMethod；接管期间出站仍走本类的 RPC 入口，
// 由 MasterCoreHub 按 active core 分流（内置 dsh / 扩展 sink）。

#include <QByteArray>
#include <QDebug>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QStringList>
#include <QObject>
#include <QPointer>
#include <QRunnable>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantList>
#include <functional>

#include "VirtualClass/VirtualDshHost.h"
#include "VirtualClass/VirtualMain.h"
#include "common/agent/MasterCoreHub.h"

class QNetworkAccessManager;
class QWidget;
class QNetworkReply;
class QTimer;
class QWebSocket;
class MasterCoreHub;

class DshApiClient : public QObject, public VirtualDshHost, public VirtualMain
{
	Q_OBJECT
		// 不能漏：qobject_cast<VirtualDshHost*> 只认这里列出的 IID，漏了就永远 cast 出 nullptr 且不报错
		Q_INTERFACES(VirtualDshHost VirtualMain)

public:
	// HTTP 成功但 result.ok == false 时使用
	struct RpcError
	{
		QString code;
		QString message;
	};

	explicit DshApiClient(QObject* parent = nullptr);
	~DshApiClient() override;

	// 与 MasterCoreHub 组装：事件转发与接管分流都经它；不设置时本类只能独立跑 HTTP（测试用）。
	void setMasterCoreHub(MasterCoreHub* hub);
	MasterCoreHub* masterCoreHub() const { return m_coreHub; }

	// 设置基础 URL 并启动认证握手
	void setBaseUrl(const QUrl& url);
	// 当前基础 URL
	QUrl baseUrl() const;
	// 启动令牌；认证握手靠它换 /api 的 cookie
	QString launchToken() const { return m_launchToken; }
	// 认证是否就绪（launch token 握手拿到 session cookie 之后）；市场接口在未就绪时发出去必 401。
	bool authenticated() const { return m_authenticated; }

	// 打开 mux 上的逻辑流
	void openStreams();
	// 关闭流通道（WebSocket + 全部逻辑流）
	void closeStreams();
	// 终端附着流（terminal/attach）：一条终端 = 一条逻辑流，帧是 snapshot / output / state / ack。
	// args 由 SessionCommands::terminalAttach(agentId, id) 给（别在这里拼 wire 名）。
	// 同时只保留一条：重复调用先 cancel 旧的再开新的；mux 还没连上时只记下 args 并返回。
	void openTerminalStream(const QJsonObject& attachArgs);
	// 终端 attach 流的 uplink：write/resize 以 item 帧发送。
	void sendTerminalUplink(const QJsonObject& item);
	// 关掉终端附着流（不影响终端进程本身，那要一发 terminal/close）
	void closeTerminalStream();
	// mux 已打开且 $events 收到 ready 帧
	bool isConnected() const;

	// ---- VirtualDshHost（登记名 kDshHost）----
	// 宿主已鉴权的连接（扩展拿它发带 cookie 的 HTTP）。
	QNetworkAccessManager* AuthenticatedHttp() override;
	// 服务器地址（接管态下为空：那条 DSH 已经不在了）。
	QUrl ServerBaseUrl() override;
	// 带启动令牌的启动地址：扩展跑插件 JS 时 fetch 要鉴权。
	QUrl ServerLaunchUrl() override;
	// ---- 旧 VirtualMain 兼容实现：通用事件注入转到 MasterCoreHub ----
	QString CurrentSessionId() override { return m_coreHub ? m_coreHub->CurrentSessionId() : QString(); }
	void HandleConnected() override;
	void ForwardMuxFrame(const QJsonObject& frame) override;
	void HandleTransportError(const QString& context, const QString& message) override;
	void HandleSessionSnapshot(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore) override;
	void HandleSessionProjections(const QString& sessionId, int asOfSeq, const QJsonObject& values) override;
	void HandleSessionControlBaseline(const QJsonObject& projectionsBySession) override;
	void HandleSessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq) override;
	void HandleWorkspaceSnapshot(const QJsonArray& items, const QJsonArray& archivedSessionIds) override;
	void HandleWorkspaceUpserted(const QJsonObject& workspace) override;
	void HandleWorkspaceRemoved(const QString& workspaceId) override;
	void HandleWorkspaceReordered(const QStringList& workspaceIds) override;
	void HandleWorkspaceArchiveChanged(const QJsonArray& archivedSessionIds) override;
	void CallApi(const char* owner, const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> done, std::function<void(const QString& code, const QString& message)> failed) override;
	void ExternalRefreshSessionTitles() override {}
	void ExternalShowOverlay(QWidget*) override {}
	void ExternalHideOverlay(QWidget*) override {}

	// ---- 接管期间内置 dsh 侧的收尾；由 MasterCoreHub 在切换 core 时调用 ----
	// 作废在途认证 / 断开 mux / 把等认证的请求改投扩展。
	void enterBackendTakenover();
	// 交还后复位关闭标记：要不要重新拉内置 dsh 由用户决定。
	void leaveBackendTakenover();

	// 一元 RPC：payload 是本端点的 args 内容（本类包一层 {"args": …}）；endpoint 用斜杠（"session/list"），
	// 返回裸数组的端点改用 callMethodValue。
	void callMethod(const QString& method, const QJsonObject& payload = {}, std::function<void(const QJsonObject& value)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});

	// 同 callMethod，但成功回调拿裸 JSON 值
	void callMethodValue(const QString& method, const QJsonObject& payload, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError = {});
	// 位置参数版（args 可为数组），用于 settings/update 这类方法
	void callMethodArgs(const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError = {});

	// 应答 mux 上的 Remote event（提问/审批）：rpcId 用帧里的 eventId。
	// 新版协议里 approval 的 result 是字符串 outcome，提问是 {answers:[…]}，所以另开 QJsonValue 版本。
	void respond(const QString& rpcId, const QJsonObject& value, std::function<void(const QJsonObject& receipt)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});
	void respondValue(const QString& rpcId, const QJsonValue& value, std::function<void(const QJsonObject& receipt)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});

	// ---- 通用 mux 流（通讯层只负责开/关与分发，不解释 endpoint 语义） ----
	// 返回流 id；接管态下由 MasterCoreHub 把 open 交给扩展，返回空 id。
	QString openGenericStream(const QString& endpoint, const QJsonObject& args = {});
	void closeGenericStream(const QString& streamId);

signals:
	// 通用流的原始 item / end / error；endpoint 语义由订阅方解释。
	void genericStreamItem(const QString& streamId, const QJsonValue& value);
	void genericStreamEnded(const QString& streamId);
	void genericStreamError(const QString& streamId, const QString& code, const QString& message);
	void terminalFrame(const QString& streamId, const QJsonObject& frame);
	// 流已开出（open 帧发出）；收到它就意味着"下一帧必须是 snapshot"
	void terminalStreamOpened(const QString& streamId);
	// 流结束：attachment 没了（mux 断开也算一次，之后 connected 会到）
	void terminalStreamEnded(const QString& streamId);
	// 流级错误：code 来自服务端（terminal/unavailable / terminal/control-unavailable / gateway/* …）
	void terminalStreamError(const QString& streamId, const QString& code, const QString& message);

	void jobRosterReady(const QJsonArray& jobs);

private:
	struct PendingCall
	{
		QString path;       // 只用于日志
		std::function<void(const QJsonValue& value)> onSuccess;
		std::function<void(const RpcError& error)> onError;
	};

	// 认证未就绪时挂起：服务端刚重启那一两秒直发必然 401
	struct QueuedCall
	{
		QString path;
		QJsonObject body;
		std::function<void(const QJsonValue&)> onSuccess;
		std::function<void(const RpcError&)> onError;
	};

	// 线程池里解析响应体（大 JSON 不在主线程 fromJson），完成后经 queued invokeMethod 回投主线程
	class JsonParseRunnable : public QRunnable
	{
	public:
		JsonParseRunnable(DshApiClient* client, QString rpcId, QByteArray body);
		void run() override;

	private:
		QPointer<DshApiClient> m_client;
		QString m_rpcId;
		QByteArray m_body;
	};

	void handleParsedResponse(const QString& rpcId, const QJsonDocument& doc);

	// 接管态分流：true = 已交给 MasterCoreHub，调用方立即返回。
	bool routeToHost(const QString& method, const QJsonValue& args,
		std::function<void(const QJsonValue&)> onSuccess,
		std::function<void(const RpcError&)> onError);

	QUrl makeUrl(const QString& path) const;
	void post(const QString& path, const QJsonObject& body, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError);
	// 用启动令牌换认证 cookie：GET /?token=<令牌> → 303 + Set-Cookie，之后所有 /api 请求与
	// WebSocket 握手都必须带上，否则一律 401；成功后自动 openStreams
	void startAuthHandshake();

private slots:
	void onReplyFinished();

private:
	void onStreamTextMessage(const QString& message);

	// 帧形如 {type:"open",streamId,endpoint,payload:{args}}
	void sendStreamOpen(const QString& endpoint, const QString& streamId, const QJsonObject& args = {});
	void sendStreamCancel(const QString& streamId);

	void handleEventsItem(const QJsonValue& value);
	void handleWorkspaceItem(const QJsonValue& value);
	void handleControlItem(const QJsonValue& value);
	// 第五条：terminal/follow（一帧一个终端帧，原样上抛给 TerminalBridge）
	void handleTerminalItem(const QJsonValue& value);

	void scheduleReconnect();
	// 每次 open 都必须唯一；服务端遇重复 id 会 close(1008) 关掉整条 mux
	QString nextStreamId(const QString& prefix);

	void flushAuthQueue();
	void failAuthQueue(const QString& code, const QString& message);

private:
public:
	// 给同进程的其它 HTTP 客户端复用**同一个管理器**：鉴权是 cookie（launch token 握手后写进
	// 这个管理器的 cookie jar），各用各的 NAM 就拿不到那个 cookie ⇒ 例如插件市场会被回 'host need authentication'。
	QNetworkAccessManager* networkAccessManager() const { return m_nam; }

private:
	QNetworkAccessManager* m_nam = nullptr;
	QWebSocket* m_stream = nullptr;         // /api/remote.mux（0.1.5 唯一的一条流通道）
	QUrl m_baseUrl;
	QHash<QString, PendingCall> m_pending;
	QHash<QString, PendingCall> m_parsing;  // 响应体已在后台解析、待回投
	QString m_launchToken;
	QString m_authCookie;
	bool m_authenticated = false;
	bool m_authInFlight = false;
	quint64 m_authAttempt = 0;  // 认证代次：丢掉服务端重启后晚一步回来的过期回包
	QList<QueuedCall> m_authQueue;

	QString m_clientId;
	QString m_eventsStreamId;
	QString m_workspaceStreamId;
	QString m_controlStreamId;
	QHash<QString, QString> m_genericStreams;   // streamId -> endpoint
	QString m_terminalStreamId;
	bool m_eventsReady = false;
	bool m_streamConnected = false;
	int m_streamSeq = 0;                    // 逻辑流 id 自增号
	bool m_streamClosing = false;
	QTimer* m_reconnectTimer = nullptr;
	int m_reconnectDelayMs = 1000;

	bool m_destroyed = false;
	MasterCoreHub* m_coreHub = nullptr;   // 不持有：由 ClientRuntime 组装
};
