// HTTP 请求 + mux WebSocket：生成 rpcId、拆信封后回调成败
// 两条传输：RPC 走 POST /api/<method>（回包按 rpcId 匹配）；推送走 /api/remote.mux 一条 WebSocket，每条逻辑流占一个 streamId。
// 帧类型：出站 open / cancel / item，入站 item / end / error。
// 本文件不解释 endpoint 语义：$events 的 ready、session/follow 的 snapshot 等都归上层 DshApiClient。

#include "common/agent/ApiClient.h"

#include "common/util/ConnectionManager.h"

#include <QAbstractSocket>
#include <QCoreApplication>
#include <QDebug>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QList>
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

AgentApiClient::JsonParseRunnable::JsonParseRunnable(AgentApiClient* client, QString rpcId, QByteArray body)
	: m_client(client)
	, m_rpcId(std::move(rpcId))
	, m_body(std::move(body))
{
}

void AgentApiClient::JsonParseRunnable::run()   // 只做纯 JSON 解析、不碰回调，完成后回投主线程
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

AgentApiClient::AgentApiClient(QObject* parent)
	: QObject(parent)
	, m_nam(new QNetworkAccessManager(this))
	, m_stream(new QWebSocket)   // 只有 /api/remote.mux 一条 mux，各逻辑流都跑在它上面
{
	// 连接用 dshRegister 具名登记：扩展接管时可凭这些固定 id 取回、替换或断开。
	// 索引沿用历史上 DshApiClient 的编号 —— 扩展侧可能按它接管过，改名等于让那些接管静默失效。
	dshRegister("DshApiClient.001", m_stream, &QWebSocket::textMessageReceived, this, &AgentApiClient::onStreamTextMessage);
	dshRegister("DshApiClient.002", m_stream, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
		emit transportError(QStringLiteral("stream"), m_stream->errorString());
		qWarning().noquote() << "[AgentApi] stream error:" << m_stream->errorString();
	});

	dshRegister("DshApiClient.003", m_stream, &QWebSocket::connected, this, [this] {
		m_streamConnected = true;
		m_reconnectDelayMs = 1000;   // 连上即复位退避
		qInfo().noquote() << "[AgentApi] mux connected:" << m_baseUrl.toString();
		emit transportConnected();
	});
	dshRegister("DshApiClient.004", m_stream, &QWebSocket::disconnected, this, [this] {
		const int code = static_cast<int>(m_stream->closeCode());
		const QString reason = m_stream->closeReason();
		const bool wasConnected = m_streamConnected;
		const bool intentional = m_streamClosing;   // closeTransport 引起的断开：不重连、不上抛
		m_streamConnected = false;
		m_streamClosing = false;
		qInfo().noquote() << "[AgentApi] mux disconnected closeCode=" << code
			<< "reason=" << reason << "wasConnected=" << wasConnected
			<< "intentional=" << intentional;
		if (intentional)
			return;
		emit transportDisconnected();
		// 只有"曾经连上过"才自动重连：启动阶段就连不上交给上层重试，免得空转重连刷日志。
		if (wasConnected)
			scheduleReconnect();
	});
}

AgentApiClient::~AgentApiClient()
{
	// 先立 m_destroyed 再拆连接：迟到的网络回调与线程池解析结果据此直接返回，不再碰本对象。
	m_destroyed = true;
	if (m_reconnectTimer)
		m_reconnectTimer->stop();
	if (m_stream) {
		disconnect(m_stream, nullptr, this, nullptr);
		m_stream->close();
		delete m_stream;
		m_stream = nullptr;
	}
}

void AgentApiClient::setBaseUrl(const QUrl& url)   // 服务端给的是带 ?token= 的认证 URL；令牌单独存，基础 URL 保持干净
{
	m_launchToken.clear();
	const QUrlQuery query(url);
	if (query.hasQueryItem(QStringLiteral("token")))
		m_launchToken = query.queryItemValue(QStringLiteral("token"));

	m_baseUrl = url;
	m_baseUrl.setQuery(QString());   // token 已单独取出：基础 URL 必须干净，否则拼 /api 路径会带上 query
	m_baseUrl.setFragment(QString());

	m_authCookie.clear();
	m_authenticated = false;

	qInfo().noquote() << "[AgentApi] baseUrl set:" << m_baseUrl.toString()
		<< "launchToken:" << (m_launchToken.isEmpty() ? QStringLiteral("(none)") : QStringLiteral("present"));
}

void AgentApiClient::resetAuthentication()
{
	++m_authAttempt;   // 判废在途那一代：迟到的握手回包不再写 cookie
	m_authInFlight = false;
	m_authenticated = false;
	m_authCookie.clear();
}

void AgentApiClient::startAuthHandshake()   // 用启动令牌换 cookie；必须禁止自动跟随重定向，否则拿不到 Set-Cookie
{
	if (m_destroyed || m_authInFlight)
		return;

	if (m_launchToken.isEmpty()) {
		m_authenticated = true;
		openTransport();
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

	qInfo().noquote() << "[AgentApi] auth handshake ->" << url.toString(QUrl::RemoveQuery) << "(token hidden)";
	QNetworkReply* reply = m_nam->get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, attempt]() {
		reply->deleteLater();
		if (m_destroyed || attempt != m_authAttempt)
			return;
		m_authInFlight = false;

		const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		const QByteArray header = reply->rawHeader("Set-Cookie");
		if (header.isEmpty()) {
			qWarning().noquote() << "[AgentApi] auth handshake failed: HTTP" << status << reply->errorString();

			if (status == 0) {  // HTTP 0 = 传输层没连上，服务端重启期间属预期：只记日志 + 重连
				qInfo().noquote() << "[AgentApi] auth handshake 瞬态失败（服务端多半在重启），稍后重试";
				scheduleReconnect();
				return;
			}

			failAuthQueue(QStringLiteral("auth"), qtTrId("server_auth_failed"));
			emit transportError(QStringLiteral("auth"), qtTrId("server_auth_failed"));
			return;
		}

		int end = header.indexOf(';');   // 只取 Set-Cookie 的第一段 name=value，Path/HttpOnly 等属性不参与后续请求
		if (end < 0)
			end = header.size();
		m_authCookie = QString::fromUtf8(header.left(end)).trimmed();
		m_authenticated = true;
		qInfo().noquote() << "[AgentApi] auth cookie acquired (" << m_authCookie.size() << "chars )";
		flushAuthQueue();  // 认证就绪：把等待中的 RPC 按顺序补发
		openTransport();
	});
}

void AgentApiClient::flushAuthQueue()   // 补发走的还是 post()，此时已认证，不会再入队
{
	if (m_authQueue.isEmpty())
		return;
	qInfo().noquote() << "[AgentApi] flush queued RPCs:" << m_authQueue.size();
	const QList<QueuedCall> queued = m_authQueue;
	m_authQueue.clear();
	for (const QueuedCall& call : queued)
		post(call.path, call.body, call.onSuccess, call.onError);
}

void AgentApiClient::failAuthQueue(const QString& code, const QString& message)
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

int AgentApiClient::drainAuthQueue(const QueuedCallHandler& handler)
{
	if (!handler || m_authQueue.isEmpty())
		return 0;
	const QList<QueuedCall> queued = m_authQueue;
	m_authQueue.clear();
	for (const QueuedCall& call : queued)
		handler(call.path, call.body, call.onSuccess, call.onError);
	return queued.size();
}

void AgentApiClient::openTransport()
{
	if (m_destroyed)
		return;

	if (m_baseUrl.isEmpty()) {
		qWarning().noquote() << "[AgentApi] openTransport ignored: baseUrl is empty";
		return;
	}
	if (!m_authenticated && !m_launchToken.isEmpty()) {
		qInfo().noquote() << "[AgentApi] openTransport deferred: authenticating first";
		startAuthHandshake();
		return;
	}

	closeTransport();   // 先清旧连接的所有账本，再按当前 cookie 开一条新的 mux
	QNetworkRequest streamRequest(makeUrl(QStringLiteral("/api/remote.mux")));
	if (!m_authCookie.isEmpty())
		streamRequest.setRawHeader("Cookie", m_authCookie.toUtf8());
	m_streamClosing = false;  // 清掉"正在关闭"标记，重连逻辑才继续有效
	m_stream->open(streamRequest);
	qInfo().noquote() << "[AgentApi] opening mux stream:" << m_baseUrl.toString();
}

void AgentApiClient::closeTransport()
{
	qInfo().noquote() << "[AgentApi] closing stream channel";
	if (m_reconnectTimer)
		m_reconnectTimer->stop();
	if (m_stream) {
		if (m_stream->state() != QAbstractSocket::UnconnectedState) {
			m_streamClosing = true;   // 吞掉这次 disconnected：不重连、不上抛（领域层自己会清账）
			m_stream->close();
		}
		else {
			m_streamClosing = false;
			m_stream->abort();
		}
	}
	m_streamConnected = false;
	m_streams.clear();
	m_clientId.clear();
}

QString AgentApiClient::nextStreamId(const QString& prefix)   // 流 id 每次 open 必须唯一：重复 streamId 会让服务端 close(1008)
{
	++m_streamSeq;
	return QStringLiteral("%1-%2").arg(prefix).arg(m_streamSeq);
}

void AgentApiClient::scheduleReconnect()
{
	if (!m_reconnectTimer) {
		m_reconnectTimer = new QTimer(this);
		m_reconnectTimer->setSingleShot(true);
		dshRegister("DshApiClient.005", m_reconnectTimer, &QTimer::timeout, this, [this] {
			if (m_destroyed || m_baseUrl.isEmpty() || m_streamClosing)
				return;
			qInfo().noquote() << "[AgentApi] reconnecting mux…";
			m_authenticated = false;  // cookie 可能随连接代次失效，重连时重换一次更稳
			m_authCookie.clear();
			openTransport();
		});
	}
	if (m_reconnectTimer->isActive())
		return;

	const int delayMs = m_reconnectDelayMs;
	m_reconnectDelayMs = qMin(m_reconnectDelayMs * 2, 8000);   // 指数退避，封顶 8s，避免服务端久不恢复时空转
	qInfo().noquote() << "[AgentApi] mux reconnect scheduled in" << delayMs << "ms";
	m_reconnectTimer->start(delayMs);
}

// open 帧：type / streamId / endpoint / payload.args
bool AgentApiClient::sendStreamOpen(const QString& endpoint, const QString& streamId, const QJsonObject& args)
{
	if (!m_streamConnected || !m_stream || streamId.isEmpty()) {
		qWarning().noquote() << "[AgentApi] cannot open stream" << endpoint << "(mux not connected)";
		return false;
	}

	QJsonObject payload;
	payload.insert(QStringLiteral("args"), args);
	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("open"));
	frame.insert(QStringLiteral("streamId"), streamId);
	frame.insert(QStringLiteral("endpoint"), endpoint);
	frame.insert(QStringLiteral("payload"), payload);

	qInfo().noquote() << "[AgentApi] stream open ->" << endpoint << "streamId=" << streamId;
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
	return true;
}

void AgentApiClient::sendStreamCancel(const QString& streamId)
{
	// cancel 帧只认 streamId：服务端据此停止向该流推送并回收。
	if (!m_streamConnected || !m_stream || streamId.isEmpty())
		return;

	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("cancel"));
	frame.insert(QStringLiteral("streamId"), streamId);
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
}

QString AgentApiClient::openGenericStream(const QString& endpoint, const QJsonObject& args)
{
	// 通用流：一个 endpoint 一条流，streamId→endpoint 记账，回帧时按 id 分派。
	if (endpoint.isEmpty())
		return QString();

	const QString streamId = nextStreamId(QStringLiteral("stream"));
	m_streams.insert(streamId, endpoint);
	if (sendStreamOpen(endpoint, streamId, args))
		emit streamOpened(streamId);
	return streamId;
}

void AgentApiClient::closeGenericStream(const QString& streamId)
{
	if (streamId.isEmpty())
		return;
	m_streams.remove(streamId);
	sendStreamCancel(streamId);
}

bool AgentApiClient::sendGenericStreamItem(const QString& streamId, const QJsonValue& value)
{
	// 逻辑流上行：用户输入、尺寸变更等作为 item 帧写回同一条流。
	if (!m_streamConnected || !m_stream || streamId.isEmpty())
		return false;

	QJsonObject frame;
	frame.insert(QStringLiteral("type"), QStringLiteral("item"));
	frame.insert(QStringLiteral("streamId"), streamId);
	frame.insert(QStringLiteral("value"), value);
	m_stream->sendTextMessage(QString::fromUtf8(QJsonDocument(frame).toJson(QJsonDocument::Compact)));
	return true;
}

// POST /api/<method>
void AgentApiClient::callMethod(const QString& method, const QJsonObject& payload, std::function<void(const QJsonObject& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	callMethodValue(method, payload,
		[onSuccess](const QJsonValue& value) {
			if (onSuccess)
				onSuccess(value.toObject());
		},
		std::move(onError));
}

// 同 callMethod，但成功回调拿裸 JSON 值
void AgentApiClient::callMethodValue(const QString& method, const QJsonObject& payload, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	callMethodArgs(method, QJsonValue(payload), std::move(onSuccess), std::move(onError));
}

// 同 callMethodValue，但 args 可以是数组（RPC 位置参数，如 settings/update(ns, patch, rev)）
void AgentApiClient::callMethodArgs(const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	QJsonObject argsPayload;  // payload 必须恰好只有一个 args
	argsPayload.insert(QStringLiteral("args"), args);
	QJsonObject body;
	body.insert(QStringLiteral("type"), QStringLiteral("client-request"));
	body.insert(QStringLiteral("rpcId"), rpcId);
	body.insert(QStringLiteral("method"), method);
	body.insert(QStringLiteral("payload"), argsPayload);
	qInfo().noquote() << "[AgentApi] RPC ->" << method << " rpcId=" << rpcId;
	post(QStringLiteral("/api/") + method, body, std::move(onSuccess), std::move(onError));
}

// 通道 POST /api/$events/result；rpcId 就是帧里的 eventId
void AgentApiClient::respond(const QString& rpcId, const QJsonObject& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	respondValue(rpcId, QJsonValue(value), std::move(onSuccess), std::move(onError));
}

void AgentApiClient::respondValue(const QString& rpcId, const QJsonValue& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	// 应答信封：outcome.kind 目前只有 result；eventId 沿用请求帧里的 rpcId 命名（同一个值的两种叫法）。
	QJsonObject outcome;
	outcome.insert(QStringLiteral("kind"), QStringLiteral("result"));
	outcome.insert(QStringLiteral("value"), value);
	QJsonObject args;
	if (!m_clientId.isEmpty())  // $events 没 ready 时没有 clientId：干脆不带，而不是塞空串
		args.insert(QStringLiteral("clientId"), m_clientId);
	args.insert(QStringLiteral("eventId"), rpcId);
	args.insert(QStringLiteral("outcome"), outcome);

	qInfo().noquote() << "[AgentApi] respond -> $events/result eventId=" << rpcId;
	callMethod(QStringLiteral("$events/result"), args, std::move(onSuccess), std::move(onError));
}

QUrl AgentApiClient::makeUrl(const QString& path) const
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
void AgentApiClient::post(const QString& path, const QJsonObject& body, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (!m_authenticated) {
		static constexpr int kMaxQueuedCalls = 256;
		if (m_authQueue.size() >= kMaxQueuedCalls) {
			qWarning().noquote() << "[AgentApi] 认证未就绪、挂起队列已满，上限=" << kMaxQueuedCalls;   // 上限只进日志
			if (onError)
				onError(RpcError{ QStringLiteral("auth"), qtTrId("server_auth_queue_full") });
			return;
		}

		m_authQueue.append(QueuedCall{ path, body, std::move(onSuccess), std::move(onError) });
		qInfo().noquote() << "[AgentApi] RPC queued until authenticated:" << path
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
	connect(reply, &QNetworkReply::finished, this, &AgentApiClient::onReplyFinished);
}

void AgentApiClient::onReplyFinished()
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
		qWarning().noquote() << "[AgentApi] unknown rpcId:" << rpcId;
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
			qWarning().noquote() << "[AgentApi] HTTP status=" << probeStatus << " body=" << probeBody;
		}
		qWarning().noquote() << "[AgentApi] HTTP transport error path=" << pending.path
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
void AgentApiClient::handleParsedResponse(const QString& rpcId, const QJsonDocument& doc)
{
	if (m_destroyed)
		return;

	const auto it = m_parsing.constFind(rpcId);
	if (it == m_parsing.constEnd()) {
		qWarning().noquote() << "[AgentApi] stale parsed response rpcId=" << rpcId;
		return;
	}
	PendingCall pending = it.value();
	m_parsing.erase(it);

	const QJsonObject root = doc.object();
	qInfo().noquote() << "[AgentApi] HTTP response path=" << pending.path << " rpcId=" << rpcId;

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

void AgentApiClient::onStreamTextMessage(const QString& message)
{
	// 入站帧统一是 { type, streamId, ... }；item 的负载在 value 里，按 streamId 交给订阅方。
	const QJsonObject frame = QJsonDocument::fromJson(message.toUtf8()).object();
	if (frame.isEmpty()) {
		qWarning().noquote() << "[AgentApi] empty frame received";
		return;
	}

	const QString streamType = frame.value(QStringLiteral("type")).toString();
	const QString streamId = frame.value(QStringLiteral("streamId")).toString();

	if (streamType == QStringLiteral("item")) {
		emit streamItem(streamId, frame.value(QStringLiteral("value")));
	}
	else if (streamType == QStringLiteral("end")) {
		qInfo().noquote() << "[AgentApi] stream ended:" << streamId;
		emit streamEnded(streamId);
	}
	else if (streamType == QStringLiteral("error")) {
		const QJsonObject errorObj = frame.value(QStringLiteral("error")).toObject();
		const QString code = errorObj.value(QStringLiteral("code")).toString();
		const QString detail = errorObj.value(QStringLiteral("message")).toString();
		qWarning().noquote() << "[AgentApi] stream error" << streamId << code << detail;
		m_streams.remove(streamId);
		emit streamError(streamId, code, detail);
	}
	else {
		qWarning().noquote() << "[AgentApi] unknown mux frame type:" << streamType;
	}
}
