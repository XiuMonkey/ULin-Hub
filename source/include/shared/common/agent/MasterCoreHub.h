#pragma once

// 通用 MasterCore 注册表 + 宿主接口层：管理所有同级后端（内置 dsh / ulincore / 扩展）。
// 它不依赖 DSH 的 HTTP、mux 或认证，只负责：
//   - 注册 / 注销 MasterCore，保存当前 active core；
//   - VirtualApiHost：接管开关、出站回填、pending / 超时、active sink 查找；
//   - VirtualMain：通用事件注入（Handle*），并把注入事件发成通用信号；
//   - 未接管时把 RPC / 流转发给内置 dsh 实现（DshApiClient），接管时交给 active sink。
//
// 扩展通过 VirtualApiHost::RegisterMasterAgent(owner, this) 注册；
// core 同时提供 VirtualMasterAgent 与 VirtualApiSink。

#include "VirtualClass/VirtualApiTakeover.h"
#include "VirtualClass/VirtualMain.h"
#include "VirtualClass/VirtualMasterAgent.h"

#include <QObject>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QUrl>
#include <QPointer>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <functional>

class DshApiClient;
class QNetworkAccessManager;
class QWidget;
class QTimer;

class MasterCoreHub : public QObject, public VirtualApiHost, public VirtualMain
{
	Q_OBJECT
	Q_INTERFACES(VirtualApiHost VirtualMain)

public:
	explicit MasterCoreHub(QObject* parent = nullptr);
	~MasterCoreHub() override;

	// 内置 dsh 的 RPC / 流实现（不持有）；由 ClientRuntime 在创建两者后组装。
	void setDshCore(DshApiClient* dsh);
	DshApiClient* dshCore() const { return m_dsh; }

	// owner = 扩展安装目录名；同一 id 重复注册以最后一次为准。
	bool registerAgent(const QString& owner, QObject* agent);
	// 宿主内置 core（dsh / ulincore）：允许任意 id，不参与扩展 owner 卸载。
	bool registerBuiltinAgent(QObject* agent);
	void unregisterOwner(const QString& owner);

	QVariantList registeredAgents() const;
	QString activeId() const { return m_activeId; }
	VirtualApiSink* activeSink() const;

	// 用户选择的后端（持久化在 AgentSetting.json）；与运行期 activeId 分开。
	QString selectedId() const;
	void setSelectedId(const QString& backendId);

	// 切换 core：先 Deactivate(old)，再 Activate(new)。
	bool activate(const QString& backendId);
	void deactivate();
	void clear();

	// ---- VirtualApiHost（插件 → 宿主）----
	void Takenover(bool on) override;
	bool IsTakenover() const override;
	void CompleteCall(const char* rpcId, const char* resultJson) override;
	void FailCall(const char* rpcId, const char* code, const char* message) override;
	bool RegisterMasterAgent(const char* owner, QObject* agent) override;
	void UnregisterMasterAgent(const char* owner) override;
	bool ActivateMasterAgent(const char* backendId) override;
	void DeactivateMasterAgent() override;
	const char* ActiveMasterAgentId() const override;

	// ---- VirtualMain（注入面）----
	QString CurrentSessionId() override { return m_currentSessionId; }
	QNetworkAccessManager* AuthenticatedHttp() override { return nullptr; }
	QUrl ServerBaseUrl() override { return QUrl(); }
	QUrl ServerLaunchUrl() override { return QUrl(); }
	void ExternalRefreshSessionTitles() override {}
	void ExternalShowOverlay(QWidget*) override {}
	void ExternalHideOverlay(QWidget*) override {}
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
	void CallApi(const char* owner, const QString& method, const QJsonValue& args,
		std::function<void(const QJsonValue& value)> done,
		std::function<void(const QString& code, const QString& message)> failed) override;

	// 实函数：宿主内部（QmlBridge）写，扩展经 VirtualMain 读。
	void setCurrentSessionId(const QString& id) { m_currentSessionId = id; }

	// ---- 供养内置 dsh 的公共通知入口 ----
	// DshApiClient 解析出领域事件后统一从这里进通用层；和扩展的 Handle* 注入走同一组信号。
	void notifyConnected();
	void notifyTransportError(const QString& context, const QString& message);
	void notifyMuxFrame(const QJsonObject& frame);
	void notifySessionSnapshot(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore);
	void notifySessionProjections(const QString& sessionId, int asOfSeq, const QJsonObject& values);
	void notifySessionControlBaseline(const QJsonObject& projectionsBySession);
	void notifySessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq);
	// pinnedSessionIds 是 DSH workspace/follow 的置顶集合；通用注入入口没有这一项，按空集合走。
	void notifyWorkspaceSnapshot(const QJsonArray& items, const QJsonArray& archivedSessionIds, const QJsonArray& pinnedSessionIds);
	void notifyWorkspaceUpserted(const QJsonObject& workspace);
	void notifyWorkspaceRemoved(const QString& workspaceId);
	void notifyWorkspaceReordered(const QStringList& workspaceIds);
	void notifyWorkspaceArchiveChanged(const QJsonArray& archivedSessionIds);
	void notifyWorkspacePinnedChanged(const QJsonArray& pinnedSessionIds);

	// 通用 mux 流：未接管时交给 dsh，接管时把开流意图转给扩展。
	QString OpenGenericStream(const QString& endpoint, const QJsonObject& args = {});
	void CloseGenericStream(const QString& streamId);

	// 当前出站是否应当交给 sink（接管态，或 active core 不是内置 dsh）。
	bool usesBackendSink() const;

signals:
	void registeredChanged();
	void activeChanged(const QString& backendId);
	// 宿主内部信号：宿主靠它停掉内置 DSH 进程、关掉三条 DSH 专属旁路；插件 ↔ 宿主不走信号
	void takeoverChanged(bool takenover);
	void connected();
	void muxFrameReceived(const QJsonObject& frame);
	// workspace/follow 的 baseline：items + 归档集合 + **有序**置顶集合（pinnedSessionIds，最近置顶的在前）。
	void workspaceSnapshotReady(const QJsonArray& items, const QJsonArray& archivedSessionIds, const QJsonArray& pinnedSessionIds);
	// workspace/follow 的增量帧：order / archived / pinned 都是**整体替换**（服务端每次给完整集合）
	void workspaceUpserted(const QJsonObject& workspace);
	void workspaceRemoved(const QString& workspaceId);
	void workspaceReordered(const QStringList& workspaceIds);
	void workspaceArchiveChanged(const QJsonArray& archivedSessionIds);
	void workspacePinnedChanged(const QJsonArray& pinnedSessionIds);
	void sessionSnapshotReady(const QString& sessionId, int cursor, const QJsonArray& records, bool hasMore);
	void sessionProjectionsReady(const QString& sessionId, int asOfSeq, const QJsonObject& values);
	void sessionProjectionsBaselineReady(const QJsonObject& projectionsBySession);
	void sessionProjectionChanged(const QString& sessionId, const QString& key, const QJsonValue& value, int seq);
	void transportError(const QString& context, const QString& message);

private:
	struct Entry
	{
		QString owner;
		QString id;
		QString name;
		QString description;
		bool builtin = false;
		QPointer<QObject> object;
	};
	// 接管态出站请求：std::function 不是 metatype，只能留在宿主侧按 rpcId 对回。
	struct PendingCall
	{
		QString path;   // 只用于日志，形如 "takeover:<方法名>"
		std::function<void(const QJsonValue& value)> onSuccess;
		std::function<void(const QString& code, const QString& message)> onError;
		qint64 deadlineMs = 0;   // 0 = 不检查
	};

	const Entry* find(const QString& id) const;
	void emitRegistered();

	// 取登记为接收端的扩展根对象（kApiSink）；每次现取，插件可能已被卸载或被顶掉
	VirtualApiSink* apiSink() const;
	// 把请求交给扩展；返回 false = 无接收端，调用方应当场把这条请求失败掉
	bool sendToSink(const QString& rpcId, const QString& method, const QJsonValue& args);
	// 接管路径的一元 RPC 入口：回调留在 m_pending
	void dispatchTakeoverCall(const QString& rpcId, const QString& method, const QJsonValue& args,
		std::function<void(const QJsonValue&)> onSuccess,
		std::function<void(const QString& code, const QString& message)> onError);
	// 按 rpcId 取出挂着的一条请求并用错误收尾；不在表里返回 false
	bool failPending(const QString& rpcId, const QString& code, const QString& message);
	// 交还后端时把所有挂着的接管请求失败掉
	void failTakeoverPending(const QString& code, const QString& message);
	void sweepTakeoverTimeouts();

	// 进入/离开接管态的一次性收尾（内置 dsh 的认证 / mux 交还由 DshApiClient 处理）
	void enterTakenoverState();
	void leaveTakenoverState();

	// 每个接管调用一个唯一 rpcId；扩展回填与超时扫描都靠它匹配。
	static QString nextRpcId();

	// 接管态出站请求的回填时限：扩展不回填时不能让调用方永久挂起。
	static constexpr qint64 kTakeoverCallTimeoutMs = 120000;
	// session/prompt 是唯一允许长时间运行的接管调用。
	static constexpr qint64 kTakeoverPromptTimeoutMs = 600000;

	QHash<QString, Entry> m_entries;
	QString m_activeId;

	DshApiClient* m_dsh = nullptr;
	QHash<QString, PendingCall> m_pending;
	QTimer* m_takeoverSweep = nullptr;
	QString m_currentSessionId;

	bool m_takenover = false;
	// 本类作为 kMainWindow（VirtualMain）时，"已连接"是否已经发过 —— 见 HandleConnected
	bool m_injectConnectedEmitted = false;
	bool m_destroyed = false;
};
