// DSH 领域层：帧解析（$events / workspace/follow / session/control / terminal/attach）、领域信号、接管协议、AgentManager。
// 通讯本体（HTTP / mux / 认证 / 重连 / RPC 匹配 / 通用流账本）在 AgentApiClient（common/agent/ApiClient.h）。
// 接管态（m_takenover）：内置 DSH 已被扩展顶掉，RPC 与开流全部经 VirtualApiSink 转给扩展，回调仍靠 rpcId 对回；
// 分流点在本文件（callMethodArgs / openGenericStream），绝不能落进通用 transport。

#include "common/agent/dsh/DshApiClient.h"
#include "common/agent/AgentManager.h"
#include "common/agent/dsh/DshMasterAgent.h"
#include "common/util/ConnectionManager.h"
#include "common/util/HostIndex.h"
#include "common/util/CommonRegistry.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QTimer>
#include <QUuid>
#include <QDebug>
#include <QWidget>   // ExternalShow/HideOverlay 的签名里是 QWidget*（会解引用类型信息，必须完整类型）

DshApiClient::DshApiClient(QObject* parent)
	: QObject(parent)
	, m_api(new AgentApiClient(this))
{
	// 通用通讯层的事件入口：连接/断线/RPC 错误/流帧都在这里分派到 DSH 的 handle* 或既有信号。
	connect(m_api, &AgentApiClient::transportConnected, this, &DshApiClient::onTransportConnected);
	connect(m_api, &AgentApiClient::transportDisconnected, this, &DshApiClient::onTransportDisconnected);
	connect(m_api, &AgentApiClient::transportError, this, &DshApiClient::onTransportError);
	connect(m_api, &AgentApiClient::streamItem, this, &DshApiClient::onStreamItem);
	connect(m_api, &AgentApiClient::streamEnded, this, &DshApiClient::onStreamEnded);
	connect(m_api, &AgentApiClient::streamError, this, &DshApiClient::onStreamError);

	m_agentManager = new AgentManager(this);   // 持有全部 MasterAgent（内置 + 扩展注册），激活/去激活都由它判定
	// dsh 也是注册表里的真实 MasterAgent 对象：不是伪条目，也不需要 AgentManager
	// 为它保留特殊分支。它没有 takeover sink 的语义，OnOutboundRequest 会明确失败。
	m_dshMasterAgent = new DshMasterAgent(this, this);
	if (!m_agentManager->registerBuiltinAgent(m_dshMasterAgent))
		qWarning().noquote() << "[DshApi] failed to register builtin DSH master agent";
	connect(m_agentManager, &AgentManager::registeredChanged, this, &DshApiClient::masterAgentsChanged);
	connect(m_agentManager, &AgentManager::activeChanged, this, [this](const QString& id) { if (!id.isEmpty()) emit masterAgentActivated(id); });

	m_takeoverSweep = new QTimer(this);  // 接管态回填超时扫描：扩展不回填时唯一能让调用方脱身的机制
	m_takeoverSweep->setInterval(5000);
	dshRegister("DshApiClient.006", m_takeoverSweep, &QTimer::timeout, this, &DshApiClient::sweepTakeoverTimeouts);
}

DshApiClient::~DshApiClient()
{
	// 先立 m_destroyed 再拆连接：迟到的网络回调与线程池解析结果据此直接返回，不再碰本对象。
	m_destroyed = true;
	if (m_api) {
		// 通用层析构期间不再回投本类：它自己的回调（transportError / disconnected …）会用到半析构的 this
		disconnect(m_api, nullptr, this, nullptr);
	}
	closeStreams();
}

// 只刷标题不动选择：见头文件那段说明 —— DshApiClient 这条线上没有对应端点，
// ShellController::refreshSessions() 会重建目录（可能换掉当前选中会话）⇒ 刻意不接。
void DshApiClient::ExternalRefreshSessionTitles()
{
	qInfo().noquote() << "[DshApi] ExternalRefreshSessionTitles ignored:"
		" QML 壳没有\"只刷标题不动选择\"的路（见 DshApiClient.h 注释）";
}

// 遮罩：QML 壳里对应 AppPopup + Scrim，宿主侧尚未提供（迁移计划 D1：先留无操作桩）。
// 扩展自建的顶层窗口不受影响，照常显示 —— 只是不吃宿主那层居中遮罩。
void DshApiClient::ExternalShowOverlay(QWidget* popup)
{
	Q_UNUSED(popup);
	qInfo().noquote() << "[DshApi] ExternalShowOverlay ignored: QML 壳的遮罩尚未实现"
		"（迁移计划 D1，扩展窗口照常显示）";
}

void DshApiClient::ExternalHideOverlay(QWidget* popup)
{
	Q_UNUSED(popup);
}

void DshApiClient::setBaseUrl(const QUrl& url)   // 服务端给的是带 ?token= 的认证 URL；令牌由通用层单独存
{
	if (m_takenover) {  // 接管态忽略它：否则仍会做 token→cookie 握手、连真 DSH
		qInfo().noquote() << "[DshApi] setBaseUrl ignored (backend taken over):"
			<< url.toString(QUrl::RemoveQuery);
		return;
	}
	if (!m_api)
		return;
	m_api->setBaseUrl(url);
}

QUrl DshApiClient::baseUrl() const
{
	if (m_takenover || !m_api)  // 接管态下恒为空：那条 DSH 已经不在了，回显只会误导用户
		return QUrl();
	return m_api->baseUrl();
}

void DshApiClient::openStreams()   // 连接/认证/重连全部交给通用层；领域流在 transportConnected 后开
{
	if (m_takenover) {  // 接管态流归扩展负责，宿主不开 mux
		qInfo().noquote() << "[DshApi] openStreams ignored (backend taken over)";
		return;
	}
	if (!m_api)
		return;
	if (m_api->baseUrl().isEmpty()) {
		qWarning().noquote() << "[DshApi] openStreams ignored: baseUrl is empty";
		return;
	}

	resetDomainStreams();   // 先清旧连接的所有账本，再让通用层按当前 cookie 开一条新的 mux
	m_api->openTransport();
}

// 领域流/通用流/clientId 的本地账本；不断言也不改变连接状态
void DshApiClient::resetDomainStreams()
{
	m_eventsReady = false;
	m_clientId.clear();
	if (m_api)
		m_api->setClientId(QString());
	m_genericStreams.clear();
	m_eventsStreamId.clear();
	m_workspaceStreamId.clear();
	m_controlStreamId.clear();
	m_terminalStreamId.clear();
}

void DshApiClient::closeStreams()
{
	qInfo().noquote() << "[DshApi] closing stream channel"
		<< (m_takenover ? QStringLiteral("(takenover: local bookkeeping only)") : QString());
	if (m_api)
		m_api->closeTransport();   // 主动关闭：通用层不排重连、不上抛断线（领域账本由下一行清）
	resetDomainStreams();
}

void DshApiClient::onTransportConnected()
{
	qInfo().noquote() << "[DshApi] mux connected -> opening $events + workspace/follow + session/control";
	// 三条常驻流（事件 / 工作区 / 会话投影）各有独立 streamId，每代连接重新生成，旧 id 才能被服务端安全回收。
	m_eventsStreamId = m_api->openGenericStream(QStringLiteral("$events"));
	m_workspaceStreamId = m_api->openGenericStream(QStringLiteral("workspace/follow"));
	m_controlStreamId = m_api->openGenericStream(QStringLiteral("session/control"));
}

void DshApiClient::onTransportDisconnected()
{
	m_eventsReady = false;
	// 两条常驻流的 id 随连接一起作废；重连后 onTransportConnected 会生成新的一代。
	m_eventsStreamId.clear();
	m_workspaceStreamId.clear();
	m_controlStreamId.clear();
	// clientId 是绑在这代 mux 连接上的：断开即作废（重连后由新的 ready 帧重新发），
	// 否则断线窗口里的 respond 会带着一个服务端已经不认的 id。
	m_clientId.clear();
	if (m_api)
		m_api->setClientId(QString());
	if (!m_terminalStreamId.isEmpty()) {   // 终端附着流随 mux 一起没了：清账并告诉调用方（它会在 connected() 后用新 attachmentId 重开）
		const QString ended = m_terminalStreamId;
		m_terminalStreamId.clear();
		emit terminalStreamEnded(ended);
	}
}

void DshApiClient::onTransportError(const QString& context, const QString& message)
{
	emit transportError(context, message);
}

// 通用流：一个 endpoint 一条流，streamId→endpoint 记在 m_genericStreams，回帧时按 id 分派。
QString DshApiClient::openGenericStream(const QString& endpoint, const QJsonObject& args)
{
	if (endpoint.isEmpty())
		return QString();
	if (m_takenover) {   // 接管态没有宿主 mux：把开流意图包成 $takeover/stream-open 交给扩展自己开
		QJsonObject frame;
		frame.insert(QStringLiteral("endpoint"), endpoint);
		frame.insert(QStringLiteral("args"), args);
		const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);
		sendToSink(rpcId, QStringLiteral("$takeover/stream-open"), frame);
		return QString();
	}
	if (!m_api)
		return QString();

	const QString streamId = m_api->openGenericStream(endpoint, args);
	if (!streamId.isEmpty())
		m_genericStreams.insert(streamId, endpoint);
	return streamId;
}

void DshApiClient::closeGenericStream(const QString& streamId)
{
	if (streamId.isEmpty())
		return;
	const bool known = m_genericStreams.contains(streamId);   // 未知 id 不发 cancel：扩展那边没有对应流
	m_genericStreams.remove(streamId);
	if (m_takenover) {
		if (known) {
			QJsonObject frame;
			frame.insert(QStringLiteral("endpoint"), QString());
			frame.insert(QStringLiteral("args"), QJsonObject());
			const QString rpcId = QUuid::createUuid().toString(QUuid::WithoutBraces);
			sendToSink(rpcId, QStringLiteral("$takeover/stream-cancel"), frame);
		}
		return;
	}
	if (m_api)
		m_api->closeGenericStream(streamId);
}

// 终端附着流：args 由 SessionCommands::terminalAttach(agentId, id) 给。
void DshApiClient::openTerminalStream(const QJsonObject& attachArgs)
{
	if (m_takenover) {  // 接管态的流归扩展，宿主不开（终端也不在接管协议里）
		qInfo().noquote() << "[DshApi] openTerminalStream ignored (backend taken over)";
		return;
	}
	if (!m_api)
		return;

	if (attachArgs.isEmpty()) {
		qWarning().noquote() << "[DshApi] openTerminalStream ignored: empty args";
		return;
	}

	if (!m_api->isTransportConnected()) {  // 还没连上：不缓存请求，调用方在 connected() 后自己再来一次（要换新 attachmentId）
		qInfo().noquote() << "[DshApi] openTerminalStream deferred: mux not connected";
		return;
	}

	if (!m_terminalStreamId.isEmpty())  // 同时只留一条：旧的那条先 cancel
		m_api->closeGenericStream(m_terminalStreamId);

	m_terminalStreamId = m_api->openGenericStream(QStringLiteral("terminal/attach"), attachArgs);
	emit terminalStreamOpened(m_terminalStreamId);
}

void DshApiClient::sendTerminalUplink(const QJsonObject& item)
{
	// 终端上行：用户输入、尺寸变更等作为 item 帧写回同一条终端流。
	if (!m_api || m_terminalStreamId.isEmpty() || item.isEmpty())
		return;
	m_api->sendGenericStreamItem(m_terminalStreamId, item);
}

void DshApiClient::closeTerminalStream()
{
	if (m_terminalStreamId.isEmpty())
		return;
	if (m_api)
		m_api->closeGenericStream(m_terminalStreamId);
	m_terminalStreamId.clear();   // 本端主动关：不发 terminalStreamEnded，调用方自己知道（发它会让"关块"流程再走一遍收尾）
}

bool DshApiClient::isConnected() const   // = mux 已打开且 $events 已收到 ready 帧
{
	if (m_takenover)  // 接管态恒 true：传输归扩展，宿主没有"没连上"的判据
		return true;
	return m_api && m_api->isTransportConnected() && m_eventsReady;
}

// POST /api/<method>；接管态的分流在 callMethodArgs 里
void DshApiClient::callMethod(const QString& method, const QJsonObject& payload, std::function<void(const QJsonObject& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	callMethodValue(method, payload,
		[onSuccess](const QJsonValue& value) {
			if (onSuccess)
				onSuccess(value.toObject());
		},
		std::move(onError));
}

// 同 callMethod，但成功回调拿裸 JSON 值
void DshApiClient::callMethodValue(const QString& method, const QJsonObject& payload, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	callMethodArgs(method, QJsonValue(payload), std::move(onSuccess), std::move(onError));
}

// 同 callMethodValue，但 args 可以是数组（RPC 位置参数，如 settings/update(ns, patch, rev)）
void DshApiClient::callMethodArgs(const QString& method, const QJsonValue& args, std::function<void(const QJsonValue& value)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	// 接管态分流写在这里：callMethod / callMethodValue / respond 都汇到本函数。
	// 位置必须在通用层调用之前，否则接管请求会被送进真实 transport（而那条 DSH 已经停了）。
	if (m_takenover) {
		dispatchTakeoverCall(QUuid::createUuid().toString(QUuid::WithoutBraces), method, args.toObject(), std::move(onSuccess), std::move(onError));
		return;
	}

	if (!m_api) {
		if (onError)
			onError(RpcError{ QStringLiteral("transport"), QStringLiteral("api client unavailable") });
		return;
	}

	m_api->callMethodArgs(method, args, std::move(onSuccess), std::move(onError));
}

// 通道 POST /api/$events/result；rpcId 就是帧里的 eventId
void DshApiClient::respond(const QString& rpcId, const QJsonObject& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	respondValue(rpcId, QJsonValue(value), std::move(onSuccess), std::move(onError));
}

void DshApiClient::respondValue(const QString& rpcId, const QJsonValue& value, std::function<void(const QJsonObject& receipt)> onSuccess, std::function<void(const RpcError& error)> onError)
{
	if (!m_takenover && m_clientId.isEmpty()) {  // 接管态必须绕过：接管后 m_clientId 恒空，应答会被吞掉
		qWarning().noquote() << "[DshApi] respond ignored: $events stream not ready";
		if (onError) {
			RpcError error;
			error.code = QStringLiteral("stream-not-ready");
			error.message = qtTrId("server_stream_not_ready");
			onError(error);
		}
		return;
	}

	if (m_takenover) {
		// 接管态：信封照样由本类拼，随后 callMethod 走接管分流（不进通用 transport）。
		QJsonObject outcome;
		outcome.insert(QStringLiteral("kind"), QStringLiteral("result"));
		outcome.insert(QStringLiteral("value"), value);
		QJsonObject args;
		if (!m_clientId.isEmpty())  // 接管态 m_clientId 为空：干脆不带 clientId，而不是塞空串
			args.insert(QStringLiteral("clientId"), m_clientId);
		args.insert(QStringLiteral("eventId"), rpcId);
		args.insert(QStringLiteral("outcome"), outcome);
		callMethod(QStringLiteral("$events/result"), args, std::move(onSuccess), std::move(onError));
		return;
	}

	if (!m_api)
		return;
	// clientId 由通用层持有（$events ready 时同步过去），应答信封按协议拆装
	m_api->respondValue(rpcId, value, std::move(onSuccess), std::move(onError));
}

// 分工：插件 → 宿主走本类实现的 VirtualApiHost；宿主 → 插件走 VirtualApiSink::OnOutboundRequest，
// 回填只能靠 rpcId（std::function 不是 metatype，传不出去）
// AgentManager 是后端注册表的持有者：下面几个 getter/setter 都只做薄转发，未初始化时给安全默认值。

QString DshApiClient::activeMasterAgentId() const
{
	return m_agentManager ? m_agentManager->activeId() : QString();
}

QString DshApiClient::selectedMasterAgentId() const
{
	return m_agentManager ? m_agentManager->selectedId() : QStringLiteral("dsh");
}

void DshApiClient::setSelectedMasterAgentId(const QString& backendId)
{
	if (m_agentManager)
		m_agentManager->setSelectedId(backendId);
}

const char* DshApiClient::ActiveMasterAgentId() const
{
	static thread_local QByteArray id;   // 返回的指针只在本线程本次调用内有效：扩展拿到后必须立刻拷贝
	id = activeMasterAgentId().toUtf8();
	return id.constData();
}

bool DshApiClient::RegisterMasterAgent(const char* owner, QObject* agent)
{
	// owner 用来批量注销：扩展退出时按 owner 一次摘掉它注册的所有 agent。
	return m_agentManager && m_agentManager->registerAgent(QString::fromUtf8(owner ? owner : ""), agent);
}

void DshApiClient::UnregisterMasterAgent(const char* owner)
{
	if (m_agentManager)
		m_agentManager->unregisterOwner(QString::fromUtf8(owner ? owner : ""));
}

QVariantList DshApiClient::registeredMasterAgents() const
{
	return m_agentManager ? m_agentManager->registeredAgents() : QVariantList();
}

bool DshApiClient::ActivateMasterAgent(const char* backendId)
{
	// 空 backendId 等价于"停用当前后端"：调用方不需要分别调两个入口。
	const QString id = QString::fromUtf8(backendId ? backendId : "").trimmed();
	if (id.isEmpty()) {
		DeactivateMasterAgent();
		return true;
	}
	return m_agentManager && m_agentManager->activate(id);
}

void DshApiClient::DeactivateMasterAgent()
{
	if (m_agentManager)
		m_agentManager->deactivate();
	if (m_takenover)
		Takenover(false);   // 没有激活后端就不该继续把请求转给扩展：顺手解除接管态
}

VirtualApiSink* DshApiClient::apiSink() const
{
	// 优先用当前激活后端自己的 sink；没有激活后端时才退回注册表里的全局实现（兼容只注册一次的旧扩展）。
	if (m_agentManager) {
		if (VirtualApiSink* active = m_agentManager->activeSink())
			return active;
	}
	QObject* const root = CommonRegistry::instance().FindFromRegistry(QString::fromUtf8(DshHostIndex::kApiSink)).data();
	if (!root)
		return nullptr;
	return qobject_cast<VirtualApiSink*>(root);
}

bool DshApiClient::sendToSink(const QString& rpcId, const QString& method, const QJsonObject& args)   // 返回 false = 没有接收端，调用方应当场失败掉这条请求
{
	VirtualApiSink* const sink = apiSink();
	if (!sink) {
		qWarning().noquote() << "[DshApi] 接管态出站失败：注册表里没有实现 VirtualApiSink 的扩展"
			" method=" << method << "rpcId=" << rpcId;
		return false;
	}

	const QByteArray rpcIdUtf8 = rpcId.toUtf8();
	const QByteArray methodUtf8 = method.toUtf8();
	const QByteArray argsUtf8 = QJsonDocument(args).toJson(QJsonDocument::Compact);

	qInfo().noquote() << "[DshApi] 接管态出站 ->" << method << "rpcId=" << rpcId;
	sink->OnOutboundRequest(rpcIdUtf8.constData(), methodUtf8.constData(), argsUtf8.constData());  // 三个指针只在本次调用期间有效，扩展要自己拷贝
	return true;
}

void DshApiClient::dispatchTakeoverCall(const QString& rpcId, const QString& method, const QJsonObject& args, std::function<void(const QJsonValue&)> onSuccess, std::function<void(const RpcError&)> onError)
{
	if (rpcId.isEmpty()) {
		qWarning().noquote() << "[DshApi] 接管态出站请求缺 rpcId，已丢弃 method=" << method;
		if (onError)
			onError(RpcError{ QStringLiteral("takenover-no-rpcid"), QStringLiteral("outbound request has no rpcId") });
		return;
	}

	PendingCall pending;
	pending.path = QStringLiteral("takeover:") + method;  // path 只用于日志，标明它没走过 HTTP
	pending.onSuccess = std::move(onSuccess);
	pending.onError = std::move(onError);
	pending.takeover = true;
	// 超时分级：session/prompt 是整回合生成的长任务，给更宽的时限，其余用普通 RPC 的时限。
	const qint64 timeoutMs = method == QLatin1String("session/prompt")
		? kTakeoverPromptTimeoutMs : kTakeoverCallTimeoutMs;
	pending.takeoverDeadlineMs = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
	m_pending.insert(rpcId, pending);

	if (!sendToSink(rpcId, method, args)) {  // 没有接收端：当场用错误收尾
		failPending(rpcId, QStringLiteral("takenover-no-sink"), QStringLiteral("no client extension implements VirtualApiSink"));
	}
}

bool DshApiClient::failPending(const QString& rpcId, const QString& code, const QString& message)
{
	// 按 rpcId 收尾：登记表里找不到说明已被超时扫描或扩展回填处理过，交给调用方判断即可。
	const auto it = m_pending.constFind(rpcId);
	if (it == m_pending.constEnd())
		return false;

	PendingCall pending = it.value();
	m_pending.erase(it);

	if (m_destroyed)  // 接管路径没有 HTTP 那道 m_destroyed 检查，更可能"已析构而回调才到"
		return true;

	qWarning().noquote() << "[DshApi] 接管态请求失败 path=" << pending.path
		<< "rpcId=" << rpcId << "code=" << code << "message=" << message;
	if (pending.onError)
		pending.onError(RpcError{ code, message });
	return true;
}

void DshApiClient::failTakeoverPending(const QString& code, const QString& message)
{
	// 接管释放或断链时一次性清空所有接管请求：不走这条，调用方会永远等不到回调。
	QStringList pendingIds;
	for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it) {
		if (it.value().takeover)
			pendingIds.append(it.key());
	}

	for (const QString& rpcId : pendingIds)
		failPending(rpcId, code, message);
}

void DshApiClient::sweepTakeoverTimeouts()   // 接管路径唯一的兜底：扩展不回填 = 调用方永久挂着且无任何报错
{
	if (!m_takenover || m_pending.isEmpty())
		return;

	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	QStringList expired;
	for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it) {
		const PendingCall& pending = it.value();
		if (pending.takeover && pending.takeoverDeadlineMs > 0 && now >= pending.takeoverDeadlineMs)
			expired.append(it.key());
	}

	for (const QString& rpcId : expired) {
		const auto it = m_pending.constFind(rpcId);
		const bool isPrompt = it != m_pending.constEnd()
			&& it->path == QLatin1String("takeover:session/prompt");
		const qint64 timeoutMs = isPrompt ? kTakeoverPromptTimeoutMs : kTakeoverCallTimeoutMs;
		failPending(rpcId, QStringLiteral("takenover-timeout"), QStringLiteral("backend extension did not answer within %1 ms").arg(timeoutMs));
	}
}

// 进入接管态的一次性收尾：把内置 DSH 那边已经开始的事全部作废。
// 接管到来时内置服务端已起来过：baseUrlReady / 认证握手 / 开流可能都已发生
void DshApiClient::enterTakenoverState()
{
	m_injectConnectedEmitted = false;  // 每一轮接管都重新允许发一次"已连接"（见 HandleConnected 里的闸门）

	if (m_api) {
		m_api->resetAuthentication();  // ① 认证握手：判废在途那一代，清掉 cookie 与在途标记
		m_api->closeTransport();       // ② 断开 mux（静默：接管态不触发领域层的断线副作用）
	}
	resetDomainStreams();              // ③ 只清本地账本

	if (m_api) {  // ④ 还在等认证的请求不会走接管路径，按新后端重新下发
		const int queued = m_api->drainAuthQueue(
			[this](const QString& path, const QJsonObject& body,
				   std::function<void(const QJsonValue&)> onSuccess,
				   std::function<void(const RpcError&)> onError) {
				Q_UNUSED(path);
				dispatchTakeoverCall(body.value(QStringLiteral("rpcId")).toString(),
									 body.value(QStringLiteral("method")).toString(),
									 body.value(QStringLiteral("payload")).toObject().value(QStringLiteral("args")).toObject(),
									 std::move(onSuccess), std::move(onError));
			});
		if (queued > 0)
			qInfo().noquote() << "[DshApi] 接管态：把" << queued << "条等待认证的请求改投扩展";
	}

	if (m_takeoverSweep)  // ⑤ 超时扫断开跑
		m_takeoverSweep->start();
}

void DshApiClient::leaveTakenoverState()   // 刻意不重启内置 DSH：要不要拉回来由用户决定
{
	if (m_takeoverSweep)
		m_takeoverSweep->stop();

	failTakeoverPending(QStringLiteral("takenover-released"), QStringLiteral("backend takeover released by the extension"));
}

void DshApiClient::onStreamItem(const QString& streamId, const QJsonValue& value)   // 入站 item：按 streamId 分派给各领域解析器
{
	if (!m_eventsStreamId.isEmpty() && streamId == m_eventsStreamId) {
		handleEventsItem(value);
		return;
	}
	if (!m_workspaceStreamId.isEmpty() && streamId == m_workspaceStreamId) {
		handleWorkspaceItem(value);
		return;
	}
	if (!m_controlStreamId.isEmpty() && streamId == m_controlStreamId) {
		handleControlItem(value);
		return;
	}
	if (m_genericStreams.contains(streamId)) {
		emit genericStreamItem(streamId, value);
		return;
	}
	if (!m_terminalStreamId.isEmpty() && streamId == m_terminalStreamId) {
		handleTerminalItem(value);
		return;
	}
}

void DshApiClient::onStreamEnded(const QString& streamId)
{
	if (!m_terminalStreamId.isEmpty() && streamId == m_terminalStreamId) {
		m_terminalStreamId.clear();
		emit terminalStreamEnded(streamId);
		return;
	}
	if (m_genericStreams.contains(streamId)) {   // 通用流结束：清账并通知订阅方
		m_genericStreams.remove(streamId);
		emit genericStreamEnded(streamId);
	}
}

void DshApiClient::onStreamError(const QString& streamId, const QString& code, const QString& detail)
{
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
	emit transportError(QStringLiteral("stream"), QStringLiteral("%1: %2").arg(code, detail));
}

void DshApiClient::handleEventsItem(const QJsonValue& value)   // waterfall 是需要回执的审批/提问，翻成旧帧交给 UI
{
	const QJsonObject item = value.toObject();
	const QString type = item.value(QStringLiteral("type")).toString();

	if (type == QStringLiteral("ready")) {
		// ready 帧带回 clientId：respond() 的应答要带上它，且只有收到 ready 才算 isConnected()。
		m_clientId = item.value(QStringLiteral("clientId")).toString();
		m_eventsReady = true;
		if (m_api)  // 通用层用它拆应答信封（respondValue）
			m_api->setClientId(m_clientId);
		qInfo().noquote() << "[DshApi] $events ready, clientId=" << m_clientId;
		emit connected();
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
			emit muxFrameReceived(frame);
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
		emit muxFrameReceived(legacyFrame);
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
		emit workspaceSnapshotReady(baseline.value(QStringLiteral("items")).toArray(), baseline.value(QStringLiteral("archivedSessionIds")).toArray(), baseline.value(QStringLiteral("pinnedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("upsert")) {   // upsert/remove 是单个 workspace 的增量；下面 archived/pinned/order 是集合级快照，整体替换
		emit workspaceUpserted(frame.value(QStringLiteral("workspace")).toObject());
		return;
	}

	if (type == QStringLiteral("remove")) {
		emit workspaceRemoved(frame.value(QStringLiteral("workspaceId")).toString());
		return;
	}

	if (type == QStringLiteral("archived")) {
		emit workspaceArchiveChanged(frame.value(QStringLiteral("archivedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("pinned")) {   // 置顶集合增量帧：帧里是完整集合（不是 diff），接收方整体替换即可
		emit workspacePinnedChanged(frame.value(QStringLiteral("pinnedSessionIds")).toArray());
		return;
	}

	if (type == QStringLiteral("order")) {
		QStringList workspaceIds;
		for (const auto& value : frame.value(QStringLiteral("workspaceIds")).toArray())
			workspaceIds.append(value.toString());
		emit workspaceReordered(workspaceIds);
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
		if (!projections.isEmpty())
			emit sessionProjectionsBaselineReady(projections);
		return;
	}

	if (type == QStringLiteral("projection")) {
		// 单键增量：seq 由接收方用来丢弃乱序或重复的推送。
		const QString sessionId = frame.value(QStringLiteral("sessionId")).toString();
		const QString key = frame.value(QStringLiteral("key")).toString();
		if (sessionId.isEmpty() || key.isEmpty())
			return;

		emit sessionProjectionChanged(sessionId, key, frame.value(QStringLiteral("value")), frame.value(QStringLiteral("seq")).toInt());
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
