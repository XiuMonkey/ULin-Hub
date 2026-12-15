// 见 QmlBridge.h：QML 唯一的门，只做接线（转调 + 属性/信号转发）。
//   服务端/客户端生命周期与会话 RPC  → core/ClientRuntime
//   发送策略与自愈状态机            → common/session/ChatController
//   主题切换编排                    → qmlbridge/ThemeController
// 带逻辑的模型/控制器都在 common/**；留在这里的只有接线，以及"当前会话 id"这类纯界面状态。

#include "qmlbridge/QmlBridge.h"
#include "ExtensionSystem/HostUi.h"

#include "common/session/ChatController.h"
#include "common/session/TraceModel.h"   // trace() 把 TraceModel* 当 QAbstractItemModel* 返回，需要完整类型
#include "common/agent/ToolsFilter.h"
#include "common/util/CodeHighlighter.h"
#include "common/util/CommonRegistry.h"
#include "common/util/ConnectionManager.h"
#include "common/util/Debugger.h"
#include "common/util/HostIndex.h"
#include "common/util/MarkdownSegmenter.h"
#include "common/ClientInfo.h"   // kPlatform：少量运行期平台分支（打开路径等）
#include "core/ClientRuntime.h"
#include "core/ServerManager.h"
#include "common/agent/dsh/DshApiClient.h"
#include "common/agent/MasterCoreHub.h"
#include "network/SessionCommands.h"
#include "qmlbridge/TerminalBridge.h"
#include "qmlbridge/FileBrowserBridge.h"
#include "qmlbridge/ThemeController.h"
#include "qmlbridge/ThemeBridge.h"

#include <QAbstractTextDocumentLayout>
#include <QDateTime>
#include <QGuiApplication>
#include <QScreen>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QQuickTextDocument>
#include <QQuickWindow>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTextFrame>
#include <QTextLayout>
#include <QUuid>
#include <QtGlobal>
#include <algorithm>
#include <QTextLine>
#include <QTextTable>
#include <QTimer>
#include <QUrl>
#include <QUrlQuery>
#include <QVariantMap>

#include <functional>

namespace
{
	// 界面上的"未分组"分组（见 SessionListModel::ungroupedWorkspaceKey）
	const char kUngroupedKey[] = "#ungrouped";

	// 流式正文的纯文本快路径判据：只有不含任何 Markdown 控制字符的内容才能直接 insertText；
	// 否则必须回落到 fragment 重排，避免链接/强调/代码/表格/HTML/实体等被当普通字面量插进文档。
	bool isPlainStreamingText(const QString& text)
	{
		for (const QChar ch : text) {
			if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')
				|| ch == QLatin1Char('#') || ch == QLatin1Char('*') || ch == QLatin1Char('_')
				|| ch == QLatin1Char('`') || ch == QLatin1Char('[') || ch == QLatin1Char(']')
				|| ch == QLatin1Char('(') || ch == QLatin1Char(')') || ch == QLatin1Char('>')
				|| ch == QLatin1Char('|') || ch == QLatin1Char('~') || ch == QLatin1Char('$')
				|| ch == QLatin1Char('\\') || ch == QLatin1Char('<') || ch == QLatin1Char('&')) {
				return false;
			}
		}
		return true;
	}
}

QmlBridge& QmlBridge::instance()
{
	static QmlBridge bridge;
	return bridge;
}

QmlBridge::QmlBridge(QObject* parent)
	: QObject(parent)
{
	m_masterSwitchTimeout = new QTimer(this);
	m_masterSwitchTimeout->setSingleShot(true);
	connect(m_masterSwitchTimeout, &QTimer::timeout, this, [this]() {
		if (!m_masterSwitching)
			return;
		emit operationFailed(QStringLiteral("切换 Agent 后端超时，请重试"));
		finishMasterSwitch(false);
	});
}

void QmlBridge::init()
{
	// files kind 的 office 后端由客户端扩展登记；扩展加载晚于 QML 启动，所以监听登记信号。
	auto refreshOfficeBackend = []() {
		FileBrowserBridge::instance().setOfficeBackend(HostUi::instance().blockBackend(QStringLiteral("files")));
	};
	refreshOfficeBackend();
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kFileBrowser, &FileBrowserBridge::instance());
	connect(&HostUi::instance(), &HostUi::blockBackendChanged, this, [refreshOfficeBackend](const QString& kind) {
		if (kind == QStringLiteral("files"))
			refreshOfficeBackend();
	});

	MarkdownSegmenter::ensureHighlightRulesLoaded();  // 高亮规则（qrc）在切分正文之前装载一次

	// ---- 核心层：服务端 + 出站客户端 + 会话目录（业务都在那边）----
	m_runtime = new ClientRuntime(this);
	m_runtime->start();

	// 会话栏列表模型只读 core 的目录（数据不归它所有，见 SessionListModel.h）
	m_sessions = new SessionListModel(m_runtime->catalog(), this);
	m_sessionsBridge = new SessionsBridge(m_sessions,
		[this](const QString& id) { selectSession(id); },
		[this](const QString& id) { createSession(id); }, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kSessionList, m_sessions);

	DshApiClient* api = m_runtime->apiClient();
	MasterCoreHub* hub = m_runtime->coreHub();

	// 设置页（模型 / API key），会话栏 ⚙ 打开；必须在 api 之后（它要拿 api 发 RPC）
	m_settings = new SettingsController(hub, api, this);
	m_settingsBridge = new SettingsBridge(m_settings, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kSettingsController, m_settings);
	// 扩展注册 Master Agent 后刷新设置页；如果本地选中的是已注册后端，自动激活它。
	connect(hub, &MasterCoreHub::registeredChanged, this, [this, hub]() {
		if (m_settings)
			m_settings->refreshMasterBackends();
		const QString selected = hub->selectedId();
		if (!selected.isEmpty() && selected != QLatin1String("dsh")
			&& hub->activeId() != selected) {
			if (hub->ActivateMasterAgent(selected.toUtf8().constData())) {
				if (ServerManager* server = m_runtime->server())
					server->stopForTakeover();
			}
		}
	});
	// 插件市场：HTTP 与解析走 PluginMarketClient / PluginMarketModel
	m_plugins = new PluginMarketController(api, this);
	m_pluginsBridge = new PluginMarketBridge(m_plugins, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kPluginMarket, m_plugins);

	// 扩展管理：工具扩展 / 客户端扩展两种来源在 ExtensionManagerPage 里合成
	m_extensions = new ExtensionManagerPage(m_runtime->server(), m_runtime->toolHost(), this);
	m_extensionsBridge = new ExtensionsBridge(m_extensions, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kExtensionManager, m_extensions);

	// 斜杠命令（发现/过滤/执行）：命令不进模型历史，单独一层；发送分支在 sendPrompt()
	m_commands = new CommandController(api, this);
	m_commandsBridge = new CommandBridge(m_commands, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kCommandController, m_commands);

	// /permission 切完权限后重读一次投影；命令本身是异步的，等一个小延迟让服务端先落事件。
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.commands.executionFinished"),
		m_commands, &CommandController::executionFinished, this, [this](bool ok, const QString&) {
		if (ok)
			QTimer::singleShot(180, this, &QmlBridge::refreshPermissionPreset);
	});
	// 面板栏「终端」块：会话对象由 TerminalBridge 按块 id 管，这里只把唯一的出站客户端交给它
	TerminalBridge::instance().init(api, hub);

	// 用户保存服务器地址后重启内置服务端
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.settings.serverRestart"),
		m_settings, &SettingsController::serverRestartRequested, this, [this]() {
		m_runtime->restartServer();
		});
	// Master 切换：切到扩展先停内置 DSH；切回 dsh 复位接管标记并重新拉起内置服务端。
	connect(m_settings, &SettingsController::masterSwitchStarting, this, [this]() {
		// 在 SettingsController::closePage() 前发出，设置页可据此跳过收回动画。
		emit agentSwitchStarting();
	});
	connect(m_settings, &SettingsController::masterBackendChangeRequested, this,
		[this](const QString& backendId) {
			// 从设置页直接调 selectMasterBackend 的旧路径也要有遮罩；
			// beginMasterSwitch() 已经先亮过遮罩时这里不重复清空。
			if (!m_masterSwitching)
				beginMasterSwitchVisual(backendId);
			ServerManager* server = m_runtime->server();
			if (!server) {
				finishMasterSwitch(false);
				return;
			}
			if (backendId == QLatin1String("dsh")) {
				ServerManager::setTakenover(false);
				m_runtime->restartServer();
			}
			else {
				server->stopForTakeover();
				// 扩展接管是同步完成；留一小段遮罩让切换动作有明确反馈。
				QTimer::singleShot(850, this, [this]() {
					if (m_masterSwitching)
						finishMasterSwitch(true);
				});
			}
		});
	connect(m_settings, &SettingsController::masterBackendSwitchFailed, this,
		[this](const QString&, const QString& reason) {
			if (!m_masterSwitching)
				return;
			emit operationFailed(QStringLiteral("切换 Agent 后端失败：%1").arg(reason));
			finishMasterSwitch(false);
		});

	// 风格包重置后热重载 QML 侧 token：SettingsController 在领域层，不许反向 include qmlbridge，
	// 于是由它发信号、这里落地。
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.settings.stylesReset"),
		m_settings, &SettingsController::stylesReset, this, []() {
		ThemeBridge::instance().reload();
		});
	// 插件市场装完市场包也要重启内置服务端（新插件才会被加载）：PluginMarketController 在领域层，
	// 不许反向 include core，于是由它发信号、这里落地。
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.plugins.serverRestart"),
		m_plugins, &PluginMarketController::serverRestartRequested, this, [this]() {
		m_runtime->restartServer();
		});

	// ---- 业务层：消息区（follow 快照 + mux 事件 -> 消息模型）+ 发送/自愈 ----
	m_chat = new ChatController(hub, api, m_runtime->agentSession(), this);
	m_dshPromptClient = new DshPromptClient(m_commands, m_chat, this);
	CommonRegistry::instance().AddToRegistry(DshHostIndex::kChatController, m_chat);
	syncPromptTakeover(!m_settings
		|| m_settings->masterBackend().compare(QLatin1String("dsh"), Qt::CaseInsensitive) == 0);
	connect(hub, &MasterCoreHub::activeChanged, this,
		[this](const QString& backendId) {
			syncPromptTakeover(backendId.compare(QLatin1String("dsh"), Qt::CaseInsensitive) == 0);
		});
	// 新增/更新模型后目录会变：输入区的模型选择器必须跟着刷新，否则新模型要等换会话才出现。
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.settings.modelAdded"),
		m_settings, &SettingsController::modelAdded, this, [this](const QString&, const QString&) {
		m_chat->refreshModelCatalog();
	});
	// 凭据变化也会改变模型目录的可见性（缺 Key 的模型变可用），同样立即刷新。
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.settings.modelCatalogChanged"),
		m_settings, &SettingsController::modelCatalogChanged, this, [this]() {
		m_chat->refreshModelCatalog();
	});
	// 命令注册表变了（插件运行期注册/注销命令）⇒ 重拉当前会话的命令表
	ConnectionManager::instance().RegisterConnection(QStringLiteral("host.chat.commandRegistryChanged"),
		m_chat, &ChatController::commandRegistryChanged, this, [this]() {
		if (!m_currentSessionId.isEmpty())
			m_commands->refresh(m_currentSessionId);
	});
	// ---- 主题切换编排 ----
	m_theme = new ThemeController(this);

	// ---- 工具过滤器：数据层与形状（含摊平的行模型）都在它自己身上，桥只负责开关面板 ----
	m_toolsFilter = new ToolsFilter(this);
	m_toolsFilterBridge = new ToolsFilterBridge(m_toolsFilter, this);
	// 基地址跟着服务端走：每次拿到 baseUrl 就同步给过滤器（它只借 scheme/host/port）
	connect(m_runtime, &ClientRuntime::serverStateChanged, this, [this, api]() {
		m_toolsFilter->setBaseUrl(api->baseUrl());
	});
	m_toolsFilter->setBaseUrl(api->baseUrl());

	wireRuntime();
	wireChat();
}

// 接线：core 的信号 → 本类的属性信号 / 业务层对象。**这里不写业务**。
void QmlBridge::wireRuntime()
{
	// 状态机（值是 core 里的，去重也在那边；这里只转发）
	connect(m_runtime, &ClientRuntime::statusChanged, this, [this](const QString&) { emit statusTextChanged(); });
	connect(m_runtime, &ClientRuntime::serverStateChanged, this, [this](const QString& state) {
		if (m_settings)
			m_settings->setServerState(state);
		emit serverStateChanged();
		if (m_masterSwitching && m_masterSwitchTarget == QLatin1String("dsh")
			&& state == QLatin1String("connected")) {
			QTimer::singleShot(180, this, [this]() {
				if (m_masterSwitching && m_masterSwitchTarget == QLatin1String("dsh")
					&& m_runtime->serverState() == QLatin1String("connected"))
					finishMasterSwitch(true);
			});
		}
	});
	if (m_settings)
		m_settings->setServerState(m_runtime->serverState());
	connect(m_runtime, &ClientRuntime::initializingChanged, this, [this](bool) { emit initializingChanged(); });

	// 目录变了 → 列表模型整份重建；列表空时给一句引导
	connect(m_runtime, &ClientRuntime::catalogChanged, this, [this]() {
		emit archivedSessionsChanged();
		if (m_sessions)
			m_sessions->rebuild();

		// 工作区标题/归属可能随目录刷新变化：让顶栏与输入框的 currentWorkspaceTitle 重新求值。
		emit currentSessionChanged();

		// 子代理会话的标题/运行态也来自 session.list：列表重建后顶栏页签跟着重画
		refreshPeerRoot();
		emit peerTabsChanged();
	});

	// 子代理目录（会话投影 subagentCatalog）变了：顶栏"主 ↔ 子"页签重画
	connect(m_runtime, &ClientRuntime::peerCatalogChanged, this, [this]() {
		// 父目录可能在"进入子代理之后"才到（冷父会话）：这里把组根从子代理纠正回父会话，
		// 否则页签行会一直把子代理当成组根（= 切回父会话后仍看到子代理那颗）。
		refreshPeerRoot();
		emit peerTabsChanged();
	});

	// 列表拉回来：按服务端建议自动选中（第一个非运行中的会话）
	connect(m_runtime, &ClientRuntime::sessionsRefreshed, this, [this](const QString& autoSelectSessionId) {
		if (!m_sessions)
			return;
		const QString keep = m_sessions->selectedSessionId();
		m_sessions->rebuild();

		// 后端切换期间不要让目录刷新自动选中旧/新会话，否则遮罩后面消息区又会亮起来。
		if (m_masterSwitching)
			return;

		// 启动/刷新后的目标会话：优先保留当前已选，其次保持会话栏选中，最后用
		// SessionCatalog::autoSelectSessionId()（= updatedAt 最新的未归档会话，含运行中）。
		QString target = m_currentSessionId;
		if (target.isEmpty()) {
			if (!keep.isEmpty())
				target = keep;
			else if (!autoSelectSessionId.isEmpty())
				target = autoSelectSessionId;
			else if (m_sessions->catalog())
				target = m_sessions->catalog()->autoSelectSessionId();
		}
		if (!target.isEmpty()) {
			if (target != m_currentSessionId)
				selectSession(target);
			else
				m_sessions->setSelectedSession(target);
		}

		// 自动化任务页的「新建任务」：创建成功后切到新会话，别让用户停在旧对话里。
		if (m_pendingScheduleSessionSelect) {
			m_pendingScheduleSessionSelect = false;
			if (!autoSelectSessionId.isEmpty())
				selectSession(autoSelectSessionId);
		}

		if (m_sessions->rowCount() == 0)
			m_runtime->setStatus(qtTrId("session_none_click_new"));

		refreshPeerRoot();       // 父目录/父子关系可能是这次刷新才到的
		emit peerTabsChanged();   // 标题/运行态可能是这次刷新才变的
	});

	// 会话被归档：删的正是当前会话就清空消息区、回到占位页（目录由 runtime 更新，这里只管界面状态）
	connect(m_runtime, &ClientRuntime::sessionArchived, this, [this](const QString& sessionId) {
		if (sessionId.isEmpty())
			return;

		if (m_currentSessionId == sessionId) {
			// 当前会话被归档：会话与页签组一起作废（只发一轮信号）
			m_currentSessionId.clear();
			m_peerRootId.clear();
			if (m_chat)
				m_chat->setSession(QString());
			emit currentSessionChanged();
			emit peerTabsChanged();
			return;
		}

		// 页签组根被归档（删的是当前所在组的父会话）：页签组作废
		if (m_peerRootId == sessionId) {
			m_peerRootId.clear();
			emit peerTabsChanged();
		}
	});

	// operationFailed 要原样转发给 QML 弹 Toast：吞掉的话用户只看到"点了没反应"。
	connect(m_runtime, &ClientRuntime::operationFailed, this, &QmlBridge::operationFailed);
	connect(m_runtime, &ClientRuntime::sessionCreateFailed, this, &QmlBridge::sessionCreateFailed);
	connect(m_runtime, &ClientRuntime::sessionCreateFailed, this, [this](const QString&) {
		m_pendingScheduleSessionSelect = false;
	});

	// 会话被整份清空：当前会话连同消息区一起作废。选中态也必须清掉 ——
	// sessionsRefreshed 的自动选中只在 keep.isEmpty() 时生效，留着旧选中项新会话就选不上。
	connect(m_runtime, &ClientRuntime::sessionsCleared, this, [this]() {
		m_currentSessionId.clear();
		m_peerRootId.clear();
		if (m_chat)
			m_chat->setSession(QString());
		if (m_sessions)
			m_sessions->setSelectedSession(QString());
		emit currentSessionChanged();
		emit peerTabsChanged();
	});

	// 服务端重连：如果发送链路攒着一条待补发的（"会话被旧进程占用"自愈），在这里补发
	connect(m_runtime->coreHub(), &MasterCoreHub::connected, this, [this]() {
		if (!m_chat || !m_runtime)
			return;
		if (m_chat->hasPendingRetry() && !m_currentSessionId.isEmpty()) {
			m_runtime->refollow(m_currentSessionId);
			QTimer::singleShot(400, this, [this]() { m_chat->sendPromptAgain(); });
		}
	});
}

// 接线：业务层的信号 → 本类的属性信号
void QmlBridge::wireChat()
{
	// 事件入口（follow 快照 / mux 帧 / 会话投影）由 ChatController::connectApi() 自己接，
	// 这里只把它的信号转发给 QML —— 桥因此不碰 QJson、不认识事件结构。
	m_chat->connectApi();

	connect(m_chat, &ChatController::messagesChanged, this, &QmlBridge::messageCountChanged);
	connect(m_chat, &ChatController::streamingChanged, this, &QmlBridge::streamingChanged);
	connect(m_chat, &ChatController::turnElapsedChanged, this, &QmlBridge::turnElapsedChanged);
	connect(m_chat, &ChatController::cancellingChanged, this, &QmlBridge::cancellingChanged);
	connect(m_chat, &ChatController::turnFinished, this, &QmlBridge::lastTurnEmptyChanged);
	connect(m_chat, &ChatController::statsLineChanged, this, &QmlBridge::statsLineChanged);

	// 轨迹顶部概览（轮次/步骤/工具/token/时长）：模型算好一份 map，桥只转发
	connect(m_chat->trace(), &TraceModel::summaryChanged, this, &QmlBridge::traceSummaryChanged);
	connect(m_chat, &ChatController::interactionChanged, this, &QmlBridge::interactionChanged);
	connect(m_chat, &ChatController::answerSelectionsChanged, this, &QmlBridge::answerSelectionsChanged);
	connect(m_chat, &ChatController::sessionLoadingChanged, this, &QmlBridge::sessionLoadingChanged);
	connect(m_chat, &ChatController::olderChanged, this, &QmlBridge::olderChanged);
	connect(m_chat, &ChatController::olderPrepended, this, &QmlBridge::olderPrepended);

	// 子代理那边有新动静（目录/回传/结束）⇒ 1.2s 去抖后重拉一次 running。
	// 必须重拉：引擎的 running 只在 session/list 里现算（agents.status），投影帧不推 ——
	// 不拉的话子代理跑得再欢，顶栏也一直"未在运行"。
	m_peerStateTimer = new QTimer(this);
	m_peerStateTimer->setSingleShot(true);
	m_peerStateTimer->setInterval(1200);
	connect(m_peerStateTimer, &QTimer::timeout, this, &QmlBridge::refreshSessionStates);
	connect(m_chat, &ChatController::peerActivitySeen, this, [this]() {
		if (m_peerStateTimer && !m_peerStateTimer->isActive())
			m_peerStateTimer->start();
	});
	connect(m_chat, &ChatController::catalogChanged, this, &QmlBridge::modelCatalogChanged);

	// 后台任务名册（引擎 job/list 流 → ChatController → QML）
	connect(m_chat, &ChatController::jobsChanged, this, &QmlBridge::jobsChanged);
	connect(m_chat, &ChatController::todosChanged, this, &QmlBridge::todosChanged);
	connect(m_chat, &ChatController::goalChanged, this, &QmlBridge::goalChanged);
	// 扩展把产物（如截图）交给输入框：HostUi 只发信号，落到这里的待发附件列表
	connect(&HostUi::instance(), &HostUi::composerFilesRequested, this, [this](const QStringList& paths) {
		if (!m_chat || paths.isEmpty())
			return;
		QVariantList urls;
		for (const QString& path : paths)
			urls.append(QUrl::fromLocalFile(path).toString());
		m_chat->addFiles(urls);
	});
	connect(m_chat, &ChatController::pendingAttachmentsChanged, this, &QmlBridge::pendingAttachmentsChanged);
	connect(m_chat, &ChatController::attachmentSourceReady, this, [this](const QString&) {
		++m_attachmentRevision;
		emit attachmentRevisionChanged();
	});
}

// ------------------------------------------------------------------
// 会话 / 工作区：转调 core（换算是 core 的事，界面 key 只在这里出现）
// ------------------------------------------------------------------

QVariantList QmlBridge::archivedSessions() const
{
	QVariantList list;
	if (!m_sessions)
		return list;
	const SessionCatalog* catalog = m_sessions->catalog();
	if (!catalog)
		return list;
	for (const SessionRecord& record : catalog->archivedSessions()) {
		QVariantMap row;
		row.insert(QStringLiteral("sessionId"), record.sessionId);
		row.insert(QStringLiteral("title"), record.title);
		row.insert(QStringLiteral("updatedAt"), record.updatedAtMs);
		row.insert(QStringLiteral("workspaceId"), record.workspaceId);
		list.append(row);
	}
	return list;
}

void QmlBridge::unarchiveArchivedSession(const QString& sessionId)
{
	if (m_runtime)
		m_runtime->unarchiveSession(sessionId);
}

void QmlBridge::deleteArchivedSession(const QString& sessionId)
{
	if (m_runtime)
		m_runtime->deleteSessionPermanently(sessionId);
}

void QmlBridge::refreshSessions()
{
	m_runtime->refreshSessions();
}

// 轻量刷新：只更新运行态（会话列表/顶栏页签那颗"运行中"点）。
// 触发：打开「子智能体」下拉、换会话、子代理活动事件（去抖）。
void QmlBridge::refreshSessionStates()
{
	if (m_runtime)
		m_runtime->refreshSessionStates();
}

void QmlBridge::refreshPermissionPreset()
{
	if (!m_runtime || m_currentSessionId.isEmpty())
		return;

	DshApiClient* api = m_runtime->apiClient();
	if (!api)
		return;

	const QString sessionId = m_currentSessionId;
	api->callMethod(QStringLiteral("session/projections"), SessionCommands::sessionProjections(sessionId),
		[this, sessionId](const QJsonObject& value) {
			if (sessionId != m_currentSessionId)
				return;
			const QString preset = value.value(QStringLiteral("values")).toObject()
				.value(QStringLiteral("permissions")).toObject()
				.value(QStringLiteral("currentValue")).toString();
			if (preset == m_permissionPreset)
				return;
			m_permissionPreset = preset;
			emit permissionPresetChanged();
		},
		[](const DshApiClient::RpcError&) {
			// 权限投影失败不挡输入：按钮保持"权限"占位，下一次切会话再读。
		});
}

void QmlBridge::setPermissionPreset(const QString& preset)
{
	const bool known = preset == QLatin1String("read-only")
		|| preset == QLatin1String("workspace-write")
		|| preset == QLatin1String("danger-full-access");
	if (!known || !m_commands || m_currentSessionId.isEmpty())
		return;

	// 引擎的官方写路径：/permission <preset>。成功后 executionFinished 会触发重读投影。
	m_commands->execute(m_currentSessionId, QStringLiteral("/permission ") + preset);
}

bool QmlBridge::permissionOptionActive(const QString& preset) const
{
	return !preset.isEmpty() && m_permissionPreset == preset;
}

bool QmlBridge::permissionOptionIsFull(const QString& preset) const
{
	return preset == QLatin1String("danger-full-access");
}

void QmlBridge::setFullAccessPermission()
{
	setPermissionPreset(QStringLiteral("danger-full-access"));
}

QString QmlBridge::permissionLabel() const
{
	if (m_permissionPreset == QLatin1String("read-only"))
		return qtTrId("permission_read_only");
	if (m_permissionPreset == QLatin1String("workspace-write"))
		return qtTrId("permission_workspace_write");
	if (m_permissionPreset == QLatin1String("danger-full-access"))
		return qtTrId("permission_full_access");
	return qtTrId("permission_title");
}

bool QmlBridge::permissionIsFull() const
{
	return m_permissionPreset == QLatin1String("danger-full-access");
}

QVariantList QmlBridge::permissionOptions() const
{
	auto option = [](const char* id, const char* label, const char* description) {
		QVariantMap row;
		row.insert(QStringLiteral("id"), QString::fromLatin1(id));
		row.insert(QStringLiteral("label"), qtTrId(label));
		row.insert(QStringLiteral("description"), qtTrId(description));
		return row;
	};
	return {
		option("read-only", "permission_read_only", "permission_read_only_desc"),
		option("workspace-write", "permission_workspace_write", "permission_workspace_write_desc"),
		option("danger-full-access", "permission_full_access", "permission_full_access_desc")
	};
}

void QmlBridge::createSession(const QString& workspaceId)
{
	m_runtime->createSession(workspaceId.isEmpty() ? QString::fromLatin1(kUngroupedKey) : workspaceId);
}

void QmlBridge::createWorkspace()
{
	// 目录选择是控件层的活（QFileDialog），RPC 交给 runtime
	const QString path = QFileDialog::getExistingDirectory(nullptr, qtTrId("sessionBar_choose_workspace"), QDir::homePath());
	if (path.isEmpty())
		return;
	m_runtime->createWorkspace(path);
}

void QmlBridge::deleteSession(const QString& sessionId)
{
	m_runtime->archiveSession(sessionId);
}

void QmlBridge::deleteWorkspace(const QString& workspaceId)
{
	m_runtime->deleteWorkspace(workspaceId);
}

void QmlBridge::clearAllSessions()
{
	m_runtime->clearAllSessions();
}

// 当前会话所属页签组的根：父目录已知就用父会话，否则当前会话自己。
// 页签行只从这一个根的直接子代理目录生成 —— 任何别的会话的子代理都不该混进来。
void QmlBridge::refreshPeerRoot()
{
	if (m_currentSessionId.isEmpty()) {
		m_peerRootId.clear();
		return;
	}

	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	const QString parentSessionId = catalog ? catalog->parentForSession(m_currentSessionId) : QString();
	m_peerRootId = parentSessionId.isEmpty() ? m_currentSessionId : parentSessionId;
}

void QmlBridge::setMasterSwitching(bool switching)
{
	if (m_masterSwitching == switching)
		return;
	m_masterSwitching = switching;
	emit masterSwitchingChanged();
}

void QmlBridge::clearConversationView()
{
	const bool hadSession = !m_currentSessionId.isEmpty();
	m_currentSessionId.clear();
	m_peerRootId.clear();
	if (m_sessions)
		m_sessions->setSelectedSession(QString());
	if (m_chat)
		m_chat->setSession(QString());
	if (m_runtime)
		m_runtime->followSession(QString());   // 同时清掉 AgentSessionClient 的 follow 愿望账
	if (hadSession)
		emit currentSessionChanged();
	emit peerTabsChanged();
}

void QmlBridge::beginMasterSwitchVisual(const QString& backendId)
{
	m_masterSwitchTarget = backendId.trimmed();
	setMasterSwitching(true);
	clearConversationView();
	m_masterSwitchTimeout->start(15000);
	if (m_runtime)
		m_runtime->setStatus(qtTrId("status_switching_backend"));
	emit statusTextChanged();
}

void QmlBridge::beginMasterSwitch(const QString& backendId)
{
	if (!m_settings)
		return;
	const QString id = backendId.trimmed();
	if (id.isEmpty() || id == m_settings->masterBackend())
		return;
	bool known = false;
	for (const QVariant& value : m_settings->masterBackends()) {
		if (value.toMap().value(QStringLiteral("id")).toString() == id) {
			known = true;
			break;
		}
	}
	if (!known)
		return;

	// 先让遮罩和清空在下一帧画出来，再执行可能卡住 UI 的后端激活。
	beginMasterSwitchVisual(id);
	QTimer::singleShot(0, this, [this, id]() {
		if (m_masterSwitching && m_masterSwitchTarget == id)
			m_settings->selectMasterBackend(id);
	});
}

void QmlBridge::finishMasterSwitch(bool success)
{
	if (!m_masterSwitching)
		return;
	const QString target = m_masterSwitchTarget;
	m_masterSwitchTarget.clear();
	if (m_masterSwitchTimeout)
		m_masterSwitchTimeout->stop();
	setMasterSwitching(false);
	if (success) {
		const QString name = m_settings ? m_settings->masterBackendName() : target;
		emit masterSwitchFinished(name.isEmpty() ? target : name);

		// 等新后端扩展开关/接管稳定后，再打开它的设置面板；扩展自己的
		// “Agent”页切换内核后，设置无需手动关开即可跟到新后端。
		QTimer::singleShot(150, this, [this]() { emit agentSettingsRequested(); });
		if (m_runtime)
			m_runtime->setStatus(QString());
		emit statusTextChanged();
	}
}

void QmlBridge::selectSession(const QString& sessionId)
{
	if (sessionId.isEmpty() || m_currentSessionId == sessionId)
		return;

	m_currentSessionId = sessionId;
	if (m_sessions)
		m_sessions->setSelectedSession(sessionId);

	// 组根按**当前会话**重算：目标是子代理就跟着父会话，否则就是自己。
	// 父子关系来自引擎：subagentCatalog 投影优先，session.list 的 parentSessionId 兜底。
	refreshPeerRoot();
	if (MasterCoreHub* hub = m_runtime->coreHub())
		hub->setCurrentSessionId(sessionId);   // 扩展经 VirtualMain 读

	// 消息区换会话（清空 + 记住当前会话），再把跟随流切过去：首帧快照会由 ChatController 接收。
	// 子代理的地址形状（parent + mode）由 ClientRuntime 从 catalog 解析，follow/page 都走 subagent address。
	m_chat->setSession(sessionId);

	// 会话级模型选择来自 session/list 行投影 modelSelection：先应用到 chip 的 override 再重拉目录，
	// 没有记录就清掉上一会话的残留 override，chip 回到目录默认。
	QString selProvider, selModel, selEffort;
	if (m_sessions && m_sessions->catalog()
		&& m_sessions->catalog()->modelSelectionFor(sessionId, &selProvider, &selModel, &selEffort))
		m_chat->applySessionModelSelection(selProvider, selModel, selEffort);
	else
		m_chat->applySessionModelSelection(QString(), QString(), QString());
	m_chat->refreshModelCatalog();  // 输入区的模型/思考 chip 按会话重拉
	m_runtime->followSession(sessionId);   // 同时会换掉 job/list 名册流

	// 顺手把运行态刷一次：换到子代理/切回父会话都是"看谁在跑"的时刻，
	// 而 session.list 的 running 是快照，启动后不再自动更新。
	m_runtime->refreshSessionStates();

	// 命令是**按 agent（会话）注册**的：换会话必须重拉，否则会拿上一个会话的命令表。
	// 子代理会话没有 commands/list（引擎回 session/agent-busy）⇒ 清空。
	// 组根 == 当前会话 ⇔ 目标是普通会话，只有这种才重拉。
	if (m_peerRootId == m_currentSessionId)
		m_commands->refresh(sessionId);
	else
		m_commands->clear();

	m_sessions->setSelectedSession(sessionId);
	emit currentSessionChanged();

	// 权限预设是会话级的投影：切会话先清空旧值（按钮回到"权限"占位），再读新会话。
	if (!m_permissionPreset.isEmpty()) {
		m_permissionPreset.clear();
		emit permissionPresetChanged();
	}
	refreshPermissionPreset();

	emit peerTabsChanged();
}

// ------------------------------------------------------------------
// 子代理页签（顶栏"主 ↔ 子"）
// ------------------------------------------------------------------

// 当前页签组根会话的直接子代理（不含主会话自己）：顶栏「子智能体」下拉框的列表来源，
// 页签行也只在里面找"当前子代理"那一行（父会话不画子代理）。
// 目录是引擎 subagentCatalog 投影的原样内容；标题优先用目录里的 label（continuable 必有、
// one-shot 可缺），缺了退回该子会话的标题，再退回 id。
QVariantList QmlBridge::peerTabs() const
{
	QVariantList rows;
	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog || m_peerRootId.isEmpty())
		return rows;

	const QJsonArray entries = catalog->subagentCatalog(m_peerRootId);
	for (const QJsonValue& value : entries) {
		const QJsonObject entry = value.toObject();
		const QString id = entry.value(QStringLiteral("id")).toString();
		if (id.isEmpty())
			continue;

		QString label = entry.value(QStringLiteral("label")).toString();
		if (label.isEmpty())
			label = catalog->childTitleFor(id);
		if (label.isEmpty())
			label = id;

		QVariantMap row;
		row.insert(QStringLiteral("id"), id);
		row.insert(QStringLiteral("label"), label);
		row.insert(QStringLiteral("mode"), entry.value(QStringLiteral("mode")).toString());
		row.insert(QStringLiteral("running"), catalog->childRunning(id));
		rows.append(row);
	}

	// 兜底：父会话的目录还没到（冷父会话、投影没推来）但当前会话确实是它的子代理时，
	// 至少保留"当前子代理"这一行 —— 下拉框里能看见它，页签第二颗也能拿到真实标题。
	if (rows.isEmpty() && m_currentSessionId != m_peerRootId
		&& catalog->parentForSession(m_currentSessionId) == m_peerRootId) {
		QString label = catalog->childTitleFor(m_currentSessionId);
		if (label.isEmpty())
			label = m_currentSessionId;

		QVariantMap row;
		row.insert(QStringLiteral("id"), m_currentSessionId);
		row.insert(QStringLiteral("label"), label);
		row.insert(QStringLiteral("mode"), QString());
		row.insert(QStringLiteral("running"), catalog->childRunning(m_currentSessionId));
		rows.append(row);
	}

	return rows;
}

QString QmlBridge::peerRootTitle() const
{
	if (m_peerRootId.isEmpty())
		return currentSessionTitle();

	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog)
		return m_peerRootId;

	QString title = catalog->titleFor(m_peerRootId);
	if (title.isEmpty())
		title = catalog->childTitleFor(m_peerRootId);
	return title.isEmpty() ? m_peerRootId : title;
}

int QmlBridge::subagentCount() const
{
	return peerTabs().size();
}

bool QmlBridge::subagentRunning() const
{
	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog || m_peerRootId.isEmpty())
		return false;

	const QJsonArray entries = catalog->subagentCatalog(m_peerRootId);
	for (const QJsonValue& value : entries) {
		const QString id = value.toObject().value(QStringLiteral("id")).toString();
		if (!id.isEmpty() && catalog->childRunning(id))
			return true;
	}
	// 兜底行（父目录未到）：当前子代理的运行态也要算进去
	return catalog->childRunning(m_currentSessionId);
}

QVariantList QmlBridge::jobs() const
{
	return m_chat ? m_chat->jobs() : QVariantList();
}

int QmlBridge::jobCount() const
{
	return m_chat ? m_chat->jobCount() : 0;
}

bool QmlBridge::jobRunning() const
{
	return m_chat && m_chat->jobRunning();
}

QVariantList QmlBridge::todos() const
{
	return m_chat ? m_chat->todos() : QVariantList();
}

QVariantMap QmlBridge::goal() const
{
	return m_chat ? m_chat->goal() : QVariantMap();
}

void QmlBridge::actOnGoal(const QString& action, const QString& objective)
{
	if (m_chat)
		m_chat->actOnGoal(action, objective);
}

QString QmlBridge::currentSessionTitle() const
{
	if (m_currentSessionId.isEmpty() || !m_sessions)
		return QString();

	const SessionCatalog* catalog = m_sessions->catalog();
	QString title = catalog->titleFor(m_currentSessionId);
	if (title.isEmpty())   // 当前会话可能是子代理（不进会话栏，标题在另一张表里）
		title = catalog->childTitleFor(m_currentSessionId);
	return title.isEmpty() ? qtTrId("session_untitled") : title;
}

// 当前会话所属工作区的显示名；未分组（workspaceId 为空）返回空串，由 QML 决定是否隐藏。
QString QmlBridge::currentWorkspaceTitle() const
{
	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog || m_currentSessionId.isEmpty())
		return QString();

	const QString workspaceId = catalog->workspaceFor(m_currentSessionId);
	if (workspaceId.isEmpty())
		return QString();

	for (const WorkspaceRecord& workspace : catalog->workspaces()) {
		if (workspace.workspaceId == workspaceId)
			return workspace.title;
	}
	return QString();
}

QString QmlBridge::currentWorkspacePath() const
{
	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog || m_currentSessionId.isEmpty())
		return QString();
	const QString id = catalog->workspaceFor(m_currentSessionId);
	const auto isDir = [](const QString& path) {
		return !path.isEmpty() && QFileInfo(path).isDir();
	};
	for (const WorkspaceRecord& workspace : catalog->workspaces()) {
		if (workspace.workspaceId == id && isDir(workspace.path))
			return workspace.path;
	}
	// 工作区记录没有 path、或 path 指向旧构建目录（已不存在）时，退回会话 cwd。
	const QString cwd = catalog->cwdForSession(m_currentSessionId);
	if (isDir(cwd))
		return cwd;

	// 默认工作区是内置服务进程的 cwd；旧注册表可能记录的是已删除的发布目录。
	const QString fallback = QCoreApplication::applicationDirPath()
		+ QStringLiteral("/resources/server/launch-root");
	if (isDir(fallback))
		return fallback;
	qInfo().noquote() << "[Files] 没有可用的工作区目录 session=" << m_currentSessionId
		<< "workspace=" << id << "cwd=" << cwd;
	return QString();
}

QString QmlBridge::currentWorkspaceId() const
{
	const SessionCatalog* catalog = m_sessions ? m_sessions->catalog() : nullptr;
	if (!catalog || m_currentSessionId.isEmpty())
		return QString();

	return catalog->workspaceFor(m_currentSessionId);
}

// ------------------------------------------------------------------
// 会话收发：转调 ChatController（发送策略/自愈都在那边）
// ------------------------------------------------------------------

QVariantList QmlBridge::pendingAttachments() const
{
	return m_chat ? m_chat->pendingAttachments() : QVariantList();
}

void QmlBridge::chooseImageFiles()
{
	const QStringList files = QFileDialog::getOpenFileNames(nullptr, QStringLiteral("\u9009\u62e9\u56fe\u7247"),
		QString(), QStringLiteral("\u56fe\u7247 (*.png *.jpg *.jpeg *.webp *.gif)"));
	if (files.isEmpty())
		return;
	QVariantList urls;
	for (const QString& file : files)
		urls.append(QUrl::fromLocalFile(file).toString());
	addAttachments(urls);
}

void QmlBridge::addAttachments(const QVariantList& urls)
{
	if (m_chat)
		m_chat->addImageFiles(urls);
}

void QmlBridge::captureScreenArea(int x, int y, int width, int height)
{
	if (width < 2 || height < 2 || !m_chat)
		return;

	QScreen* screen = QGuiApplication::screenAt(QPoint(x, y));
	if (screen == nullptr)
		screen = QGuiApplication::primaryScreen();
	if (screen == nullptr)
		return;

	const QRect geometry = screen->geometry();
	const QImage shot = screen->grabWindow(0, x - geometry.x(), y - geometry.y(), width, height).toImage();
	if (shot.isNull())
		return;

	// 截图是进程私有临时文件：落 ULINHUB_TEMP_RUN，退出时随 run-<uuid> 一并清掉
	const QString runDir = qEnvironmentVariable("ULINHUB_TEMP_RUN").trimmed();
	const QString dirPath = (runDir.isEmpty()
		? QGuiApplication::applicationDirPath() + QStringLiteral("/temp")
		: runDir) + QStringLiteral("/screenshots");
	QDir().mkpath(dirPath);
	const QString path = dirPath + QStringLiteral("/shot-")
		+ QUuid::createUuid().toString(QUuid::WithoutBraces) + QStringLiteral(".png");
	if (!shot.save(path, "PNG")) {
		qWarning().noquote() << "[Screenshot] save failed:" << path;
		return;
	}

	m_chat->addImageFiles({ QUrl::fromLocalFile(path) });
}

void QmlBridge::askBrowserContext(const QVariantMap& context)
{
	if (!m_runtime || !m_chat)
		return;
	DshApiClient* api = m_runtime->apiClient();
	if (!api)
		return;
	QNetworkAccessManager* nam = api->networkAccessManager();
	if (!nam)
		return;

	const QString ref = QUuid::createUuid().toString(QUuid::WithoutBraces);
	QVariantMap payload = context;
	payload.insert(QStringLiteral("sessionId"), m_currentSessionId);
	payload.insert(QStringLiteral("ref"), ref);

	QUrl url = api->baseUrl();
	url.setPath(QStringLiteral("/api/ulin-kit/browser-context"));
	QNetworkRequest request(url);
	request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
	const QByteArray body = QJsonDocument(QJsonObject::fromVariantMap(payload)).toJson(QJsonDocument::Compact);

	QNetworkReply* reply = nam->post(request, body);
	connect(reply, &QNetworkReply::finished, this, [this, reply, ref, context]() {
		if (reply->error() != QNetworkReply::NoError) {
			qWarning().noquote() << "[Browser] 推送浏览器上下文失败:"
				<< reply->errorString() << reply->readAll();
		}
		reply->deleteLater();

		QVariantMap card = context;
		card.insert(QStringLiteral("ref"), ref);
		card.insert(QStringLiteral("prompt"), QStringLiteral("读取浏览器内容"));
		if (m_chat)
			m_chat->addBrowserContext(card);
	});
}

void QmlBridge::quoteMessageText(const QString& text)
{
	if (m_chat)
		m_chat->addQuote(text);
}

void QmlBridge::removeAttachment(int index)
{
	if (m_chat)
		m_chat->removePendingAttachment(index);
}

QString QmlBridge::attachmentSource(const QString& attachmentId)
{
	return m_chat ? m_chat->attachmentSource(attachmentId) : QString();
}

void QmlBridge::sendPrompt(const QString& text)
{
	if (!m_chat)
		return;

	m_chat->submitPrompt(m_currentSessionId, text,
		[this]() { m_runtime->restartServer(); },
		[this](const QString& line) {
			if (m_runtime->setStatus(line))
				emit statusTextChanged();
		});
}

void QmlBridge::syncPromptTakeover(bool dsh)
{
	if (dsh && !m_dshPromptTaken && m_dshPromptClient) {
		ConnectionManager::instance().TakeoverConnection(QStringLiteral("agent.prompt"), m_dshPromptClient, QStringLiteral("handlePrompt(QString,QString)"));
		m_dshPromptTaken = true;
	} else if (!dsh && m_dshPromptTaken) {
		ConnectionManager::instance().ReleaseTakeover(QStringLiteral("agent.prompt"));
		m_dshPromptTaken = false;
	}
}

void QmlBridge::cancelPrompt()
{
	m_chat->cancel();   // 见 ChatController::cancel
}

// ------------------------------------------------------------------
// 纯转发（getter / invokable）
// ------------------------------------------------------------------

bool QmlBridge::questionActive() const { return m_chat && m_chat->questionActive(); }
QVariantList QmlBridge::questions() const { return m_chat ? m_chat->questions() : QVariantList(); }
bool QmlBridge::approvalActive() const { return m_chat && m_chat->approvalActive(); }
QString QmlBridge::approvalToolName() const { return m_chat ? m_chat->approvalToolName() : QString(); }
QString QmlBridge::approvalReason() const { return m_chat ? m_chat->approvalReason() : QString(); }
QVariantList QmlBridge::answerSelections() const { return m_chat ? m_chat->answerSelections() : QVariantList(); }
void QmlBridge::submitAnswers(const QVariantList& answers) { if (m_chat) m_chat->submitAnswers(answers); }
void QmlBridge::toggleAnswerOption(int questionIndex, const QString& label) { if (m_chat) m_chat->toggleAnswerOption(questionIndex, label); }
void QmlBridge::setAnswerCustom(int questionIndex, const QString& text) { if (m_chat) m_chat->setAnswerCustom(questionIndex, text); }
void QmlBridge::submitAnswerSelections() { if (m_chat) m_chat->submitAnswerSelections(); }
void QmlBridge::respondApproval(bool allow) { if (m_chat) m_chat->respondApproval(allow); }
bool QmlBridge::olderAvailable() const { return m_chat && m_chat->olderAvailable(); }
bool QmlBridge::loadingOlder() const { return m_chat && m_chat->loadingOlder(); }
void QmlBridge::loadOlder() { if (m_chat) m_chat->loadOlder(); }

QAbstractItemModel* QmlBridge::messages() const { return m_chat ? m_chat->messages() : nullptr; }
QAbstractItemModel* QmlBridge::trace() const { return m_chat ? m_chat->trace() : nullptr; }
QVariantMap QmlBridge::traceSummary() const
{
	return m_chat && m_chat->trace() ? m_chat->trace()->summary() : QVariantMap();
}

void QmlBridge::setTracePaused(bool paused)
{
	// 轨迹视图在用户往回翻记录时调它：暂停追加，避免每次新事件都整表重建把滚动位置打回去
	if (m_chat && m_chat->trace())
		m_chat->trace()->setPaused(paused);
}

void QmlBridge::setTraceDeferred(bool deferred)
{
	if (m_chat)
		m_chat->setTraceDeferred(deferred);
}
int QmlBridge::messageCount() const { return m_chat ? m_chat->messageCount() : 0; }
bool QmlBridge::streaming() const { return m_chat && m_chat->streaming(); }
QString QmlBridge::turnElapsedText() const { return m_chat ? m_chat->turnElapsedText() : QString(); }
bool QmlBridge::cancelling() const { return m_chat && m_chat->cancelling(); }
bool QmlBridge::lastTurnEmpty() const { return m_chat && !m_chat->lastTurnHadOutput(); }

QString QmlBridge::statsLine() const { return m_chat ? m_chat->statsLine() : QString(); }
QVariantList QmlBridge::modelGroups() const { return m_chat ? m_chat->modelGroups() : QVariantList(); }
QVariantList QmlBridge::reasoningLevels() const { return m_chat ? m_chat->reasoningLevels() : QVariantList(); }
QString QmlBridge::currentModelName() const { return m_chat ? m_chat->currentModelName() : QString(); }
QString QmlBridge::currentLevelName() const { return m_chat ? m_chat->currentLevelName() : QString(); }
bool QmlBridge::useGenericLevels() const { return m_chat && m_chat->useGenericLevels(); }
bool QmlBridge::hasModels() const { return m_chat && m_chat->hasModels(); }
bool QmlBridge::modelCatalogMissing() const { return m_chat && m_chat->modelCatalogMissing(); }
void QmlBridge::selectModel(const QString& provider, const QString& model) { if (m_chat) m_chat->selectModel(provider, model); }
void QmlBridge::selectLevel(const QString& levelId) { if (m_chat) m_chat->selectLevel(levelId); }
void QmlBridge::refreshModelCatalog() { if (m_chat) m_chat->refreshModelCatalog(); }

bool QmlBridge::initializing() const { return m_runtime && m_runtime->initializing(); }
bool QmlBridge::sessionLoading() const { return m_chat && m_chat->sessionLoading(); }
QString QmlBridge::statusText() const { return m_runtime ? m_runtime->status() : QString(); }
QString QmlBridge::serverState() const { return m_runtime ? m_runtime->serverState() : QString(); }

// ------------------------------------------------------------------
// 主题 / 模型设置 / 诊断
// ------------------------------------------------------------------

void QmlBridge::toggleTheme()
{
	if (m_theme)
		m_theme->toggle();
}

bool QmlBridge::themeSwitching() const
{
	return m_theme && m_theme->switching();
}

// ---- 工具过滤器：桥只做"开关 + 拉一次" ----
void QmlBridge::openToolsFilter()
{
	// 这个函数只允许被调一次：两处都调就是"开→立刻收"，表现为"点了没反应"。排查时先看这行日志打了几次。
	qInfo().noquote() << "[Shell] openToolsFilter: open=" << m_toolsFilterOpen
		<< "session=" << (m_currentSessionId.isEmpty() ? QStringLiteral("(空)") : m_currentSessionId);

	if (m_settings && m_settings->masterBackend() == QLatin1String("ulincore")) {
		// ULinCore 模式下这颗按钮接管为 Intent 管理器；不再走官方工具过滤器。
		if (m_toolsFilterOpen) {
			closeToolsFilter();
			return;
		}
		if (m_currentSessionId.isEmpty()) {
			if (m_runtime->setStatus(qtTrId("toolfilter_no_session")))
				emit statusTextChanged();
			return;
		}
		m_toolsFilterOpen = true;
		emit toolsFilterOpenChanged();
		refreshIntentCatalog();
		return;
	}
	if (m_toolsFilterOpen) {   // 顶栏那颗图标当开关用：再点一次收起
		closeToolsFilter();
		return;
	}
	if (m_currentSessionId.isEmpty()) {
		if (m_runtime->setStatus(qtTrId("toolfilter_no_session")))
			emit statusTextChanged();
		return;
	}

	m_toolsFilterOpen = true;
	emit toolsFilterOpenChanged();

	// 打开时拉一次该会话的目录（没有配置文件时由 C++ 侧写一份初始版）
	m_toolsFilter->setBaseUrl(m_runtime->apiClient()->baseUrl());
	m_toolsFilter->refresh(m_currentSessionId);
}

void QmlBridge::closeToolsFilter()
{
	if (!m_toolsFilterOpen)
		return;
	m_toolsFilterOpen = false;
	emit toolsFilterOpenChanged();
}

void QmlBridge::refreshIntentCatalog()
{
	DshApiClient* api = m_runtime ? m_runtime->apiClient() : nullptr;
	if (!api || m_currentSessionId.isEmpty()) {
		m_intentCatalog.clear();
		m_intentCatalogBusy = false;
		emit intentCatalogChanged();
		return;
	}
	m_intentCatalogBusy = true;
	emit intentCatalogChanged();
	QJsonObject request{ { QStringLiteral("sessionId"), m_currentSessionId } };
	QJsonObject args{ { QStringLiteral("request"), request } };
	api->callMethod(QStringLiteral("intent/list"), args,
		[this](const QJsonObject& result) {
			m_intentCatalog = result.value(QStringLiteral("intents")).toArray().toVariantList();
			m_intentCatalogBusy = false;
			emit intentCatalogChanged();
		},
		[this](const DshApiClient::RpcError&) {
			m_intentCatalogBusy = false;
			emit intentCatalogChanged();
		});
}

void QmlBridge::setIntentVisible(const QString& name, bool visible)
{
	DshApiClient* api = m_runtime ? m_runtime->apiClient() : nullptr;
	if (!api || m_currentSessionId.isEmpty() || name.isEmpty())
		return;
	QJsonObject request{
		{ QStringLiteral("sessionId"), m_currentSessionId },
		{ QStringLiteral("name"), name },
		{ QStringLiteral("visible"), visible }
	};
	QJsonObject args{ { QStringLiteral("request"), request } };
	// 先本地翻转，界面即时响应；服务端回包后再以 intent/list 为准。
	for (int i = 0; i < m_intentCatalog.size(); ++i) {
		QVariantMap row = m_intentCatalog.at(i).toMap();
		if (row.value(QStringLiteral("name")).toString() == name) {
			row.insert(QStringLiteral("hidden"), !visible);
			m_intentCatalog[i] = row;
			break;
		}
	}
	emit intentCatalogChanged();
	api->callMethod(QStringLiteral("intent/setVisibility"), args,
		[this](const QJsonObject&) { refreshIntentCatalog(); },
		[this](const DshApiClient::RpcError&) { refreshIntentCatalog(); });
}

namespace {
// 自动化任务的规则摘要：只在界面上显示，不参与 RPC（服务端拿的是原始记录）。
QString scheduleDurationText(qint64 seconds)
{
	if (seconds >= 3600) {
		const double hours = seconds / 3600.0;
		return QStringLiteral("%1 小时").arg(hours < 10.0 ? QString::number(hours, 'g', 2) : QString::number(qRound64(hours)));
	}
	if (seconds >= 60)
		return QStringLiteral("%1 分钟").arg(qRound64(seconds / 60.0));
	return QStringLiteral("%1 秒").arg(seconds);
}

QString scheduleWeekdaysText(const QJsonArray& days)
{
	static const char* const kNames[] = { "", "一", "二", "三", "四", "五", "六", "日" };
	QStringList parts;
	for (const QJsonValue& value : days) {
		const int day = value.toInt();
		if (day >= 1 && day <= 7)
			parts << QStringLiteral("周") + QString::fromUtf8(kNames[day]);
	}
	return parts.join(QStringLiteral("、"));
}

QString scheduleRuleText(const QJsonObject& item)
{
	const QString kind = item.value(QStringLiteral("kind")).toString();
	if (kind == QLatin1String("after"))
		return scheduleDurationText(item.value(QStringLiteral("afterSeconds")).toInteger()) + QStringLiteral("后");
	if (kind == QLatin1String("at"))
		return QStringLiteral("指定时间");
	if (kind == QLatin1String("every"))
		return QStringLiteral("每 ") + scheduleDurationText(item.value(QStringLiteral("everySeconds")).toInteger());
	if (kind == QLatin1String("daily")) {
		const QString time = item.value(QStringLiteral("time")).toString().left(5);
		return QStringLiteral("每天 %1").arg(time);
	}
	if (kind == QLatin1String("weekly")) {
		const QString time = item.value(QStringLiteral("time")).toString().left(5);
		const QString days = scheduleWeekdaysText(item.value(QStringLiteral("weekdays")).toArray());
		return QStringLiteral("每%1 %2").arg(days, time);
	}
	if (kind == QLatin1String("cron"))
		return QStringLiteral("cron：%1 (%2)").arg(item.value(QStringLiteral("expression")).toString(),
			item.value(QStringLiteral("timeZone")).toString());
	return kind;
}

QString scheduleRelativeText(const QDateTime& when)
{
	if (!when.isValid())
		return QString();
	const qint64 seconds = QDateTime::currentDateTime().secsTo(when);
	if (seconds < 0)
		return QStringLiteral("已过期");
	if (seconds < 60)
		return QStringLiteral("%1 秒后").arg(seconds);
	if (seconds < 3600)
		return QStringLiteral("%1 分钟后").arg(seconds / 60);
	if (seconds < 86400)
		return QStringLiteral("%1 小时后").arg(seconds / 3600);
	return QStringLiteral("%1 天后").arg(seconds / 86400);
}
}   // namespace

void QmlBridge::openSchedulePage()
{
	if (m_scheduleOpen)
		return;
	m_scheduleOpen = true;
	emit scheduleOpenChanged();
	refreshSchedules();
}

void QmlBridge::closeSchedulePage()
{
	if (!m_scheduleOpen)
		return;
	m_scheduleOpen = false;
	emit scheduleOpenChanged();
}

void QmlBridge::refreshSchedules()
{
	DshApiClient* api = m_runtime ? m_runtime->apiClient() : nullptr;
	if (!api) {
		m_scheduleTasks.clear();
		m_scheduleBusy = false;
		m_scheduleStatus = qtTrId("schedule_server_not_ready");
		emit scheduleChanged();
		return;
	}

	m_scheduleBusy = true;
	m_scheduleStatus = qtTrId("schedule_loading");
	emit scheduleChanged();

	api->callMethodValue(QStringLiteral("schedule/catalog"), {},
		[this](const QJsonValue& value) {
			const QJsonArray items = value.toArray();
			QVariantList list;
			list.reserve(items.size());
			for (const QJsonValue& raw : items) {
				const QJsonObject item = raw.toObject();
				const QString sessionId = item.value(QStringLiteral("sessionId")).toString();

				QString sessionTitle;
				if (m_sessions) {
					for (int row = 0; row < m_sessions->rowCount(); ++row) {
						const QModelIndex index = m_sessions->index(row, 0);
						if (m_sessions->data(index, SessionListModel::SessionIdRole).toString() == sessionId) {
							sessionTitle = m_sessions->data(index, SessionListModel::TitleRole).toString();
							break;
						}
					}
				}

				const QString status = item.value(QStringLiteral("status")).toString();
				const bool active = status == QLatin1String("active");
				const QDateTime utc = QDateTime::fromString(item.value(QStringLiteral("scheduledAt")).toString(), Qt::ISODate);
				const QDateTime local = utc.toLocalTime();

				QVariantMap row;
				row.insert(QStringLiteral("id"), item.value(QStringLiteral("id")).toString());
				row.insert(QStringLiteral("kind"), item.value(QStringLiteral("kind")).toString());
				row.insert(QStringLiteral("title"), item.value(QStringLiteral("title")).toString());
				row.insert(QStringLiteral("prompt"), item.value(QStringLiteral("prompt")).toString());
				row.insert(QStringLiteral("sessionId"), sessionId);
				row.insert(QStringLiteral("sessionTitle"), sessionTitle.isEmpty() ? qtTrId("schedule_untitled_session") : sessionTitle);
				row.insert(QStringLiteral("status"), status);
				row.insert(QStringLiteral("active"), active);
				row.insert(QStringLiteral("statusText"), active ? qtTrId("schedule_status_active") : qtTrId("schedule_status_inactive"));
				row.insert(QStringLiteral("ruleText"), scheduleRuleText(item));
				row.insert(QStringLiteral("scheduledAt"), item.value(QStringLiteral("scheduledAt")).toString());
				row.insert(QStringLiteral("nextText"), local.isValid() ? local.toString(QStringLiteral("M月d日 HH:mm")) : QString());
				row.insert(QStringLiteral("nextRelative"), active ? scheduleRelativeText(local) : QStringLiteral("已结束"));
				const QJsonObject last = item.value(QStringLiteral("lastDelivery")).toObject();
				const QDateTime delivered = QDateTime::fromString(last.value(QStringLiteral("deliveredAt")).toString(), Qt::ISODate);
				row.insert(QStringLiteral("lastDeliveryText"),
					delivered.isValid() ? delivered.toLocalTime().toString(QStringLiteral("M月d日 HH:mm")) : QString());
				list.append(row);
			}

			std::sort(list.begin(), list.end(), [](const QVariant& a, const QVariant& b) {
				const QVariantMap left = a.toMap();
				const QVariantMap right = b.toMap();
				const bool leftActive = left.value(QStringLiteral("active")).toBool();
				const bool rightActive = right.value(QStringLiteral("active")).toBool();
				if (leftActive != rightActive)
					return leftActive;
				return left.value(QStringLiteral("scheduledAt")).toString()
					< right.value(QStringLiteral("scheduledAt")).toString();
			});

			m_scheduleTasks = list;
			m_scheduleBusy = false;
			m_scheduleStatus = list.isEmpty() ? qtTrId("schedule_empty") : QString();
			emit scheduleChanged();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Schedule] schedule/catalog failed:" << error.code << error.message;
			m_scheduleBusy = false;
			m_scheduleStatus = qtTrId("schedule_load_failed");
			emit scheduleChanged();
		});
}

void QmlBridge::deleteSchedule(const QString& id, const QString& sessionId)
{
	if (id.isEmpty() || sessionId.isEmpty())
		return;
	DshApiClient* api = m_runtime ? m_runtime->apiClient() : nullptr;
	if (!api)
		return;

	QJsonObject request;
	request.insert(QStringLiteral("id"), id);
	request.insert(QStringLiteral("sessionId"), sessionId);
	QJsonObject args;
	args.insert(QStringLiteral("request"), request);

	m_scheduleBusy = true;
	emit scheduleChanged();
	api->callMethod(QStringLiteral("schedule/delete"), args,
		[this](const QJsonObject&) {
			m_scheduleBusy = false;
			refreshSchedules();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Schedule] schedule/delete failed:" << error.code << error.message;
			m_scheduleBusy = false;
			m_scheduleStatus = qtTrId("schedule_delete_failed");
			emit scheduleChanged();
		});
}

void QmlBridge::openScheduleSession(const QString& sessionId)
{
	if (sessionId.isEmpty())
		return;
	closeSchedulePage();
	selectSession(sessionId);
}

void QmlBridge::createScheduleSession()
{
	// 服务端没有 schedule/create RPC：按 DSH Web 的做法开新会话，让 Agent 用 schedule_create 工具建任务。
	closeSchedulePage();
	m_pendingScheduleSessionSelect = true;
	createSession(QString());
}

void QmlBridge::refreshSkills(const QString& requestedSessionId)
{
	const QString sessionId = requestedSessionId.isEmpty() ? m_currentSessionId : requestedSessionId;
	if (sessionId.isEmpty() || !m_runtime) {
		m_skills.clear();
		m_skillsBusy = false;
		m_skillsStatus = qtTrId("skillfilter_no_session");
		emit skillsChanged();
		return;
	}
	DshApiClient* api = m_runtime->apiClient();
	if (!api) {
		m_skillsBusy = false;
		m_skillsStatus = qtTrId("toolfilter_server_not_ready");
		emit skillsChanged();
		return;
	}

	m_skillsBusy = true;
	m_skillsStatus = qtTrId("toolfilter_loading");
	emit skillsChanged();

	QJsonObject request;
	request.insert(QStringLiteral("sessionId"), sessionId);
	QJsonObject args;
	args.insert(QStringLiteral("request"), request);
	api->callMethod(QStringLiteral("skills/list"), args,
		[this](const QJsonObject& result) {
			const QJsonArray items = result.value(QStringLiteral("skills")).toArray();
			QVariantList skills;
			skills.reserve(items.size());
			for (const QJsonValue& value : items) {
				const QJsonObject item = value.toObject();
				const QString name = item.value(QStringLiteral("name")).toString();
				if (name.isEmpty())
					continue;
				QVariantMap row;
				row.insert(QStringLiteral("name"), name);
				row.insert(QStringLiteral("description"), item.value(QStringLiteral("description")).toString());
				row.insert(QStringLiteral("whenToUse"), item.value(QStringLiteral("whenToUse")).toString());
				row.insert(QStringLiteral("modelInvocable"), item.value(QStringLiteral("modelInvocable")).toBool(true));
				row.insert(QStringLiteral("path"), item.value(QStringLiteral("path")).toString());
				skills.append(row);
			}
			m_skills = skills;
			m_skillsBusy = false;
			m_skillsStatus = skills.isEmpty() ? qtTrId("skillfilter_empty") : QString();
			emit skillsChanged();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Skills] skills/list failed:" << error.code << error.message;
			m_skillsBusy = false;
			m_skillsStatus = qtTrId("skillfilter_load_failed");
			emit skillsChanged();
		});
}

QString QmlBridge::readSkillText(const QString& path) const
{
	if (path.isEmpty())
		return QString();
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return QString();
	constexpr qint64 kMaxBytes = 512 * 1024;
	QByteArray data = file.read(kMaxBytes + 1);
	const bool truncated = data.size() > kMaxBytes;
	if (truncated)
		data.truncate(kMaxBytes);
	QString text = QString::fromUtf8(data);
	if (truncated)
		text += QStringLiteral("\n\n[...truncated...]");
	return text;
}

void QmlBridge::openSkillPath(const QString& path)
{
	if (path.isEmpty())
		return;

	// 不要在主线程同步走 QDesktopServices：.md 的默认处理程序可能是 Electron/DDE 应用，
	// 它卡住时 ShellExecute 会把 ULin Hub 一起拖成未响应。改用独立的系统命令，宿主立刻返回。
	// 平台差异只有"用哪个程序打开"，按 ClientInfo::kPlatform 分支。
	const QString target = QDir::toNativeSeparators(QFileInfo(path).absoluteFilePath());
	const QString platform = QString::fromLatin1(ClientInfo::kPlatform);
	bool launched = false;
	if (platform.startsWith(QLatin1String("Windows")))
		launched = QProcess::startDetached(QStringLiteral("cmd.exe"),
			{ QStringLiteral("/c"), QStringLiteral("start"), QString(), target });
	else if (platform.startsWith(QLatin1String("macOS")))
		launched = QProcess::startDetached(QStringLiteral("open"), { target });
	else
		launched = QProcess::startDetached(QStringLiteral("xdg-open"), { target });
	if (!launched)
		qWarning().noquote() << "[Skills] failed to launch shell handler for" << target;
}

// ---- 面板栏：纯界面开关（不涉及数据，也就不需要会话/服务端）----
void QmlBridge::togglePanelBar()
{
	// 与 openToolsFilter 同理：只允许被调一次。顶栏那颗按钮只发信号、由 Shell 接到这里，
	// 两处都调就是"点了没反应"（开→立刻收）。
	if (m_panelBarOpen)
		closePanelBar();
	else
		openPanelBar();
}

void QmlBridge::openPanelBar()
{
	if (m_panelBarOpen)
		return;
	qDebug().noquote() << "[Shell] openPanelBar";
	m_panelBarOpen = true;
	emit panelBarOpenChanged();
}

void QmlBridge::closePanelBar()
{
	if (!m_panelBarOpen)
		return;
	m_panelBarOpen = false;
	emit panelBarOpenChanged();
}

void QmlBridge::markdownAttach(QObject* quickDocument, const QVariantMap& colors)
{
	QQuickTextDocument* quick = qobject_cast<QQuickTextDocument*>(quickDocument);
	if (quick == nullptr)
		return;

	MarkdownDocumentState state;
	state.colors = colors;
	m_markdownDocuments.insert(quickDocument, state);

	if (QTextDocument* document = quick->textDocument())
		document->clear();
}

void QmlBridge::markdownUpdate(QObject* quickDocument, const QString& markdown)
{
	auto it = m_markdownDocuments.find(quickDocument);
	if (it == m_markdownDocuments.end())
		return;
	QQuickTextDocument* quick = qobject_cast<QQuickTextDocument*>(quickDocument);
	if (quick == nullptr)
		return;
	QTextDocument* document = quick->textDocument();
	if (document == nullptr)
		return;

	MarkdownDocumentState& state = it.value();
	if (markdown == state.text)
		return;

	const bool extendsPrevious = !state.text.isEmpty() && markdown.startsWith(state.text);

	// 流式正常情况下新文本是旧文本的前缀扩展；如果不是（重放/换消息），整篇重建。
	if (!state.text.isEmpty() && !extendsPrevious) {
		document->clear();
		state.stableOffset = 0;
		state.stablePos = 0;
	}

	if (markdown.isEmpty()) {
		document->clear();
		state.text.clear();
		state.stableOffset = 0;
		state.stablePos = 0;
		return;
	}

	// 稳定边界：最后一个空行。它之前的段落已经不会再变，只需追加进 QTextDocument；
	// 最后一个段落仍在流式增长，每次只替换文档末尾那一小段。
	int stableOffset = 0;
	const int blank = markdown.lastIndexOf(QStringLiteral("\n\n"));
	if (blank >= 0)
		stableOffset = blank + 2;

	if (stableOffset < state.stableOffset) {
		document->clear();
		state.stableOffset = 0;
		state.stablePos = 0;
	}

	// 纯文本尾部快路径：稳定边界没变、文本只是前缀增长、上一版停在段落中间，且增量与尾段都不含
	// Markdown 控制字符时直接 insertText，省掉每秒几十次 renderFragment + 整段重排（单次可达 80–100ms）。
	// 上一版以空行结尾则必须走 fragment：直接 append 会把新段落拼进上一段（"标题\n\n" 后正文粘在标题块里）。
	const bool continuesParagraph = state.text.size() > state.stableOffset
		&& state.text.at(state.text.size() - 1) != QLatin1Char('\n')
		&& state.text.at(state.text.size() - 1) != QLatin1Char('\r');
	if (extendsPrevious && continuesParagraph && stableOffset == state.stableOffset) {
		const QString delta = markdown.mid(state.text.size());
		const QString tail = markdown.mid(stableOffset);
		if (!delta.isEmpty() && isPlainStreamingText(delta) && isPlainStreamingText(tail)) {
			QTextCursor endCursor(document);
			endCursor.movePosition(QTextCursor::End);
			endCursor.insertText(delta);
			state.text = markdown;
			return;
		}
	}

	// 先移除上一次渲染的尾段，保留已提交的稳定内容。
	QTextCursor tailCursor(document);
	tailCursor.setPosition(qBound(0, state.stablePos, qMax(0, document->characterCount() - 1)));
	tailCursor.movePosition(QTextCursor::End, QTextCursor::KeepAnchor);
	tailCursor.removeSelectedText();

	if (stableOffset > state.stableOffset) {
		const QString chunk = markdown.mid(state.stableOffset, stableOffset - state.stableOffset);
		const QTextDocumentFragment fragment = MarkdownSegmenter::renderFragment(chunk, state.colors);
		QTextCursor insertCursor(document);
		insertCursor.setPosition(qBound(0, state.stablePos, qMax(0, document->characterCount() - 1)));

		// insertFragment 会把 fragment 的首块并入当前块；stable 段从空行后开始，
		// 必须先起新块，否则标题会和上一段/下一段粘成同一块。
		if (insertCursor.position() > 0)
			insertCursor.insertBlock(QTextBlockFormat());
		insertCursor.insertFragment(fragment);
		state.stablePos = insertCursor.position();
		state.stableOffset = stableOffset;
	}

	const QString tail = markdown.mid(stableOffset);
	if (!tail.isEmpty()) {
		const QTextDocumentFragment fragment = MarkdownSegmenter::renderFragment(tail, state.colors);
		QTextCursor endCursor(document);
		endCursor.movePosition(QTextCursor::End);
		if (endCursor.position() > 0)
			endCursor.insertBlock(QTextBlockFormat());
		endCursor.insertFragment(fragment);
	}

	// fragment 插入/替换后块级 margin 可能被重排掉；这里只重压块格式，成本是 O(blocks)。
	MarkdownSegmenter::restyleBlocks(*document, state.colors);

	state.text = markdown;
}

bool QmlBridge::uiProbeEnabled() const
{
	return Debugger::uiProbeEnabled();
}

void QmlBridge::uiProbe(const QString& tag, const QString& detail)
{
	if (!Debugger::uiProbeEnabled())
		return;
	Debugger::log(QStringLiteral("UIProbe"), tag + QLatin1Char(' ') + detail);
}

void QmlBridge::markdownDetach(QObject* quickDocument)
{
	m_markdownDocuments.remove(quickDocument);
}

QVariantList QmlBridge::markdownInlineCodeRects(QObject* quickDocument)
{
	QVariantList rects;
	QQuickTextDocument* quick = qobject_cast<QQuickTextDocument*>(quickDocument);
	if (quick == nullptr)
		return rects;
	QTextDocument* document = quick->textDocument();
	if (document == nullptr)
		return rects;
	QAbstractTextDocumentLayout* layout = document->documentLayout();
	if (layout == nullptr)
		return rects;

	// 没有 inline-code（等宽片段）时不要 documentSize()：那会强制整篇文本重新布局，
	// 而 MarkdownBody 每个流式 tick 都会来取一次 —— 纯正文输出时这里是最贵的一段。
	// 先只扫片段格式（不碰布局）判断有没有 inline code；没有就直接空手返回。
	bool hasInlineCode = false;
	for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
		for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
			if (it.fragment().isValid() && it.fragment().charFormat().fontFixedPitch()) {
				hasInlineCode = true;
				break;
			}
		}
		if (hasInlineCode)
			break;
	}
	if (!hasInlineCode)
		return rects;

	layout->documentSize();   // 强制布局，block/line 坐标才是当前宽度下的真实值

	for (QTextBlock block = document->begin(); block.isValid(); block = block.next()) {
		const QTextLayout* textLayout = block.layout();
		if (textLayout == nullptr || textLayout->lineCount() == 0)
			continue;
		const QRectF blockRect = layout->blockBoundingRect(block);
		for (QTextBlock::iterator it = block.begin(); !it.atEnd(); ++it) {
			const QTextFragment fragment = it.fragment();
			if (!fragment.isValid() || !fragment.charFormat().fontFixedPitch())
				continue;
			QString codeText = fragment.text();
			int lead = 0;
			int trail = codeText.size();
			while (lead < trail && codeText.at(lead).isSpace())
				++lead;
			while (trail > lead && codeText.at(trail - 1).isSpace())
				--trail;
			if (lead >= trail)
				continue;
			const int fragmentStart = fragment.position() - block.position() + lead;
			const int fragmentEnd = fragment.position() - block.position() + trail;
			for (int lineIndex = 0; lineIndex < textLayout->lineCount(); ++lineIndex) {
				const QTextLine line = textLayout->lineAt(lineIndex);
				const int lineStart = line.textStart();
				const int lineEnd = lineStart + line.textLength();
				const int start = qMax(fragmentStart, lineStart);
				const int end = qMin(fragmentEnd, lineEnd);
				if (end <= start)
					continue;
				int cursor = start;
				const qreal left = line.cursorToX(&cursor, QTextLine::Leading);
				cursor = end;
				const qreal right = line.cursorToX(&cursor, QTextLine::Trailing);
				const qreal x = blockRect.left() + qMin(left, right) - 4.0;
				const qreal width = qAbs(right - left) + 8.0;
				QVariantMap rect;
				rect.insert(QStringLiteral("x"), x);
				rect.insert(QStringLiteral("y"), blockRect.top() + line.y() + 1.0);
				rect.insert(QStringLiteral("w"), width);
				rect.insert(QStringLiteral("h"), qMax<qreal>(12.0, line.height() - 2.0));
				rects.append(rect);
			}
		}
	}
	return rects;
}

QVariantList QmlBridge::markdownTableLines(QObject* quickDocument)
{
	QVariantList lines;
	QQuickTextDocument* quick = qobject_cast<QQuickTextDocument*>(quickDocument);
	if (quick == nullptr)
		return lines;
	QTextDocument* document = quick->textDocument();
	if (document == nullptr)
		return lines;
	QAbstractTextDocumentLayout* layout = document->documentLayout();
	if (layout == nullptr)
		return lines;

	// 没有表格时不要 documentSize()：那会强制整篇文本重新布局，而 MarkdownBody 每个
	// 流式 tick 都会来取一次线坐标。先只走 frame 树判断有没有 QTextTable。
	bool hasTable = false;
	std::function<void(QTextFrame*)> findTable = [&](QTextFrame* frame) {
		if (frame == nullptr || hasTable)
			return;
		for (QTextFrame* child : frame->childFrames()) {
			if (dynamic_cast<QTextTable*>(child) != nullptr) {
				hasTable = true;
				return;
			}
			findTable(child);
			if (hasTable)
				return;
		}
	};
	findTable(document->rootFrame());
	if (!hasTable)
		return lines;

	// 强制一次布局，blockBoundingRect/frameBoundingRect 才是当前真实坐标。
	layout->documentSize();

	std::function<void(QTextFrame*)> walk = [&](QTextFrame* frame) {
		if (frame == nullptr)
			return;
		for (QTextFrame* child : frame->childFrames()) {
			if (QTextTable* table = dynamic_cast<QTextTable*>(child)) {
				const QRectF tableRect = layout->frameBoundingRect(table);
				const int rows = table->rows();
				if (!tableRect.isValid() || rows <= 0)
					continue;

				QVector<qreal> rowBottoms;
				rowBottoms.reserve(rows);
				for (int row = 0; row < rows; ++row) {
					qreal bottom = -1.0;
					for (int column = 0; column < table->columns(); ++column) {
						const QTextTableCell cell = table->cellAt(row, column);
						if (!cell.isValid())
							continue;
						const QTextTableCellFormat cellFormat = cell.format().toTableCellFormat();
						const QTextBlock lastBlock = cell.lastCursorPosition().block();
						const QRectF blockRect = layout->blockBoundingRect(lastBlock);
						bottom = qMax(bottom, blockRect.bottom() + cellFormat.bottomPadding());
					}
					if (bottom < 0.0)
						bottom = tableRect.top();
					rowBottoms.append(bottom);
				}
				for (int row = 0; row < rowBottoms.size(); ++row) {
					QVariantMap line;
					line.insert(QStringLiteral("x"), tableRect.left());
					line.insert(QStringLiteral("y"), rowBottoms.at(row));
					line.insert(QStringLiteral("w"), tableRect.width());
					lines.append(line);
				}
			}
			walk(child);
		}
	};
	walk(document->rootFrame());
	return lines;
}

QString QmlBridge::highlightCode(const QString& language, const QString& code) const
{
	return CodeHighlighter::instance().highlight(language, code);
}

void QmlBridge::openModelSettings()
{
	DshApiClient* api = m_runtime ? m_runtime->apiClient() : nullptr;
	if (!api) {
		if (m_runtime && m_runtime->setStatus(qtTrId("server_not_ready_yet")))
			emit statusTextChanged();
		return;
	}

	QUrl url = api->baseUrl();  // 带 launchToken 的地址才能铸出 /api 的认证 cookie；不带则直接 404
	if (url.isEmpty())
		url = QUrl(QStringLiteral("http://127.0.0.1:3080/"));

	const QString token = api->launchToken();
	if (!token.isEmpty()) {
		QUrlQuery query;
		query.addQueryItem(QStringLiteral("token"), token);
		url.setQuery(query);
	}

	qInfo().noquote() << "[Shell] openModelSettings ->" << url.toString(QUrl::RemoveQuery)
		<< "(token present:" << !token.isEmpty() << ")";
	QDesktopServices::openUrl(url);
}
