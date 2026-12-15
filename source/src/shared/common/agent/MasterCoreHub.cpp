#include "common/agent/MasterCoreHub.h"

#include "common/agent/dsh/DshApiClient.h"
#include "common/settings/ClientSettings.h"
#include "common/util/CommonRegistry.h"
#include "common/util/HostIndex.h"

#include <QDateTime>
#include <QDebug>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QTimer>
#include <QUuid>
#include <QVariantMap>

MasterCoreHub::MasterCoreHub(QObject* parent)
	: QObject(parent)
{
	// 接管态回填超时扫描：扩展不回填时唯一能让调用方脱身的机制
	m_takeoverSweep = new QTimer(this);
	m_takeoverSweep->setInterval(5000);
	connect(m_takeoverSweep, &QTimer::timeout, this, &MasterCoreHub::sweepTakeoverTimeouts);
}

MasterCoreHub::~MasterCoreHub()
{
	m_destroyed = true;
	if (m_takeoverSweep)
		m_takeoverSweep->stop();
	m_pending.clear();
}

void MasterCoreHub::setDshCore(DshApiClient* dsh)
{
	m_dsh = dsh;
	if (m_dsh)
		m_dsh->setMasterCoreHub(this);
}

const MasterCoreHub::Entry* MasterCoreHub::find(const QString& id) const
{
	const auto it = m_entries.constFind(id);
	return it == m_entries.constEnd() ? nullptr : &it.value();
}

bool MasterCoreHub::registerAgent(const QString& owner, QObject* agent)
{
	if (!agent)
		return false;
	auto* master = dynamic_cast<VirtualMasterAgent*>(agent);
	auto* sink = qobject_cast<VirtualApiSink*>(agent);
	if (!master || !sink)
		return false;
	const QString id = QString::fromUtf8(master->MasterAgentId()).trimmed();
	if (id.isEmpty() || id == QLatin1String("dsh"))
		return false;

	Entry entry;
	entry.owner = owner;
	entry.id = id;
	entry.name = QString::fromUtf8(master->MasterAgentName()).trimmed();
	entry.description = QString::fromUtf8(master->MasterAgentDescription()).trimmed();
	entry.object = agent;
	m_entries.insert(id, entry);
	qInfo().noquote() << "[MasterCore] registered:" << id << entry.name
		<< "owner=" << owner;
	emitRegistered();
	return true;
}

bool MasterCoreHub::registerBuiltinAgent(QObject* agent)
{
	auto* master = dynamic_cast<VirtualMasterAgent*>(agent);
	auto* sink = qobject_cast<VirtualApiSink*>(agent);
	if (!master || !sink)
		return false;

	const QString id = QString::fromUtf8(master->MasterAgentId()).trimmed();
	if (id.isEmpty())
		return false;

	Entry entry;
	entry.owner = QStringLiteral("builtin");
	entry.id = id;
	entry.name = QString::fromUtf8(master->MasterAgentName()).trimmed();
	entry.description = QString::fromUtf8(master->MasterAgentDescription()).trimmed();
	entry.builtin = true;
	entry.object = agent;
	m_entries.insert(id, entry);

	if (m_activeId.isEmpty())
		m_activeId = id;
	qInfo().noquote() << "[MasterCore] registered:" << id << entry.name
		<< "owner= builtin (core object)";
	emitRegistered();
	return true;
}

void MasterCoreHub::unregisterOwner(const QString& owner)
{
	QStringList removed;
	for (auto it = m_entries.constBegin(); it != m_entries.constEnd(); ++it) {
		if (it->owner == owner && !it->builtin)
			removed << it.key();
	}
	if (removed.isEmpty())
		return;

	if (removed.contains(m_activeId)) {
		m_activeId.clear();
		if (m_takenover)
			Takenover(false);   // 后端没了：挂着的接管请求必须当场收尾
		emit activeChanged(QString());
	}
	for (const QString& id : removed)
		m_entries.remove(id);
	emitRegistered();
}

QVariantList MasterCoreHub::registeredAgents() const
{
	QVariantList rows;
	for (const Entry& entry : m_entries) {
		QVariantMap row;
		row.insert(QStringLiteral("id"), entry.id);
		row.insert(QStringLiteral("name"), entry.name.isEmpty() ? entry.id : entry.name);
		row.insert(QStringLiteral("description"), entry.description);
		rows.append(row);
	}
	return rows;
}

VirtualApiSink* MasterCoreHub::activeSink() const
{
	if (m_activeId.isEmpty())
		return nullptr;
	const Entry* entry = find(m_activeId);
	if (!entry || entry->object.isNull())
		return nullptr;
	return qobject_cast<VirtualApiSink*>(entry->object.data());
}

bool MasterCoreHub::activate(const QString& backendId)
{
	const QString id = backendId.trimmed();
	if (id.isEmpty()) {
		deactivate();
		return true;
	}
	const Entry* entry = find(id);
	if (!entry)
		return false;
	if (entry->object.isNull())
		return false;
	auto* master = dynamic_cast<VirtualMasterAgent*>(entry->object.data());
	if (!master)
		return false;
	if (m_activeId == id)
		return true;

	deactivate();
	m_activeId = id;
	master->ActivateMasterAgent();

	// 切回内置 dsh：无论扩展有没有在 Deactivate 里交还接管态，这里都清一次账。
	if (id == QLatin1String("dsh") && m_takenover)
		Takenover(false);
	emit activeChanged(id);
	qInfo().noquote() << "[MasterCore] activated:" << id;
	return true;
}

void MasterCoreHub::deactivate()
{
	const QString old = m_activeId;
	if (old.isEmpty()) {
		if (m_takenover)
			Takenover(false);
		return;
	}
	m_activeId.clear();
	if (const Entry* entry = find(old)) {
		if (auto* master = dynamic_cast<VirtualMasterAgent*>(entry->object.data()))
			master->DeactivateMasterAgent();
	}
	if (m_takenover)
		Takenover(false);   // 没有激活后端就不该继续把请求转给扩展
	emit activeChanged(QString());
	qInfo().noquote() << "[MasterCore] deactivated:" << old;
}

void MasterCoreHub::clear()
{
	deactivate();
	m_entries.clear();
	emitRegistered();
}

void MasterCoreHub::emitRegistered()
{
	emit registeredChanged();
}

QString MasterCoreHub::selectedId() const
{
	const QString saved = ClientSettings::read(QStringLiteral("AgentSetting.json"))
		.value(QStringLiteral("masterBackend")).toString().trimmed();
	return saved.isEmpty() ? QStringLiteral("dsh") : saved;
}

void MasterCoreHub::setSelectedId(const QString& backendId)
{
	const QString id = backendId.trimmed();
	if (id.isEmpty())
		return;
	QJsonObject object = ClientSettings::read(QStringLiteral("AgentSetting.json"));
	object.insert(QStringLiteral("masterBackend"), id);
	ClientSettings::write(QStringLiteral("AgentSetting.json"), object);
}

bool MasterCoreHub::usesBackendSink() const
{
	return m_takenover || (!m_activeId.isEmpty() && m_activeId != QLatin1String("dsh"));
}

QString MasterCoreHub::nextRpcId()
{
	return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

void MasterCoreHub::Takenover(bool on)
{
	applyTakenover(on);
}

void MasterCoreHub::applyTakenover(bool on)
{
	if (on && !apiSink()) {  // 放行的话接管态下所有出站都会石沉大海
		qWarning().noquote() << "[MasterCore] 拒绝接管：没有客户端扩展实现 VirtualApiSink"
			"（kApiSink 未登记或该扩展已被卸载）";
		return;
	}

	const bool changed = (on != m_takenover);
	m_takenover = on;
	if (changed) {
		if (on)
			enterTakenoverState();
		else
			leaveTakenoverState();
	}

	emit takeoverChanged(on);  // 宿主侧动作本就幂等，重复拨同一状态也照发一次
	qInfo().noquote() << "[MasterCore] 后端接管" << (on ? "开启" : "关闭")
		<< "changed=" << changed;
}

void MasterCoreHub::CompleteCall(const char* rpcId, const char* resultJson)
{
	completeCall(rpcId, resultJson);
}

void MasterCoreHub::completeCall(const char* rpcId, const char* resultJson)
{
	if (m_destroyed)
		return;

	const QString id = QString::fromUtf8(rpcId ? rpcId : "");
	if (id.isEmpty()) {
		qWarning().noquote() << "[MasterCore] CompleteCall ignored: empty rpcId";
		return;
	}

	const auto it = m_pending.constFind(id);
	if (it == m_pending.constEnd()) {  // 正常情形之一：回填的是 fire-and-forget 的 rpcId，只是警告
		qWarning().noquote() << "[MasterCore] CompleteCall: 不认识的 rpcId（重复回填 / 流控制的 id）:"
			<< id;
		return;
	}

	PendingCall pending = it.value();
	m_pending.erase(it);

	QJsonParseError parseError{};
	const QByteArray json = QByteArray(resultJson ? resultJson : "");
	QJsonDocument doc = QJsonDocument::fromJson(json, &parseError);
	bool unwrapScalar = false;  // 包了数组的回退（取值时要拆掉那一层）
	if (parseError.error != QJsonParseError::NoError) {
		parseError = QJsonParseError{};  // 顶层只接受对象/数组，而成功值可以是裸标量：包一层数组再取回唯一元素
		const QJsonDocument wrapped = QJsonDocument::fromJson(QByteArray("[") + json + QByteArray("]"), &parseError);
		if (parseError.error != QJsonParseError::NoError) {
			qWarning().noquote() << "[MasterCore] CompleteCall: resultJson 不是合法 JSON rpcId=" << id
				<< "error=" << parseError.errorString();
			if (pending.onError)
				pending.onError(QStringLiteral("takenover-bad-result"), parseError.errorString());
			return;
		}
		doc = wrapped;
		unwrapScalar = true;
	}

	// 不区分三种回调语义，照存进去的那个喂
	const QJsonValue value = unwrapScalar ? doc.array().at(0)
		: doc.isArray() ? QJsonValue(doc.array())
		: doc.isObject() ? QJsonValue(doc.object())
		: QJsonValue();

	qInfo().noquote() << "[MasterCore] 接管态回填 path=" << pending.path << "rpcId=" << id;
	if (pending.onSuccess)
		pending.onSuccess(value);
}

void MasterCoreHub::FailCall(const char* rpcId, const char* code, const char* message)
{
	failCall(rpcId, code, message);
}

void MasterCoreHub::failCall(const char* rpcId, const char* code, const char* message)
{
	if (m_destroyed)
		return;

	const QString id = QString::fromUtf8(rpcId ? rpcId : "");
	if (id.isEmpty()) {
		qWarning().noquote() << "[MasterCore] FailCall ignored: empty rpcId";
		return;
	}

	QString errorCode = QString::fromUtf8(code ? code : "");
	if (errorCode.isEmpty())
		errorCode = QStringLiteral("takenover-error");

	failPending(id, errorCode, QString::fromUtf8(message ? message : ""));
}

bool MasterCoreHub::RegisterMasterAgent(const char* owner, QObject* agent)
{
	// owner 用来批量注销：扩展退出时按 owner 一次摘掉它注册的所有 agent。
	return registerAgent(QString::fromUtf8(owner ? owner : ""), agent);
}

void MasterCoreHub::UnregisterMasterAgent(const char* owner)
{
	unregisterOwner(QString::fromUtf8(owner ? owner : ""));
}

bool MasterCoreHub::ActivateMasterAgent(const char* backendId)
{
	// 空 backendId 等价于"停用当前后端"：调用方不需要分别调两个入口。
	const QString id = QString::fromUtf8(backendId ? backendId : "").trimmed();
	if (id.isEmpty()) {
		DeactivateMasterAgent();
		return true;
	}
	return activate(id);
}

void MasterCoreHub::DeactivateMasterAgent()
{
	deactivate();
}

const char* MasterCoreHub::ActiveMasterAgentId() const
{
	static thread_local QByteArray id;   // 返回的指针只在本线程本次调用内有效：扩展拿到后必须立刻拷贝
	id = m_activeId.toUtf8();
	return id.constData();
}

VirtualApiSink* MasterCoreHub::apiSink() const
{
	// 优先用当前激活后端自己的 sink；没有激活后端时才退回注册表里的全局实现（兼容只注册一次的旧扩展）。
	if (VirtualApiSink* active = activeSink())
		return active;
	QObject* const root = CommonRegistry::instance().FindFromRegistry(QString::fromUtf8(DshHostIndex::kApiSink)).data();
	if (!root)
		return nullptr;
	return qobject_cast<VirtualApiSink*>(root);
}

bool MasterCoreHub::sendToSink(const QString& rpcId, const QString& method, const QJsonValue& args)
{
	VirtualApiSink* const sink = apiSink();
	if (!sink) {
		qWarning().noquote() << "[MasterCore] 接管态出站失败：注册表里没有实现 VirtualApiSink 的扩展"
			" method=" << method << "rpcId=" << rpcId;
		return false;
	}

	const QByteArray rpcIdUtf8 = rpcId.toUtf8();
	const QByteArray methodUtf8 = method.toUtf8();
	const QJsonDocument argsDoc = args.isArray()
		? QJsonDocument(args.toArray())
		: QJsonDocument(args.toObject());
	const QByteArray argsUtf8 = argsDoc.toJson(QJsonDocument::Compact);

	qInfo().noquote() << "[MasterCore] 接管态出站 ->" << method << "rpcId=" << rpcId;
	sink->OnOutboundRequest(rpcIdUtf8.constData(), methodUtf8.constData(), argsUtf8.constData());  // 三个指针只在本次调用期间有效，扩展要自己拷贝
	return true;
}

void MasterCoreHub::dispatchTakeoverCall(const QString& rpcId, const QString& method, const QJsonValue& args,
	std::function<void(const QJsonValue&)> onSuccess,
	std::function<void(const QString& code, const QString& message)> onError)
{
	if (rpcId.isEmpty()) {
		qWarning().noquote() << "[MasterCore] 接管态出站请求缺 rpcId，已丢弃 method=" << method;
		if (onError)
			onError(QStringLiteral("takenover-no-rpcid"), QStringLiteral("outbound request has no rpcId"));
		return;
	}

	PendingCall pending;
	pending.path = QStringLiteral("takeover:") + method;  // path 只用于日志，标明它没走过 HTTP
	pending.onSuccess = std::move(onSuccess);
	pending.onError = std::move(onError);

	// 超时分级：session/prompt 是整回合生成的长任务，给更宽的时限，其余用普通 RPC 的时限。
	const qint64 timeoutMs = method == QLatin1String("session/prompt")
		? kTakeoverPromptTimeoutMs : kTakeoverCallTimeoutMs;
	pending.deadlineMs = QDateTime::currentMSecsSinceEpoch() + timeoutMs;
	m_pending.insert(rpcId, pending);

	if (!sendToSink(rpcId, method, args)) {  // 没有接收端：当场用错误收尾
		failPending(rpcId, QStringLiteral("takenover-no-sink"), QStringLiteral("no client extension implements VirtualApiSink"));
	}
}

bool MasterCoreHub::failPending(const QString& rpcId, const QString& code, const QString& message)
{
	// 按 rpcId 收尾：登记表里找不到说明已被超时扫描或扩展回填处理过，交给调用方判断即可。
	const auto it = m_pending.constFind(rpcId);
	if (it == m_pending.constEnd())
		return false;

	PendingCall pending = it.value();
	m_pending.erase(it);

	if (m_destroyed)  // 接管路径没有 HTTP 那道 m_destroyed 检查，更可能"已析构而回调才到"
		return true;

	qWarning().noquote() << "[MasterCore] 接管态请求失败 path=" << pending.path
		<< "rpcId=" << rpcId << "code=" << code << "message=" << message;
	if (pending.onError)
		pending.onError(code, message);
	return true;
}

void MasterCoreHub::failTakeoverPending(const QString& code, const QString& message)
{
	// 接管释放或断链时一次性清空所有接管请求：不走这条，调用方会永远等不到回调。
	QStringList pendingIds;
	for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it)
		pendingIds.append(it.key());

	for (const QString& rpcId : pendingIds)
		failPending(rpcId, code, message);
}

void MasterCoreHub::sweepTakeoverTimeouts()   // 接管路径唯一的兜底：扩展不回填 = 调用方永久挂着且无任何报错
{
	if (!m_takenover || m_pending.isEmpty())
		return;

	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	QStringList expired;
	for (auto it = m_pending.constBegin(); it != m_pending.constEnd(); ++it) {
		const PendingCall& pending = it.value();
		if (pending.deadlineMs > 0 && now >= pending.deadlineMs)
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

void MasterCoreHub::enterTakenoverState()
{
	m_injectConnectedEmitted = false;  // 每一轮接管都重新允许发一次"已连接"（见 HandleConnected 里的闸门）
	if (m_dsh)  // 内置 dsh 的认证 / mux 由它的实现作废，并把等待认证的请求改投扩展
		m_dsh->enterBackendTakenover();
	if (m_takeoverSweep)
		m_takeoverSweep->start();
}

void MasterCoreHub::leaveTakenoverState()
{
	if (m_takeoverSweep)
		m_takeoverSweep->stop();

	failTakeoverPending(QStringLiteral("takenover-released"), QStringLiteral("backend takeover released by the extension"));
	if (m_dsh)
		m_dsh->leaveBackendTakenover();
}

void MasterCoreHub::CallApi(const char* owner, const QString& method, const QJsonValue& args,
	std::function<void(const QJsonValue& value)> done,
	std::function<void(const QString& code, const QString& message)> failed)
{
	Q_UNUSED(owner);

	if (usesBackendSink()) {
		dispatchTakeoverCall(nextRpcId(), method, args, std::move(done), std::move(failed));
		return;
	}

	if (!m_dsh) {
		if (failed)
			failed(QStringLiteral("no-backend"), QStringLiteral("no active backend"));
		return;
	}

	// 未接管：转发给内置 dsh；错误类型在边界上翻成通用 code/message。
	m_dsh->callMethodArgs(method, args, std::move(done),
		[onError = std::move(failed)](const DshApiClient::RpcError& error) {
			if (onError)
				onError(error.code, error.message);
		});
}

QString MasterCoreHub::OpenGenericStream(const QString& endpoint, const QJsonObject& args)
{
	if (endpoint.isEmpty())
		return QString();

	if (usesBackendSink()) {   // 接管态没有宿主 mux：把开流意图包成 $takeover/stream-open 交给扩展自己开
		QJsonObject frame;
		frame.insert(QStringLiteral("endpoint"), endpoint);
		frame.insert(QStringLiteral("args"), args);
		sendToSink(nextRpcId(), QStringLiteral("$takeover/stream-open"), QJsonValue(frame));
		return QString();
	}

	return m_dsh ? m_dsh->openGenericStream(endpoint, args) : QString();
}

void MasterCoreHub::CloseGenericStream(const QString& streamId)
{
	if (streamId.isEmpty())
		return;
	if (usesBackendSink())   // 接管态流由扩展负责，宿主持有的 id 是空串
		return;
	if (m_dsh)
		m_dsh->closeGenericStream(streamId);
}

void MasterCoreHub::HandleConnected()
{
	if (m_injectConnectedEmitted)
		return;
	m_injectConnectedEmitted = true;
	emit connected();
}

void MasterCoreHub::notifyConnected()
{
	emit connected();
}

void MasterCoreHub::ForwardMuxFrame(const QJsonObject& frame)
{
	notifyMuxFrame(frame);
}

void MasterCoreHub::notifyMuxFrame(const QJsonObject& frame)
{
	emit muxFrameReceived(frame);
}

void MasterCoreHub::HandleTransportError(const QString& context, const QString& message)
{
	notifyTransportError(context, message);
}

void MasterCoreHub::notifyTransportError(const QString& context, const QString& message)
{
	emit transportError(context, message);
}

void MasterCoreHub::HandleSessionSnapshot(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore)
{
	notifySessionSnapshot(sessionId, cursor, records, hasMore);
}

void MasterCoreHub::notifySessionSnapshot(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore)
{
	emit sessionSnapshotReady(sessionId, cursor, records, hasMore);
}

void MasterCoreHub::HandleSessionProjections(const QString& sessionId, int asOfSeq, const QJsonObject& values)
{
	notifySessionProjections(sessionId, asOfSeq, values);
}

void MasterCoreHub::notifySessionProjections(const QString& sessionId, int asOfSeq, const QJsonObject& values)
{
	emit sessionProjectionsReady(sessionId, asOfSeq, values);
}

void MasterCoreHub::HandleSessionControlBaseline(const QJsonObject& projectionsBySession)
{
	notifySessionControlBaseline(projectionsBySession);
}

void MasterCoreHub::notifySessionControlBaseline(const QJsonObject& projectionsBySession)
{
	emit sessionProjectionsBaselineReady(projectionsBySession);
}

void MasterCoreHub::HandleSessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq)
{
	notifySessionProjectionChanged(sessionId, key, value, seq);
}

void MasterCoreHub::notifySessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq)
{
	emit sessionProjectionChanged(sessionId, key, value, seq);
}

void MasterCoreHub::HandleWorkspaceSnapshot(const QJsonArray& items, const QJsonArray& archivedSessionIds)
{
	// VirtualMain 的注入面没有 pinnedSessionIds：按空集合发；DSH 真实 baseline 走 notifyWorkspaceSnapshot。
	notifyWorkspaceSnapshot(items, archivedSessionIds, QJsonArray());
}

void MasterCoreHub::notifyWorkspaceSnapshot(const QJsonArray& items, const QJsonArray& archivedSessionIds, const QJsonArray& pinnedSessionIds)
{
	emit workspaceSnapshotReady(items, archivedSessionIds, pinnedSessionIds);
}

void MasterCoreHub::HandleWorkspaceUpserted(const QJsonObject& workspace)
{
	notifyWorkspaceUpserted(workspace);
}

void MasterCoreHub::notifyWorkspaceUpserted(const QJsonObject& workspace)
{
	emit workspaceUpserted(workspace);
}

void MasterCoreHub::HandleWorkspaceRemoved(const QString& workspaceId)
{
	notifyWorkspaceRemoved(workspaceId);
}

void MasterCoreHub::notifyWorkspaceRemoved(const QString& workspaceId)
{
	emit workspaceRemoved(workspaceId);
}

void MasterCoreHub::HandleWorkspaceReordered(const QStringList& workspaceIds)
{
	notifyWorkspaceReordered(workspaceIds);
}

void MasterCoreHub::notifyWorkspaceReordered(const QStringList& workspaceIds)
{
	emit workspaceReordered(workspaceIds);
}

void MasterCoreHub::HandleWorkspaceArchiveChanged(const QJsonArray& archivedSessionIds)
{
	notifyWorkspaceArchiveChanged(archivedSessionIds);
}

void MasterCoreHub::notifyWorkspaceArchiveChanged(const QJsonArray& archivedSessionIds)
{
	emit workspaceArchiveChanged(archivedSessionIds);
}

void MasterCoreHub::notifyWorkspacePinnedChanged(const QJsonArray& pinnedSessionIds)
{
	emit workspacePinnedChanged(pinnedSessionIds);
}
