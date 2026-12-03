// HTTP 请求 + mux WebSocket：生成 rpcId、拆信封后回调成败
// 两条传输：RPC 走 POST /api/<method>（回包按 rpcId 匹配）；推送走 /api/remote.mux 一条 WebSocket，每条逻辑流占一个 streamId。
// 帧类型：出站 open / cancel / item，入站 item / end / error；$events 收到 ready 帧才算真正可用。
// 接管态由 MasterCoreHub 持有：本类只按 usesBackendSink() 把出站 RPC / 开流意图交给它，
// 并把解析出的领域事件经它发成通用信号。

#include "common/agent/dsh/DshApiClient.h"
#include "common/agent/MasterCoreHub.h"
#include "common/util/ConnectionManager.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QMetaObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QUuid>
#include <QWebSocket>
#include <QDebug>

DshApiClient::JsonParseRunnable::JsonParseRunnable(DshApiClient* client, QString rpcId, QByteArray body)
	: m_client(client)
	, m_rpcId(std::move(rpcId))
	, m_body(std::move(body))
{
}

void DshApiClient::JsonParseRunnable::run()   // 只做纯 JSON 解析、不碰回调，完成后回投主线程
{
	const QJsonDocument doc = QJsonDocument::fromJson(m_body);
	m_body.clear();
	if (m_client.isNull())
		return;
	QMetaObject::invokeMethod(m_client.data(),
		[client = m_client, rpcId = std::move(m_rpcId), doc]() {
			if (client)
				client->handleParsedResponse(rpcId, doc);
		},
		Qt::QueuedConnection);
}

DshApiClient::DshApiClient(QObject* parent)   // 只有 /api/remote.mux 一条 mux，各逻辑流都跑在它上面
	: QObject(parent)
	, m_nam(new QNetworkAccessManager(this))
	, m_stream(new QWebSocket)
{
	// 所有连接都用 dshRegister 具名登记：扩展接管时可凭这些固定 id 取回、替换或断开。
	dshRegister("DshApiClient.001", m_stream, &QWebSocket::textMessageReceived, this, &DshApiClient::onStreamTextMessage);
	dshRegister("DshApiClient.002", m_stream, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
		if (m_coreHub)
			m_coreHub->notifyTransportError(QStringLiteral("stream"), m_stream->errorString());
		qWarning().noquote() << "[DshApi] stream error:" << m_stream->errorString();
	});

	dshRegister("DshApiClient.003", m_stream, &QWebSocket::connected, this, [this] {
		m_streamConnected = true;
		m_reconnectDelayMs = 1000; // 连上即复位退避
		qInfo().noquote() << "[DshApi] mux connected -> opening $events + workspace/follow + session/control";
		// 三条常驻流（事件 / 工作区 / 会话投影）各有独立 streamId，每代连接重新生成，旧 id 才能被服务端安全回收。
		m_eventsStreamId = nextStreamId(QStringLiteral("events"));
		m_workspaceStreamId = nextStreamId(QStringLiteral("workspace"));
		sendStreamOpen(QStringLiteral("$events"), m_eventsStreamId);
		sendStreamOpen(QStringLiteral("workspace/follow"), m_workspaceStreamId);
		m_controlStreamId = nextStreamId(QStringLiteral("control"));
		sendStreamOpen(QStringLiteral("session/control"), m_controlStreamId);

		});
	dshRegister("DshApiClient.004", m_stream, &QWebSocket::disconnected, this, [this] {
		const int code = static_cast<int>(m_stream->closeCode());
		const QString reason = m_stream->closeReason();
		const bool wasConnected = m_streamConnected;
		m_streamConnected = false;
		m_eventsReady = false;
		qInfo().noquote() << "[DshApi] DSH stream disconnected closeCode=" << code
			<< "reason=" << reason << "wasConnected=" << wasConnected;
		if (!m_terminalStreamId.isEmpty()) {   // 终端附着流随 mux 一起没了：清账并告诉调用方（它会在 connected() 后用新 attachmentId 重开）
			const QString ended = m_terminalStreamId;
			m_terminalStreamId.clear();
			emit terminalStreamEnded(ended);
		}
		// 只有"曾经连上过"才自动重连：启动阶段就连不上交给上层重试，免得空转重连刷日志。
		if (wasConnected)  // 必须自愈：服务端遇重复 streamId 会 close(1008) 关掉整条 mux
			scheduleReconnect();
		});
}

DshApiClient::~DshApiClient()
{
	// 先立 m_destroyed 再拆连接：迟到的网络回调与线程池解析结果据此直接返回，不再碰本对象。
	m_destroyed = true;
	if (m_stream)
		disconnect(m_stream, nullptr, this, nullptr);
	closeStreams();
	delete m_stream;
}

void DshApiClient::setMasterCoreHub(MasterCoreHub* hub)
{
	m_coreHub = hub;
}

void DshApiClient::setBaseUrl(const QUrl& url)   // 服务端给的是带 ?token= 的认证 URL；令牌单独存，基础 URL 保持干净
{
	if (m_coreHub && m_coreHub->usesBackendSink()) {  // 接管态忽略它：那条地址指向即将被停掉的内置服务端
		qInfo().noquote() << "[DshApi] setBaseUrl ignored (backend taken over):"
			<< url.toString(QUrl::RemoveQuery);
		return;
	}

	m_launchToken.clear();
	const QUrlQuery query(url);
	if (query.hasQueryItem(QStringLiteral("token")))
		m_launchToken = query.queryItemValue(QStringLiteral("token"));

	m_baseUrl = url;
	m_baseUrl.setQuery(QString());   // token 已单独取出：基础 URL 必须干净，否则拼 /api 路径会带上 query
	m_baseUrl.setFragment(QString());

	m_authCookie.clear();
	m_authenticated = false;

	qInfo().noquote() << "[DshApi] baseUrl set:" << m_baseUrl.toString()
		<< "launchToken:" << (m_launchToken.isEmpty() ? QStringLiteral("(none)") : QStringLiteral("present"));
}

QUrl DshApiClient::baseUrl() const
{
	return m_baseUrl;
}

void DshApiClient::startAuthHandshake()   // 用启动令牌换 cookie；必须禁止自动跟随重定向，否则拿不到 Set-Cookie
{
	if (m_destroyed || m_authInFlight)
		return;

	if (m_launchToken.isEmpty()) {
		m_authenticated = true;
		openStreams();
		return;
	}

	m_authInFlight = true;
	const quint64 attempt = ++m_authAttempt;  // 握手代次：对不上的迟到回包直接丢，否则会覆盖新 cookie

	QUrl url = m_baseUrl;
	url.setPath(QStringLiteral("/"));
	QUrlQuery query;
	query.addQueryItem(QStringLiteral("token"), m_launchToken);
	url.setQuery(query);

	QNetworkRequest request(url);
	request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QVariant::fromValue(QNetworkRequest::ManualRedirectPolicy));
	request.setTransferTimeout(5000);  // 必须有超时：否则 m_authInFlight 永远为真、后续重试全被挡掉

	qInfo().noquote() << "[DshApi] auth handshake ->" << url.toString(QUrl::RemoveQuery) << "(token hidden)";
	QNetworkReply* reply = m_nam->get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, attempt]() {
		reply->deleteLater();
		if (m_destroyed || attempt != m_authAttempt)
			return;
		m_authInFlight = false;

		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const QByteArray header = reply->rawHeader("Set-Cookie");
		if (header.isEmpty()) {
			qWarning().noquote() << "[DshApi] auth handshake failed: HTTP" << status << reply->errorString();

			if (status == 0) {  // HTTP 0 = 传输层没连上，服务端重启期间属预期：只记日志 + 重连
				qInfo().noquote() << "[DshApi] auth handshake 瞬态失败（服务端多半在重启），稍后重试";
				scheduleReconnect();
				return;
			}

			failAuthQueue(QStringLiteral("auth"), qtTrId("server_auth_failed"));
			if (m_coreHub)
				m_coreHub->notifyTransportError(QStringLiteral("auth"), qtTrId("server_auth_failed"));
			return;
		}

		int end = header.indexOf(';');   // 只取 Set-Cookie 的第一段 name=value，Path/HttpOnly 等属性不参与后续请求
		if (end < 0)
			end = header.size();
		m_authCookie = QString::fromUtf8(header.left(end)).trimmed();
		m_authenticated = true;
		qInfo().noquote() << "[DshApi] auth cookie acquired (" << m_authCookie.size() << "chars )";
		flushAuthQueue();  // 认证就绪：把等待中的 RPC 按顺序补发
		openStreams();
		});
}

void DshApiClient::flushAuthQueue()   // 补发走的还是 post()，此时已认证，不会再入队
{
	if (m_authQueue.isEmpty())
		return;
	qInfo().noquote() << "[DshApi] flush queued RPCs:" << m_authQueue.size();
	const QList<QueuedCall> queued = m_authQueue;
	m_authQueue.clear();
	for (const QueuedCall& call : queued)
		post(call.path, call.body, call.onSuccess, call.onError);
}

void DshApiClient::failAuthQueue(const QString& code, const QString& message)
{
	// 认证彻底失败：把排队的 RPC 按原顺序逐条回错，调用方才不会永久挂起。
	if (m_authQueue.isEmpty())
		return;
	const QList<QueuedCall> queued = m_authQueue;
	m_authQueue.clear();
	for (const QueuedCall& call : queued) {
		if (call.onError)
			call.onError(RpcError{ code, message });
	}
}

void DshApiClient::openStreams()   // 带令牌但没换到 cookie 时先握手（成功后回到这里）
{
	if (m_coreHub && m_coreHub->usesBackendSink()) {  // 接管态流归扩展负责，宿主不开 mux
		qInfo().noquote() << "[DshApi] openStreams ignored (backend taken over)";
		return;
	}
	if (m_baseUrl.isEmpty()) {
		qWarning().noquote() << "[DshApi] openStreams ignored: baseUrl is empty";
		return;
	}
	if (!m_authenticated && !m_launchToken.isEmpty()) {
		qInfo().noquote() << "[DshApi] openStreams deferred: authenticating first";
		startAuthHandshake();
		return;
	}

	closeStreams();   // 先清旧连接的所有账本，再按当前 cookie 开一条新的 mux
	QNetworkRequest streamRequest(makeUrl(QStringLiteral("/api/remote.mux")));
	if (!m_authCookie.isEmpty())
		streamRequest.setRawHeader("Cookie", m_authCookie.toUtf8());
	m_streamClosing = false;  // 清掉"正在关闭"标记，重连逻辑才继续有效
	m_stream->open(streamRequest);
	qInfo().noquote() << "[DshApi] opening mux stream:" << m_baseUrl.toString();
}

QString DshApiClient::nextStreamId(const QString& prefix)   // 流 id 每次 open 必须唯一：重复 streamId 会让服务端 close(1008)
{
	++m_streamSeq;
	return QStringLiteral("%1-%2").arg(prefix).arg(m_streamSeq);
}

void DshApiClient::scheduleReconnect()
{
	if (!m_reconnectTimer) {
		m_reconnectTimer = new QTimer(this);
		m_reconnectTimer->setSingleShot(true);
		dshRegister("DshApiClient.005", m_reconnectTimer, &QTimer::timeout, this, [this] {
			if (m_destroyed || m_baseUrl.isEmpty() || m_streamClosing)
				return;
			qInfo().noquote() << "[DshApi] reconnecting mux…";
			m_authenticated = false;  // cookie 可能随连接代次失效，重连时重换一次更稳
			m_authCookie.clear();
			openStreams();
		});
	}
	if (m_reconnectTimer->isActive())
		return;

	const int delayMs = m_reconnectDelayMs;
	m_reconnectDelayMs = qMin(m_reconnectDelayMs * 2, 8000);   // 指数退避，封顶 8s，避免服务端久不恢复时空转
	qInfo().noquote() << "[DshApi] mux reconnect scheduled in" << delayMs << "ms";
	m_reconnectTimer->start(delayMs);
}

void DshApiClient::closeStreams()
{
	qInfo().noquote() << "[DshApi] closing stream channel";
	if (m_reconnectTimer)
		m_reconnectTimer->stop();
	m_streamClosing = true;
	if (m_stream)
		m_stream->close();
	m_streamConnected = false;
	m_eventsReady = false;
	m_clientId.clear();
	m_genericStreams.clear();
	m_eventsStreamId.clear();
	m_workspaceStreamId.clear();
	m_controlStreamId.clear();
	m_terminalStreamId.clear();
}

// open 帧：type / streamId / endpoint / payload.args
void DshApiClient::sendStreamOpen(const QString& endpoint, const QString& streamId, const QJsonObject& args)
{
	if (!m_streamConnected || !m_stream || streamId.isEmpty()) {
		qWarning().noquote() << "[DshApi] cannot open stream" << endpoint << "(mux not connected)";
		return;
	}

	QJsonObject payload;
	payload.insert(QStringLiteral("args"), args);
	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("open"));
	frame.insert(QStringLiteral("streamId"), streamId);
	frame.insert(QStringLiteral("endpoint"), endpoint);
	frame.insert(QStringLiteral("payload"), payload);

	qInfo().noquote() << "[DshApi] stream open ->" << endpoint << "streamId=" << streamId;
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
}

void DshApiClient::sendStreamCancel(const QString& streamId)
{
	// cancel 帧只认 streamId：服务端据此停止向该流推送并回收。
	if (!m_streamConnected || !m_stream || streamId.isEmpty())
		return;

	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("cancel"));
	frame.insert(QStringLiteral("streamId"), streamId);
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
}

QString DshApiClient::openGenericStream(const QString& endpoint, const QJsonObject& args)
{
	// 通用流：一个 endpoint 一条流，streamId→endpoint 记在 m_genericStreams，回帧时按 id 分派。
	if (endpoint.isEmpty())
		return QString();
	if (m_coreHub && m_coreHub->usesBackendSink())   // 接管态没有宿主 mux：开流意图交给通用层
		return m_coreHub->OpenGenericStream(endpoint, args);
	const QString streamId = nextStreamId(QStringLiteral("stream"));
	m_genericStreams.insert(streamId, endpoint);
	sendStreamOpen(endpoint, streamId, args);
	return streamId;
}

void DshApiClient::closeGenericStream(const QString& streamId)
{
	if (streamId.isEmpty())
		return;
	if (m_coreHub && m_coreHub->usesBackendSink()) {
		m_coreHub->CloseGenericStream(streamId);
		return;
	}
	m_genericStreams.remove(streamId);
	sendStreamCancel(streamId);
}

// 终端附着流：args 由 SessionCommands::terminalAttach(agentId, id) 给。
void DshApiClient::openTerminalStream(const QJsonObject& attachArgs)
{
	if (m_coreHub && m_coreHub->usesBackendSink()) {  // 接管态的流归扩展，宿主不开（终端也不在接管协议里）
		qInfo().noquote() << "[DshApi] openTerminalStream ignored (backend taken over)";
		return;
	}

	if (attachArgs.isEmpty()) {
		qWarning().noquote() << "[DshApi] openTerminalStream ignored: empty args";
		return;
	}

	if (!m_streamConnected) {  // 还没连上：不缓存请求，调用方在 connected() 后自己再来一次（要换新 attachmentId）
		qInfo().noquote() << "[DshApi] openTerminalStream deferred: mux not connected";
		return;
	}

	if (!m_terminalStreamId.isEmpty())  // 同时只留一条：旧的那条先 cancel
		sendStreamCancel(m_terminalStreamId);

	m_terminalStreamId = nextStreamId(QStringLiteral("terminal"));
	sendStreamOpen(QStringLiteral("terminal/attach"), m_terminalStreamId, attachArgs);
	emit terminalStreamOpened(m_terminalStreamId);
}

void DshApiClient::sendTerminalUplink(const QJsonObject& item)
{
	// 终端上行：用户输入、尺寸变更等作为 item 帧写回同一条终端流。
	if (!m_streamConnected || !m_stream || m_terminalStreamId.isEmpty() || item.isEmpty())
		return;

	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("item"));
	frame.insert(QStringLiteral("streamId"), m_terminalStreamId);
	frame.insert(QStringLiteral("value"), item);
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
}

void DshApiClient::closeTerminalStream()
{
	if (m_terminalStreamId.isEmpty())
		return;

	sendStreamCancel(m_terminalStreamId);
	m_terminalStreamId.clear();   // 本端主动关：不发 terminalStreamEnded，调用方自己知道（发它会让"关块"流程再走一遍收尾）
}

bool DshApiClient::isConnected() const   // = mux 已打开且 $events 已收到 ready 帧
{
	return m_streamConnected && m_eventsReady;
}

// 接管态分流：把出站交给通用层（MasterCoreHub 按 active core 决定 sink / 内置 dsh）。
bool DshApiClient::routeToHost(const QString& method, const QJsonValue& args,
	std::function<void(const QJsonValue&)> onSuccess,
	std::function<void(const RpcError&)> onError)
{
	if (!m_coreHub || !m_coreHub->usesBackendSink())
		return false;

	m_coreHub->CallApi(nullptr, method, args, std::move(onSuccess),
		[onError = std::move(onError)](const QString& code, const QString& message) {
			if (onError)
				onError(RpcError{ code, message });
		});
	return true;
}

// POST /api/<method>；接管态已在 callMethod* 入口分流
void DshApiClient::callMethod(const QString& method, const QJsonObject& payload, std::function<void(const QJsonObject& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (routeToHost(method, QJsonValue(payload),
		[onSuccess](const QJsonValue& value) {
			if (onSuccess)
				onSuccess(value.toObject());
		},
		std::move(onError)))
		return;

	const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);

	QJsonObject argsPayload;  // payload 必须恰好只有一个 args 对象
	argsPayload.insert(QStringLiteral("args"), payload);
	QJsonObject body;
	body.insert(QStringLiteral("type"), QStringLiteral("client-request"));
	body.insert(QStringLiteral("rpcId"), rpcId);
	body.insert(QStringLiteral("method"), method);
	body.insert(QStringLiteral("payload"), argsPayload);

	qInfo().noquote() << "[DshApi] RPC ->" << method << " rpcId=" << rpcId;
	post(QStringLiteral("/api/") + method, body,
		[onSuccess](const QJsonValue& value) {
			if (onSuccess)
				onSuccess(value.toObject());
		},
		std::move(onError));
}

// 同 callMethod，但成功回调拿裸 JSON 值
void DshApiClient::callMethodValue(const QString& method, const QJsonObject& payload, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (routeToHost(method, QJsonValue(payload), std::move(onSuccess), std::move(onError)))
		return;

	const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);

	QJsonObject argsPayload;
	argsPayload.insert(QStringLiteral("args"), payload);
	QJsonObject body;
	body.insert(QStringLiteral("type"), QStringLiteral("client-request"));
	body.insert(QStringLiteral("rpcId"), rpcId);
	body.insert(QStringLiteral("method"), method);
	body.insert(QStringLiteral("payload"), argsPayload);

	qInfo().noquote() << "[DshApi] RPC ->" << method << " rpcId=" << rpcId;
	post(QStringLiteral("/api/") + method, body, std::move(onSuccess), std::move(onError));
}

// 同 callMethodValue，但 args 可以是数组（RPC 位置参数，如 settings/update(ns, patch, rev)）
void DshApiClient::callMethodArgs(const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (routeToHost(method, args, std::move(onSuccess), std::move(onError)))
		return;

	const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	QJsonObject argsPayload;
	argsPayload.insert(QStringLiteral("args"), args);
	QJsonObject body;
	body.insert(QStringLiteral("type"), QStringLiteral("client-request"));
	body.insert(QStringLiteral("rpcId"), rpcId);
	body.insert(QStringLiteral("method"), method);
	body.insert(QStringLiteral("payload"), argsPayload);
	qInfo().noquote() << "[DshApi] RPC(args) ->" << method << " rpcId=" << rpcId;
	post(QStringLiteral("/api/") + method, body, std::move(onSuccess), std::move(onError));
}

// 通道 POST /api/$events/result；rpcId 就是帧里的 eventId
void DshApiClient::respond(const QString& rpcId, const QJsonObject& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	respondValue(rpcId, QJsonValue(value), std::move(onSuccess), std::move(onError));
}

void DshApiClient::respondValue(const QString& rpcId, const QJsonValue& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	const bool sinkActive = m_coreHub && m_coreHub->usesBackendSink();
	if (!sinkActive && m_clientId.isEmpty()) {  // 接管态必须绕过：接管后 m_clientId 恒空，应答会被吞掉
		qWarning().noquote() << "[DshApi] respond ignored: $events stream not ready";
		if (onError) {
			RpcError error;
			error.code = QStringLiteral("stream-not-ready");
			error.message = qtTrId("server_stream_not_ready");
			onError(error);
		}
		return;
	}

	// 应答信封：outcome.kind 目前只有 result；eventId 沿用请求帧里的 rpcId 命名（同一个值的两种叫法）。
	QJsonObject outcome;
	outcome.insert(QStringLiteral("kind"), QStringLiteral("result"));
	outcome.insert(QStringLiteral("value"), value);
	QJsonObject args;
	if (!m_clientId.isEmpty())  // 接管态 m_clientId 为空：干脆不带 clientId，而不是塞空串
		args.insert(QStringLiteral("clientId"), m_clientId);
	args.insert(QStringLiteral("eventId"), rpcId);
	args.insert(QStringLiteral("outcome"), outcome);

	qInfo().noquote() << "[DshApi] respond -> $events/result eventId=" << rpcId;
	callMethod(QStringLiteral("$events/result"), args, onSuccess, onError);
}

QUrl DshApiClient::makeUrl(const QString& path) const
{
	// WebSocket 与 HTTP 同 host/port：https 对应 wss，其余一律 ws。
	QUrl url = m_baseUrl;
	url.setPath(path);
	if (url.scheme() == QStringLiteral("https"))
		url.setScheme(QStringLiteral("wss"));
	else
		url.setScheme(QStringLiteral("ws"));
	return url;
}

// 回调存进 m_pending 供回包匹配，rpcId 记在 reply 上
void DshApiClient::post(const QString& path, const QJsonObject& body, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (!m_authenticated) {
		static constexpr int kMaxQueuedCalls = 256;
		if (m_authQueue.size() >= kMaxQueuedCalls) {
			qWarning().noquote() << "[DshApi] 认证未就绪、挂起队列已满，上限=" << kMaxQueuedCalls;   // 上限只进日志
			if (onError)
				onError(RpcError{ QStringLiteral("auth"), qtTrId("server_auth_queue_full") });
			return;
		}

		m_authQueue.append(QueuedCall{ path, body, std::move(onSuccess), std::move(onError) });
		qInfo().noquote() << "[DshApi] RPC queued until authenticated:" << path
			<< "queued=" << m_authQueue.size();
		if (!m_authInFlight)
			startAuthHandshake();
		return;
	}

	// 先登记再发出：回调靠 rpcId 从 m_pending 里取，漏登记的回包会被当成 unknown rpcId 丢掉。
	const QString rpcId = body.value(QStringLiteral("rpcId")).toString();
	m_pending.insert(rpcId, PendingCall{ path, std::move(onSuccess), std::move(onError), });

	QUrl url = m_baseUrl;
	url.setPath(path);
	QNetworkRequest request(url);
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	if (!m_authCookie.isEmpty())  // /api 需要认证 cookie，缺失时服务端直接 401
		request.setRawHeader("Cookie", m_authCookie.toUtf8());
	QNetworkReply* reply = m_nam->post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
	reply->setProperty("rpcId", rpcId);
	connect(reply, &QNetworkReply::finished, this, &DshApiClient::onReplyFinished);
}

void DshApiClient::onReplyFinished()
{
	QNetworkReply* reply = qobject_cast<QNetworkReply*>(sender());
	if (!reply)
		return;

	if (m_destroyed) {  // 析构期间忽略回调，避免调用已析构的接收方
		reply->deleteLater();
		return;
	}

	const QString rpcId = reply->property("rpcId").toString();
	const auto it = m_pending.constFind(rpcId);
	if (it == m_pending.constEnd()) {
		qWarning().noquote() << "[DshApi] unknown rpcId:" << rpcId;
		reply->deleteLater();
		return;
	}

	PendingCall pending = it.value();
	m_pending.erase(it);

	if (reply->error() != QNetworkReply::NoError) {
		// 独立语句：打 HTTP 状态码 + 响应正文。401 的正文会说明服务端要哪种凭据（别插进下面的 << 链里）。
		if (reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()) {
		    const int probeStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		    const QString probeBody = QString::fromUtf8(reply->readAll()).left(400);
		    qWarning().noquote() << "[DshApi] HTTP status=" << probeStatus << " body=" << probeBody;
		}
		qWarning().noquote() << "[DshApi] HTTP transport error path=" << pending.path
			<< " rpcId=" << rpcId << " url=" << reply->url().toString() << " error=" << reply->errorString();
		if (pending.onError) {
			pending.onError(RpcError{ QStringLiteral("transport"), reply->errorString(), });
		}
		reply->deleteLater();
		return;
	}

	const QByteArray body = reply->readAll();  // 解析挪到线程池：大回包 fromJson 会卡主线程
	reply->deleteLater();

	// 第二张表：解析在别的线程做，回调先挪到 m_parsing，解析结果回来时再按 rpcId 取。
	m_parsing.insert(rpcId, pending);
	auto* task = new JsonParseRunnable(this, rpcId, body);
	QThreadPool::globalInstance()->start(task);
}

// 主线程：拆 result 信封并调回调。
void DshApiClient::handleParsedResponse(const QString& rpcId, const QJsonDocument& doc)
{
	if (m_destroyed)
		return;

	const auto it = m_parsing.constFind(rpcId);
	if (it == m_parsing.constEnd()) {
		qWarning().noquote() << "[DshApi] stale parsed response rpcId=" << rpcId;
		return;
	}
	PendingCall pending = it.value();
	m_parsing.erase(it);

	const QJsonObject root = doc.object();
	qInfo().noquote() << "[DshApi] HTTP response path=" << pending.path << " rpcId=" << rpcId;

	const QJsonObject result = root.value(QStringLiteral("result")).toObject();
	// 成功信封 { result: { ok:true, value } }，失败 { result: { ok:false, error:{ code, message } } }。
	if (result.value(QStringLiteral("ok")).toBool()) {
		if (pending.onSuccess)
			pending.onSuccess(result.value(QStringLiteral("value")));
	}
	else {
		const QJsonObject errorObj = result.value(QStringLiteral("error")).toObject();
		if (pending.onError) {
			pending.onError(RpcError{ errorObj.value(QStringLiteral("code")).toString(), errorObj.value(QStringLiteral("message")).toString(), });
		}
	}
}

QNetworkAccessManager* DshApiClient::AuthenticatedHttp()
{
	return m_nam;
}

QUrl DshApiClient::ServerBaseUrl()
{
	// 接管态下恒为空：那条 DSH 已经不在了，回显只会误导用户
	if (m_coreHub && m_coreHub->usesBackendSink())
		return QUrl();
	return m_baseUrl;
}

QUrl DshApiClient::ServerLaunchUrl()
{
	QUrl url = ServerBaseUrl();
	if (url.isEmpty())
		return url;
	if (!launchToken().isEmpty()) {
		QUrlQuery query;
		query.addQueryItem(QStringLiteral("token"), launchToken());
		url.setQuery(query);
	}
	return url;
}

void DshApiClient::enterBackendTakenover()
{
	// 把内置 DSH 那边已经开始的事全部作废，并把等认证的请求改投扩展。
	// 接管到来时内置服务端已起来过：baseUrlReady / 认证握手 / 开流可能都已发生
	++m_authAttempt;  // ① 认证握手：判废在途那一代，清掉 cookie 与在途标记
	m_authInFlight = false;
	m_authenticated = false;
	m_authCookie.clear();

	if (m_reconnectTimer)  // ② 先停重连、再关 mux，否则会被当成意外断线并重连
		m_reconnectTimer->stop();
	m_streamClosing = true;
	if (m_stream)
		m_stream->close();
	closeStreams();  // 只清本地账本

	if (!m_authQueue.isEmpty()) {  // ③ 还在等认证的请求不会走接管路径，按新后端重新下发
		const QList<QueuedCall> queued = m_authQueue;
		m_authQueue.clear();
		qInfo().noquote() << "[DshApi] 接管态：把" << queued.size() << "条等待认证的请求改投扩展";
		for (const QueuedCall& call : queued) {
			if (!m_coreHub)
				break;
			const QJsonObject payload = call.body.value(QStringLiteral("payload")).toObject();
			m_coreHub->CallApi(nullptr,
				call.body.value(QStringLiteral("method")).toString(),
				payload.value(QStringLiteral("args")),
				call.onSuccess,
				[onError = call.onError](const QString& code, const QString& message) {
					if (onError)
						onError(RpcError{ code, message });
				});
		}
	}
}

void DshApiClient::leaveBackendTakenover()   // 刻意不重启内置 DSH：要不要拉回来由用户决定
{
	m_streamClosing = false;
}

void DshApiClient::handleEventsItem(const QJsonValue& value)   // waterfall 是需要回执的审批/提问，翻成旧帧交给 UI
{
	const QJsonObject item = value.toObject();
	const QString type = item.value(QStringLiteral("type")).toString();

	if (type == QStringLiteral("ready")) {
		// ready 帧带回 clientId：respond() 的应答要带上它，且只有收到 ready 才算 isConnected()。
		m_clientId = item.value(QStringLiteral("clientId")).toString();
		m_eventsReady = true;
		qInfo().noquote() << "[DshApi] $events ready, clientId=" << m_clientId;
		if (m_coreHub)
			m_coreHub->notifyConnected();
		return;
	}

	if (type == QStringLiteral("emit")) {
		const QString eventName = item.value(QStringLiteral("event")).toString();
		const QJsonValue eventData = item.value(QStringLiteral("data"));
		qInfo().noquote() << "[DshApi] emit event:" << eventName;

		// $events 的 emit 分支原来只记事件名，api-session/error 的 code/message
		// 被丢掉，UI 只看到"回合结束"但没有原因。把 error 负载记下来，
		// 并按 ChatController 认的 session/event 帧转发一次。
		if (eventName == QStringLiteral("api-session/error")) {
			qWarning().noquote()
				<< "[DshApi] api-session/error payload:"
				<< QJsonDocument(eventData.toObject()).toJson(QJsonDocument::Compact);

			QJsonObject event;
			event.insert(QStringLiteral("type"), eventName);
			event.insert(QStringLiteral("data"), eventData);

			QJsonObject payload;
			payload.insert(QStringLiteral("type"), QStringLiteral("session/event"));
			payload.insert(QStringLiteral("sessionId"), item.value(QStringLiteral("sessionId")).toString());
			payload.insert(QStringLiteral("event"), event);

			QJsonObject frame;
			frame.insert(QStringLiteral("payload"), payload);
			if (m_coreHub)
				m_coreHub->notifyMuxFrame(frame);
		}
		return;
	}

	if (type == QStringLiteral("waterfall")) {
		const QString event = item.value(QStringLiteral("event")).toString();
		const QString eventId = item.value(QStringLiteral("eventId")).toString();
		const QString agentId = item.value(QStringLiteral("agentId")).toString();

		QJsonObject payload = item.value(QStringLiteral("request")).toObject();
		if (!payload.contains(QStringLiteral("sessionId")) && !agentId.isEmpty())  // 帧上的 agentId 就是 SessionId，请求体没带时补上
			payload.insert(QStringLiteral("sessionId"), agentId);

		QString legacyType;
		if (event == QStringLiteral("approval/request"))
			legacyType = QStringLiteral("approval/requested");
		else if (event == QStringLiteral("user-questions/request"))
			legacyType = QStringLiteral("question/requested");
		if (legacyType.isEmpty())
			return;
		payload.insert(QStringLiteral("type"), legacyType);

		QJsonObject legacyFrame;
		legacyFrame.insert(QStringLiteral("rpcId"), eventId);
		legacyFrame.insert(QStringLiteral("payload"), payload);
		if (m_coreHub)
			m_coreHub->notifyMuxFrame(legacyFrame);
	}
}

void DshApiClient::handleWorkspaceItem(const QJsonValue& value)
{
	const QJsonObject frame = value.toObject();
	const QString type = frame.value(QStringLiteral("type")).toString();

	if (type == QStringLiteral("baseline")) {
		const QJsonObject baseline = frame.value(QStringLiteral("value")).toObject();

		// 三个 payload 同源同帧：items + archivedSessionIds + pinnedSessionIds（置顶集合，保序、最近置顶的在前）。
		// ⚠️ pinnedSessionIds 必须一起转：漏掉它会话栏"置顶"段永远出不来。
		if (m_coreHub)
			m_coreHub->notifyWorkspaceSnapshot(baseline.value(QStringLiteral("items")).toArray(),
				baseline.value(QStringLiteral("archivedSessionIds")).toArray(),
				baseline.value(QStringLiteral("pinnedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("upsert")) {   // upsert/remove 是单个 workspace 的增量；下面 archived/pinned/order 是集合级快照，整体替换
		if (m_coreHub)
			m_coreHub->notifyWorkspaceUpserted(frame.value(QStringLiteral("workspace")).toObject());
		return;
	}

	if (type == QStringLiteral("remove")) {
		if (m_coreHub)
			m_coreHub->notifyWorkspaceRemoved(frame.value(QStringLiteral("workspaceId")).toString());
		return;
	}

	if (type == QStringLiteral("archived")) {
		if (m_coreHub)
			m_coreHub->notifyWorkspaceArchiveChanged(frame.value(QStringLiteral("archivedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("pinned")) {   // 置顶集合增量帧：帧里是完整集合（不是 diff），接收方整体替换即可
		if (m_coreHub)
			m_coreHub->notifyWorkspacePinnedChanged(frame.value(QStringLiteral("pinnedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("order")) {
		QStringList workspaceIds;
		for (const auto& value : frame.value(QStringLiteral("workspaceIds")).toArray())
			workspaceIds.append(value.toString());
		if (m_coreHub)
			m_coreHub->notifyWorkspaceReordered(workspaceIds);
		return;
	}
}

void DshApiClient::handleControlItem(const QJsonValue& value)   // baseline 是活会话的现算投影快照，之后靠 projection 帧推送；冷会话由 follow 快照兜底
{
	const QJsonObject frame = value.toObject();
	const QString type = frame.value(QStringLiteral("type")).toString();

	if (type == QStringLiteral("baseline")) {
		const QJsonObject baseline = frame.value(QStringLiteral("value")).toObject();
		const QJsonObject projections = baseline.value(QStringLiteral("projections")).toObject();
		qInfo().noquote() << "[DshApi] session/control baseline sessions=" << projections.size();
		if (!projections.isEmpty() && m_coreHub)
			m_coreHub->notifySessionControlBaseline(projections);
		return;
	}

	if (type == QStringLiteral("projection")) {
		// 单键增量：seq 由接收方用来丢弃乱序或重复的推送。
		const QString sessionId = frame.value(QStringLiteral("sessionId")).toString();
		const QString key = frame.value(QStringLiteral("key")).toString();
		if (sessionId.isEmpty() || key.isEmpty())
			return;

		if (m_coreHub)
			m_coreHub->notifySessionProjectionChanged(sessionId, key, frame.value(QStringLiteral("value")), frame.value(QStringLiteral("seq")).toInt());
		return;
	}
}

void DshApiClient::handleTerminalItem(const QJsonValue& value)
{
	// 终端帧原样上抛：payload 结构由终端控制层自己解释，本类只负责带上是哪条流。
	const QJsonObject frame = value.toObject();
	if (frame.isEmpty())
		return;

	emit terminalFrame(m_terminalStreamId, frame);
}

void DshApiClient::onStreamTextMessage(const QString& message)
{
	// 入站帧统一是 { type, streamId, ... }；item 的负载在 value 里，按 streamId 分派给各自的 handler。
	const QJsonObject frame = QJsonDocument::fromJson(message.toUtf8()).object();
	const QString streamType = frame.value(QStringLiteral("type")).toString();
	const QString streamId = frame.value(QStringLiteral("streamId")).toString();
	if (frame.isEmpty()) {
		qWarning().noquote() << "[DshApi] empty frame received";
		return;
	}

	if (streamType == QStringLiteral("item")) {
		const QJsonValue streamValue = frame.value(QStringLiteral("value"));
		if (streamId == m_eventsStreamId)
			handleEventsItem(streamValue);
		else if (streamId == m_workspaceStreamId)
			handleWorkspaceItem(streamValue);
		else if (streamId == m_controlStreamId)
			handleControlItem(streamValue);
		else if (m_genericStreams.contains(streamId))
			emit genericStreamItem(streamId, streamValue);
		else if (!m_terminalStreamId.isEmpty() && streamId == m_terminalStreamId)
			handleTerminalItem(streamValue);
	}
	else if (streamType == QStringLiteral("end")) {
		qInfo().noquote() << "[DshApi] stream ended:" << streamId;
		if (!m_terminalStreamId.isEmpty() && streamId == m_terminalStreamId) {
			m_terminalStreamId.clear();
			emit terminalStreamEnded(streamId);
		}
	}
	else if (streamType == QStringLiteral("error")) {
		const QJsonObject streamError = frame.value(QStringLiteral("error")).toObject();
		const QString code = streamError.value(QStringLiteral("code")).toString();
		const QString detail = streamError.value(QStringLiteral("message")).toString();
		qWarning().noquote() << "[DshApi] stream error" << streamId << code << detail;
		if (m_genericStreams.contains(streamId)) {
			emit genericStreamError(streamId, code, detail);
			m_genericStreams.remove(streamId);
		}

		// 终端流的错误按流级上抛（terminal/unavailable、terminal/control-unavailable、gateway/* …），
		// 别混进通用的 transportError：那些错误不该被当成"传输断了"去驱动重连。
		if (!m_terminalStreamId.isEmpty() && streamId == m_terminalStreamId) {
			m_terminalStreamId.clear();
			emit terminalStreamError(streamId, code, detail);
		}

		// 名册流失败（典型：profile 里没挂 job-controller ⇒ gateway/service-unavailable）统一按流级错误上报。
		if (m_coreHub)
			m_coreHub->notifyTransportError(QStringLiteral("stream"), QStringLiteral("%1: %2").arg(code, detail));
	}
	else {
		qWarning().noquote() << "[DshApi] unknown mux frame type:" << streamType;
	}
}

// ---- 旧 VirtualMain 兼容转发（供已编译的扩展继续使用 kMainWindow）----
void DshApiClient::HandleConnected()
{
	if (m_coreHub)
		m_coreHub->HandleConnected();
}

void DshApiClient::ForwardMuxFrame(const QJsonObject& frame)
{
	if (m_coreHub)
		m_coreHub->ForwardMuxFrame(frame);
}

void DshApiClient::HandleTransportError(const QString& context, const QString& message)
{
	if (m_coreHub)
		m_coreHub->HandleTransportError(context, message);
}

void DshApiClient::HandleSessionSnapshot(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore)
{
	if (m_coreHub)
		m_coreHub->HandleSessionSnapshot(sessionId, cursor, records, hasMore);
}

void DshApiClient::HandleSessionProjections(const QString& sessionId, int asOfSeq, const QJsonObject& values)
{
	if (m_coreHub)
		m_coreHub->HandleSessionProjections(sessionId, asOfSeq, values);
}

void DshApiClient::HandleSessionControlBaseline(const QJsonObject& projectionsBySession)
{
	if (m_coreHub)
		m_coreHub->HandleSessionControlBaseline(projectionsBySession);
}

void DshApiClient::HandleSessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq)
{
	if (m_coreHub)
		m_coreHub->HandleSessionProjectionChanged(sessionId, key, value, seq);
}

void DshApiClient::HandleWorkspaceSnapshot(const QJsonArray& items, const QJsonArray& archivedSessionIds)
{
	if (m_coreHub)
		m_coreHub->HandleWorkspaceSnapshot(items, archivedSessionIds);
}

void DshApiClient::HandleWorkspaceUpserted(const QJsonObject& workspace)
{
	if (m_coreHub)
		m_coreHub->HandleWorkspaceUpserted(workspace);
}

void DshApiClient::HandleWorkspaceRemoved(const QString& workspaceId)
{
	if (m_coreHub)
		m_coreHub->HandleWorkspaceRemoved(workspaceId);
}

void DshApiClient::HandleWorkspaceReordered(const QStringList& workspaceIds)
{
	if (m_coreHub)
		m_coreHub->HandleWorkspaceReordered(workspaceIds);
}

void DshApiClient::HandleWorkspaceArchiveChanged(const QJsonArray& archivedSessionIds)
{
	if (m_coreHub)
		m_coreHub->HandleWorkspaceArchiveChanged(archivedSessionIds);
}

void DshApiClient::CallApi(const char* owner, const QString& method, const QJsonValue& args,
	std::function<void(const QJsonValue& value)> done,
	std::function<void(const QString& code, const QString& message)> failed)
{
	if (m_coreHub) {
		m_coreHub->CallApi(owner, method, args, std::move(done), std::move(failed));
		return;
	}
	if (failed)
		failed(QStringLiteral("no-host"), QStringLiteral("master core host unavailable"));
}