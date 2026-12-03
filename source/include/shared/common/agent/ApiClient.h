#pragma once

// 通用 Agent API 传输层：一元 RPC（POST /api/<method>）+ 单条 /api/remote.mux WebSocket 上的逻辑流。
// 本类只负责通讯语义：baseUrl / 启动令牌 / 认证 cookie / 连接与断线重连 / RPC 回包匹配 / 逻辑流生命周期。
// 不解释任何 endpoint 的领域含义（$events、workspace/follow、session/control、session/follow … 由上层解析）。
// 陷阱：/api 在浏览器认证栅栏之后（cookie 只能由 GET /?token=<启动令牌> 换到，否则一律 401）；
// 逻辑流 id 必须唯一，重复会让服务端 close(1008) 关掉整条 mux。
// 上层用法：setBaseUrl → openTransport →（transportConnected 后）openGenericStream / callMethod。

#include <QByteArray>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QRunnable>
#include <QString>
#include <QUrl>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QTimer;
class QWebSocket;

class AgentApiClient : public QObject
{
	Q_OBJECT

public:
	// HTTP 成功但 result.ok == false 时使用
	struct RpcError
	{
		QString code;
		QString message;
	};

	explicit AgentApiClient(QObject* parent = nullptr);
	~AgentApiClient() override;

	// 设置基础 URL；带 ?token= 的启动地址会顺带把令牌取出来，基础 URL 保持干净（拼 /api 路径不能带 query）
	void setBaseUrl(const QUrl& url);
	// 当前基础 URL
	QUrl baseUrl() const { return m_baseUrl; }
	// 启动令牌；认证握手靠它换 /api 的 cookie
	QString launchToken() const { return m_launchToken; }
	// 认证是否就绪（launch token 握手拿到 session cookie 之后）；未就绪时发 /api 请求必 401
	bool authenticated() const { return m_authenticated; }

	// 同进程的其它 HTTP 客户端复用**同一个管理器**：鉴权 cookie 在它的 jar 里，
	// 各用各的 NAM 就拿不到那个 cookie。
	QNetworkAccessManager* networkAccessManager() const { return m_nam; }

	// mux 的 TCP/WebSocket 通道是否已打开（不含业务层的 ready 判定，那由上层看 $events）
	bool isTransportConnected() const { return m_streamConnected; }

	// 打开 mux：未认证且带启动令牌时先做 token→cookie 握手，成功后自动回到这里。
	// 会先 closeTransport() 清掉上一代连接与全部逻辑流，再按当前 cookie 开一条新的 mux。
	void openTransport();
	// 主动关闭 mux 与全部逻辑流：不发 transportDisconnected、不排重连（析构 / 接管 / 退出路径用）
	void closeTransport();
	// 判废在途认证代次并清掉认证 cookie（协议切换 / 接管时用；不影响排队中的 RPC）
	void resetAuthentication();

	// $events 的 clientId：应答 Remote event 时要带上；由领域层在收到 ready 帧后写入
	void setClientId(const QString& clientId) { m_clientId = clientId; }
	QString clientId() const { return m_clientId; }

	// 一元 RPC：payload 是本端点的 args 内容（本类包一层 {"args": …}）；endpoint 用斜杠（"session/list"），
	// 返回裸数组的端点改用 callMethodValue
	void callMethod(const QString& method, const QJsonObject& payload = {}, std::function<void(const QJsonObject& value)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});

	// 同 callMethod，但成功回调拿裸 JSON 值
	void callMethodValue(const QString& method, const QJsonObject& payload, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError = {});
	// 位置参数版（args 可为数组），用于 settings/update 这类方法
	void callMethodArgs(const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError = {});

	// 应答 mux 上的 Remote event（提问/审批）：rpcId 用帧里的 eventId。
	// 新版协议里 approval 的 result 是字符串 outcome，提问是 {answers:[…]}，所以另开 QJsonValue 版本。
	void respond(const QString& rpcId, const QJsonObject& value, std::function<void(const QJsonObject& receipt)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});
	void respondValue(const QString& rpcId, const QJsonValue& value, std::function<void(const QJsonObject& receipt)> onSuccess = {}, std::function<void(const RpcError& error)> onError = {});

	// ---- 通用 mux 流（通讯层只负责开/关/收发与分发，不解释 endpoint 语义） ----
	// 返回流 id（endpoint 为空时返回空 id）；流 id 每次唯一。
	QString openGenericStream(const QString& endpoint, const QJsonObject& args = {});
	void closeGenericStream(const QString& streamId);
	// 逻辑流上行 item（终端 write/resize 等）：发到同一条流；通道没开时返回 false
	bool sendGenericStreamItem(const QString& streamId, const QJsonValue& value);

	// 认证未就绪时挂起的请求在接管切换时要改投扩展：std::function 不能随信号传出去，
	// 只能由领域层提供一个同步处理器把它们接走。返回交出的条数。
	using QueuedCallHandler = std::function<void(const QString& path, const QJsonObject& body,
												 std::function<void(const QJsonValue&)> onSuccess,
												 std::function<void(const RpcError&)> onError)>;
	int drainAuthQueue(const QueuedCallHandler& handler);

signals:
	// mux 已（重新）连上；领域层在收到它之后开自己的逻辑流
	void transportConnected();
	// mux 断开（不是本端主动 close）；领域层据此清账、等重连
	void transportDisconnected();
	// 传输层错误（显示在状态行 / 聊天区）
	void transportError(const QString& context, const QString& message);
	// 流已开出（open 帧发出）；收到它意味着下一帧通常是该流的首个 item
	void streamOpened(const QString& streamId);
	// 通用流的原始 item / end / error；endpoint 语义由订阅方解释
	void streamItem(const QString& streamId, const QJsonValue& value);
	void streamEnded(const QString& streamId);
	void streamError(const QString& streamId, const QString& code, const QString& message);

private:
	struct PendingCall
	{
		QString path;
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
		JsonParseRunnable(AgentApiClient* client, QString rpcId, QByteArray body);
		void run() override;

	private:
		QPointer<AgentApiClient> m_client;
		QString m_rpcId;
		QByteArray m_body;
	};

	void handleParsedResponse(const QString& rpcId, const QJsonDocument& doc);

	QUrl makeUrl(const QString& path) const;
	void post(const QString& path, const QJsonObject& body, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError);
	// 用启动令牌换认证 cookie：GET /?token=<令牌> → 303 + Set-Cookie，之后所有 /api 请求与
	// WebSocket 握手都必须带上，否则一律 401；成功后自动 openTransport
	void startAuthHandshake();

	// 帧形如 {type:"open",streamId,endpoint,payload:{args}}；通道没开时返回 false
	bool sendStreamOpen(const QString& endpoint, const QString& streamId, const QJsonObject& args = {});
	void sendStreamCancel(const QString& streamId);

	void scheduleReconnect();
	// 每次 open 都必须唯一；服务端遇重复 id 会 close(1008) 关掉整条 mux
	QString nextStreamId(const QString& prefix);

	void flushAuthQueue();
	void failAuthQueue(const QString& code, const QString& message);

private slots:
	void onReplyFinished();

private:
	void onStreamTextMessage(const QString& message);

private:
	QNetworkAccessManager* m_nam = nullptr;
	QWebSocket* m_stream = nullptr;         // /api/remote.mux（唯一的一条流通道）
	QUrl m_baseUrl;
	QHash<QString, PendingCall> m_pending;
	QHash<QString, PendingCall> m_parsing;  // 响应体已在后台解析、待回投
	QString m_launchToken;
	QString m_authCookie;
	QString m_clientId;
	QHash<QString, QString> m_streams;      // streamId -> endpoint（通用流账本）
	bool m_authenticated = false;
	bool m_authInFlight = false;
	quint64 m_authAttempt = 0;  // 认证代次：丢掉服务端重启后晚一步回来的过期回包
	QList<QueuedCall> m_authQueue;

	bool m_streamConnected = false;
	int m_streamSeq = 0;                    // 逻辑流 id 自增号
	bool m_streamClosing = false;
	QTimer* m_reconnectTimer = nullptr;
	int m_reconnectDelayMs = 1000;

	bool m_destroyed = false;
};
