#pragma once

// QmlBridge —— QML 唯一的门（QML 单例名 `Hub`）。
// 分层规矩：common/** 放领域与纯逻辑（不 import QML 概念，可脱离引擎单测）；qmlbridge/** 只做接线
// （属性/信号、Q_INVOKABLE 转发、QAbstractListModel 角色名映射），不放算法。
// 本类只做三件事：把核心层（core/ClientRuntime、core/ServerManager）与业务层的对象/信号接到 QML 可用的形态；
// 持有"当前会话 id"这类纯界面状态并在变化时发对应信号；把 QML 的动作转成一次调用（Hub.xxx → 某个对象的方法）。
// 不许出现：网络/RPC 细节、服务端生命周期、发送策略/自愈状态机/模型目录判断、主题切换流程与落盘、
// 会自己改数据模型的业务分支 —— 它们分别在 core/ClientRuntime、common/session/ChatController 等层。
// 依赖方向单向：qmlbridge → core / common/session / common/appearance → common/util / network。

#include "common/agent/dsh/DshPromptClient.h"
#include "common/agent/dsh/pluginmarket/PluginMarketController.h"
#include "common/agent/dsh/CommandController.h"
#include "common/session/SessionListModel.h"
#include "common/settings/SettingsController.h"
#include "common/settings/MasterBackendSwitcher.h"
#include "common/agent/dsh/ScheduleController.h"
#include "common/agent/dsh/SkillCatalog.h"
#include "qmlbridge/BridgeControllers.h"
#include "qmlbridge/ExtensionsBridge.h"
#include "qmlbridge/SessionFooterBridge.h"
#include "ExtensionSystem/ExtensionManagerPage.h"

#include <QObject>
#include <QHash>
#include <QString>
#include <QVariantMap>

class ChatController;
class ClientRuntime;
class DshApiClient;
class QTimer;
class ThemeController;
class ToolsFilter;

// Q_PROPERTY 里用的是 ToolsFilter*，这里只前置声明（完整定义在 common/agent/ToolsFilter.h）。
// 指针元类型指向未定义类型时必须显式声明成 opaque pointer，否则 moc 的 static_assert 编不过。
Q_DECLARE_OPAQUE_POINTER(ToolsFilter*)

class QmlBridge : public QObject
{
	Q_OBJECT
	Q_PROPERTY(SessionsBridge* sessions READ sessions CONSTANT)
	Q_PROPERTY(SettingsBridge* settings READ settings CONSTANT)  // 设置页数据面（模型 / API key）：QML 走 Hub.settings.*
	Q_PROPERTY(PluginMarketBridge* plugins READ plugins CONSTANT)  // 插件市场数据面：QML 走 Hub.plugins.*
	Q_PROPERTY(ExtensionsBridge* extensions READ extensions CONSTANT)  // 扩展管理数据面：QML 走 Hub.extensions.*
	Q_PROPERTY(CommandBridge* commands READ commands CONSTANT)  // 斜杠命令（发现/过滤/执行）：QML 走 Hub.commands.*
	Q_PROPERTY(SessionFooterBridge* sessionFooter READ sessionFooter CONSTANT)  // 会话栏扩展停靠位：溢出计算与入口调用
	Q_PROPERTY(bool questionActive READ questionActive NOTIFY interactionChanged)
	Q_PROPERTY(QVariantList questions READ questions NOTIFY interactionChanged)
	Q_PROPERTY(QVariantList answerSelections READ answerSelections NOTIFY answerSelectionsChanged)
	Q_PROPERTY(bool approvalActive READ approvalActive NOTIFY interactionChanged)
	Q_PROPERTY(QString approvalToolName READ approvalToolName NOTIFY interactionChanged)
	Q_PROPERTY(QString approvalReason READ approvalReason NOTIFY interactionChanged)
	Q_PROPERTY(bool olderAvailable READ olderAvailable NOTIFY olderChanged)
	Q_PROPERTY(bool loadingOlder READ loadingOlder NOTIFY olderChanged)
	Q_PROPERTY(QAbstractItemModel* messages READ messages CONSTANT)

	// 轨迹视图的记录表：QML 走 Hub.trace（模型本体在 common/session/TraceModel）
	Q_PROPERTY(QAbstractItemModel* trace READ trace CONSTANT)

	// 轨迹顶部概览。单独开一条属性而不是让 QML 写 Hub.trace.summary：
	// 属性的静态类型是 QAbstractItemModel*，QML 在编译期查不到 TraceModel 的自定义属性，
	// 只有走这里才是类型安全的。
	Q_PROPERTY(QVariantMap traceSummary READ traceSummary NOTIFY traceSummaryChanged)
	Q_PROPERTY(int messageCount READ messageCount NOTIFY messageCountChanged)
	Q_PROPERTY(bool streaming READ streaming NOTIFY streamingChanged)

	// 本轮实时耗时（流式期间每秒刷新）
	Q_PROPERTY(QString turnElapsedText READ turnElapsedText NOTIFY turnElapsedChanged)

	// 已发出中止、正在等回合收尾（输入区的停止键据此显示"停止中"）
	Q_PROPERTY(bool cancelling READ cancelling NOTIFY cancellingChanged)
	Q_PROPERTY(bool lastTurnEmpty READ lastTurnEmpty NOTIFY lastTurnEmptyChanged)
	Q_PROPERTY(QString currentSessionId READ currentSessionId NOTIFY currentSessionChanged)
	Q_PROPERTY(QString currentSessionTitle READ currentSessionTitle NOTIFY currentSessionChanged)

	// 当前会话所属工作区的显示名（"未分组" = 空串）。顶栏面包屑/输入框上下文带用；
	// 工作区目录由 SessionCatalog 持有，工作区重命名后下一次 currentSessionChanged 刷新。
	Q_PROPERTY(QString currentWorkspaceTitle READ currentWorkspaceTitle NOTIFY currentSessionChanged)
	Q_PROPERTY(QString currentWorkspaceId READ currentWorkspaceId NOTIFY currentSessionChanged)

	// 当前工作区根目录（文件浏览面板用；空 = 未分组/未知）
	Q_PROPERTY(QString currentWorkspacePath READ currentWorkspacePath NOTIFY currentSessionChanged)
	Q_PROPERTY(bool initializing READ initializing NOTIFY initializingChanged)

	// Master 后端切换中：Shell 用和启动时同一套遮罩盖住消息区，切换完成再撤。
	Q_PROPERTY(bool masterSwitching READ masterSwitching NOTIFY masterSwitchingChanged)

	// 已选中会话、首帧历史还没到：加载期间 QML 不显示任何空状态占位。
	Q_PROPERTY(bool sessionLoading READ sessionLoading NOTIFY sessionLoadingChanged)
	Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
	Q_PROPERTY(QString serverState READ serverState NOTIFY serverStateChanged)
	Q_PROPERTY(QString statsLine READ statsLine NOTIFY statsLineChanged)
	Q_PROPERTY(QVariantList modelGroups READ modelGroups NOTIFY modelCatalogChanged)
	Q_PROPERTY(QVariantList reasoningLevels READ reasoningLevels NOTIFY modelCatalogChanged)
	Q_PROPERTY(QString currentModelName READ currentModelName NOTIFY modelCatalogChanged)
	Q_PROPERTY(QString currentLevelName READ currentLevelName NOTIFY modelCatalogChanged)
	Q_PROPERTY(bool useGenericLevels READ useGenericLevels NOTIFY modelCatalogChanged)
	Q_PROPERTY(bool hasModels READ hasModels NOTIFY modelCatalogChanged)
	Q_PROPERTY(bool modelCatalogMissing READ modelCatalogMissing NOTIFY modelCatalogChanged)

	// 主题切换的过渡卡片（原版 #themeSwitchBody：360×200 + spinner + theme_switching）
	Q_PROPERTY(bool themeSwitching READ themeSwitching NOTIFY themeSwitchingChanged)

	// 工具过滤器：模型（common/agent/ToolsFilter）+ 面板开关。QML 用 Hub.toolsFilter.* 取数据、
	// 用 Hub.toolsFilterOpen 决定面板是否装载；面板里的关闭走 closeToolsFilter。
	Q_PROPERTY(ToolsFilterBridge* toolsFilter READ toolsFilter CONSTANT)
	Q_PROPERTY(bool toolsFilterOpen READ toolsFilterOpen NOTIFY toolsFilterOpenChanged)

	// ULinCore Agent 过滤器：Intent 管理器（当前会话可见性）。
	Q_PROPERTY(QVariantList intentCatalog READ intentCatalog NOTIFY intentCatalogChanged)
	Q_PROPERTY(bool intentCatalogBusy READ intentCatalogBusy NOTIFY intentCatalogChanged)
	Q_PROPERTY(int intentVisibleCount READ intentVisibleCount NOTIFY intentCatalogChanged)

	// Agent 过滤器里的“技能管理”页：官方 skills/list 的投影（只读目录 + 打开指令文件）。
	Q_PROPERTY(QVariantList skills READ skills NOTIFY skillsChanged)
	Q_PROPERTY(bool skillsBusy READ skillsBusy NOTIFY skillsChanged)
	Q_PROPERTY(QString skillsStatus READ skillsStatus NOTIFY skillsChanged)

	// 当前会话的权限状态；具体预设字符串仍是 C++ 内部数据，QML 只读 UI 语义。
	Q_PROPERTY(QString permissionLabel READ permissionLabel NOTIFY permissionPresetChanged)
	Q_PROPERTY(bool permissionIsFull READ permissionIsFull NOTIFY permissionPresetChanged)
	Q_PROPERTY(QVariantList permissionOptions READ permissionOptions CONSTANT)

	// 面板栏（面板坞）开合：纯界面状态，QML 用它决定面板是否装载 / 压窄多少；
	// 顶栏那颗 ◫ 走 togglePanelBar，面板自己的 ✕ 走 closePanelBar。
	Q_PROPERTY(bool panelBarOpen READ panelBarOpen NOTIFY panelBarOpenChanged)
	Q_PROPERTY(QVariantList peerTabs READ peerTabs NOTIFY peerTabsChanged)
	Q_PROPERTY(QVariantList subagentRows READ subagentRows NOTIFY peerTabsChanged)
	Q_PROPERTY(QString peerRootId READ peerRootId NOTIFY peerTabsChanged)
	Q_PROPERTY(QString peerRootTitle READ peerRootTitle NOTIFY peerTabsChanged)
	Q_PROPERTY(int subagentCount READ subagentCount NOTIFY peerTabsChanged)
	Q_PROPERTY(bool subagentRunning READ subagentRunning NOTIFY peerTabsChanged)
	Q_PROPERTY(QVariantList jobs READ jobs NOTIFY jobsChanged)
	Q_PROPERTY(QVariantList jobRows READ jobRows NOTIFY jobsChanged)
	Q_PROPERTY(int jobCount READ jobCount NOTIFY jobsChanged)
	Q_PROPERTY(bool jobRunning READ jobRunning NOTIFY jobsChanged)

	// 会话任务清单（todo 投影）：输入框上方的任务卡片
	Q_PROPERTY(QVariantList todos READ todos NOTIFY todosChanged)
	Q_PROPERTY(QVariantMap todoSummary READ todoSummary NOTIFY todosChanged)

	// 会话目标（goal 投影）：输入框上方的目标条
	Q_PROPERTY(QVariantMap goal READ goal NOTIFY goalChanged)
	Q_PROPERTY(QString goalPhaseText READ goalPhaseText NOTIFY goalChanged)

	// 自动化任务（DSH Schedule）：整壳页的数据面；删除走 schedule/delete，打开原会话走 selectSession。
	Q_PROPERTY(QVariantList scheduleTasks READ scheduleTasks NOTIFY scheduleChanged)
	Q_PROPERTY(bool scheduleBusy READ scheduleBusy NOTIFY scheduleChanged)
	Q_PROPERTY(QString scheduleStatus READ scheduleStatus NOTIFY scheduleChanged)
	Q_PROPERTY(bool scheduleOpen READ scheduleOpen NOTIFY scheduleOpenChanged)

public:
	static QmlBridge& instance();  // 程序级唯一实例；刻意不析构 —— QML 单例注册要求它活过引擎
	void init();  // 启动期调用（QML 装载之前）：建核心对象、接线、拉起内置服务端

	SessionsBridge* sessions() const { return m_sessionsBridge; }
	SettingsBridge* settings() const { return m_settingsBridge; }
	PluginMarketBridge* plugins() const { return m_pluginsBridge; }
	ExtensionsBridge* extensions() const { return m_extensionsBridge; }
	CommandBridge* commands() const { return m_commandsBridge; }
	SessionFooterBridge* sessionFooter() const { return m_sessionFooter; }

	bool questionActive() const;
	QVariantList questions() const;
	QVariantList answerSelections() const;
	bool approvalActive() const;
	QString approvalToolName() const;
	QString approvalReason() const;
	Q_INVOKABLE void submitAnswers(const QVariantList& answers);
	Q_INVOKABLE void toggleAnswerOption(int questionIndex, const QString& label);
	Q_INVOKABLE bool answerOptionSelected(int questionIndex, const QString& label) const;
	Q_INVOKABLE void setAnswerCustom(int questionIndex, const QString& text);
	Q_INVOKABLE void submitAnswerSelections();
	Q_INVOKABLE void respondApproval(bool allow);
	bool olderAvailable() const;
	bool loadingOlder() const;
	Q_INVOKABLE void loadOlder();

	// 轨迹视图：用户往回翻时暂停记录表追加（恢复时补一次重建）
	Q_INVOKABLE void setTracePaused(bool paused);
	Q_INVOKABLE void setTraceDeferred(bool deferred);
	QAbstractItemModel* messages() const;
	QAbstractItemModel* trace() const;
	QVariantMap traceSummary() const;
	int messageCount() const;
	bool streaming() const;
	QString turnElapsedText() const;
	bool cancelling() const;
	bool lastTurnEmpty() const;
	QString statsLine() const;
	QVariantList modelGroups() const;
	QVariantList reasoningLevels() const;
	QString currentModelName() const;
	QString currentLevelName() const;
	bool useGenericLevels() const;
	bool hasModels() const;
	bool modelCatalogMissing() const;
	Q_INVOKABLE void selectModel(const QString& provider, const QString& model);
	Q_INVOKABLE void selectLevel(const QString& levelId);
	Q_INVOKABLE void refreshModelCatalog();

	QString currentSessionId() const { return m_currentSessionId; }
	QString currentSessionTitle() const;
	QString currentWorkspaceTitle() const;
	QString currentWorkspaceId() const;
	QString currentWorkspacePath() const;
	Q_INVOKABLE void selectSession(const QString& sessionId);

	// Master 切换入口：先亮遮罩/清空前台，再把真正的后端切换推迟到下一拍事件循环。
	Q_INVOKABLE void beginMasterSwitch(const QString& backendId);
	Q_INVOKABLE void refreshSessions();

	// 已归档会话列表（id/title/updatedAt/workspaceId），供会话栏“已归档会话”面板。
	Q_INVOKABLE QVariantList archivedSessions() const;
	Q_INVOKABLE void unarchiveArchivedSession(const QString& sessionId);
	Q_INVOKABLE void deleteArchivedSession(const QString& sessionId);

	// 轻量：只刷 running（子代理页签/列表的"运行中"）。顶栏在打开「子智能体」下拉前调它，
	// 保证看到的是当下的状态，而不是启动时那份 session.list 快照。
	Q_INVOKABLE void refreshSessionStates();

	// 权限预设：读当前会话的 projection；切换通过命令 /permission <preset> 走引擎的官方写路径。
	Q_INVOKABLE void refreshPermissionPreset();
	Q_INVOKABLE void setPermissionPreset(const QString& preset);
	Q_INVOKABLE bool permissionOptionActive(const QString& preset) const;
	Q_INVOKABLE bool permissionOptionIsFull(const QString& preset) const;
	Q_INVOKABLE void setFullAccessPermission();
	QString permissionPreset() const { return m_permissionPreset; }
	QString permissionLabel() const;
	bool permissionIsFull() const;
	QVariantList permissionOptions() const;
	Q_INVOKABLE void createSession(const QString& workspaceId = QString());
	Q_INVOKABLE void createWorkspace();               // 选目录在桥里（QFileDialog 是控件层的活），RPC 在 runtime
	Q_INVOKABLE void deleteSession(const QString& sessionId);
	Q_INVOKABLE void deleteWorkspace(const QString& workspaceId);

	// 清空会话（会话栏那颗 danger 按钮）：业务全在 core，这里只转调
	Q_INVOKABLE void clearAllSessions();

	Q_PROPERTY(QVariantList pendingAttachments READ pendingAttachments NOTIFY pendingAttachmentsChanged)

	// 任一附件字节到位就 +1：QML 把它放进 Image.source 的表达式里触发重取
	Q_PROPERTY(int attachmentRevision READ attachmentRevision NOTIFY attachmentRevisionChanged)
	QVariantList pendingAttachments() const;
	int attachmentRevision() const { return m_attachmentRevision; }

	Q_INVOKABLE void addAttachments(const QVariantList& urls);

	// 截图：抓取当前窗口指定逻辑矩形，存成 PNG 并作为图片附件加入输入区。
	Q_INVOKABLE void captureScreenArea(int x, int y, int width, int height);

	// 原生文件对话框（避免依赖 QtQuick.Dialogs 部署）
	Q_INVOKABLE void chooseImageFiles();

	// 面板栏浏览器右键「询问 Agent」：把 {url,title,selector,selectedText,text,html,pageText}
	// 推给 ulin-kit 插件（POST /api/ulin-kit/browser-context），并在输入框生成一张卡片。
	Q_INVOKABLE void askBrowserContext(const QVariantMap& context);

	// 消息区右键「引用文本」：选中文字直接进入输入框引用卡，发送时由 ChatController 拼 Markdown。
	Q_INVOKABLE void quoteMessageText(const QString& text);
	Q_INVOKABLE void removeAttachment(int index);
	Q_INVOKABLE QString attachmentSource(const QString& attachmentId);

	Q_INVOKABLE void sendPrompt(const QString& text);
	Q_INVOKABLE void cancelPrompt();

	bool initializing() const;
	bool masterSwitching() const { return m_masterSwitcher && m_masterSwitcher->switching(); }
	bool sessionLoading() const;
	QString statusText() const;
	QString serverState() const;

	Q_INVOKABLE void toggleTheme();
	bool themeSwitching() const;
	ToolsFilterBridge* toolsFilter() const { return m_toolsFilterBridge; }
	bool toolsFilterOpen() const { return m_toolsFilterOpen; }
	QVariantList intentCatalog() const { return m_intentCatalog; }
	bool intentCatalogBusy() const { return m_intentCatalogBusy; }
	int intentVisibleCount() const;
	QVariantList skills() const { return m_skillCatalog ? m_skillCatalog->skills() : QVariantList(); }
	QVariantList scheduleTasks() const { return m_schedule ? m_schedule->tasks() : QVariantList(); }
	bool scheduleBusy() const { return m_schedule && m_schedule->busy(); }
	QString scheduleStatus() const { return m_schedule ? m_schedule->status() : QString(); }
	bool scheduleOpen() const { return m_scheduleOpen; }
	bool skillsBusy() const { return m_skillCatalog && m_skillCatalog->busy(); }
	QString skillsStatus() const { return m_skillCatalog ? m_skillCatalog->status() : QString(); }
	bool panelBarOpen() const { return m_panelBarOpen; }
	QVariantList peerTabs() const;
	QVariantList subagentRows() const;

	// 页签组根：当前会话的父会话（父目录已知时），否则当前会话自己。
	// 它是 m_peerRootId 的读法，不是遍历全量 subagentCatalog —— 页签行只属于这一个组。
	QString peerRootId() const { return m_peerRootId; }
	QString peerRootTitle() const;
	int subagentCount() const;
	bool subagentRunning() const;
	QVariantList jobs() const;
	QVariantList jobRows() const;
	int jobCount() const;
	bool jobRunning() const;
	QVariantList todos() const;
	QVariantMap todoSummary() const;
	QVariantMap goal() const;
	QString goalPhaseText() const;
	Q_INVOKABLE void actOnGoal(const QString& action, const QString& objective = QString());

	// 自动化任务（自动化任务页）：catalog 列出全部任务，delete 删除，open 到原会话。
	Q_INVOKABLE void openSchedulePage();
	Q_INVOKABLE void closeSchedulePage();
	Q_INVOKABLE void refreshSchedules();
	Q_INVOKABLE void deleteSchedule(const QString& id, const QString& sessionId);
	Q_INVOKABLE void openScheduleSession(const QString& sessionId);

	// 「新建任务」：打开一个新会话，由 Agent 用 schedule_create 建任务（服务端没有直接创建 RPC）。
	Q_INVOKABLE void createScheduleSession();

	// 顶栏 ☰：开着就收起，否则打开并拉一次该会话的工具目录
	Q_INVOKABLE void openToolsFilter();
	Q_INVOKABLE void closeToolsFilter();
	Q_INVOKABLE void refreshIntentCatalog();
	Q_INVOKABLE void setIntentVisible(const QString& name, bool visible);
	Q_INVOKABLE void refreshSkills(const QString& sessionId = QString());

	// 应用内查看 SKILL.md：读文本给 QML 详情页，不再交给系统 .md 关联。
	Q_INVOKABLE QString readSkillText(const QString& path) const;
	Q_INVOKABLE void openSkillPath(const QString& path);

	// 面板栏：顶栏当开关用（toggle），面板自己的 ✕ 直接 close
	Q_INVOKABLE void togglePanelBar();
	Q_INVOKABLE void openPanelBar();
	Q_INVOKABLE void closePanelBar();

	// 当前是 app 内设置窗口（Settings(m_api)）；QML 侧等 M6 再做等价页面，这条通路先解决"配不了模型"
	Q_INVOKABLE void openModelSettings();

	// Markdown 展示：C++ 侧用 QTextDocument/md4c 解析成单文档，QML 的 MarkdownBody
	// 只负责把 TextEdit.textDocument 交过来（跨段落/表格的选择因此成立）。
	// 增量流式：稳定段落用 fragment 追加，只有末尾未闭合段落在变，避免每个 token 重排整篇。
	Q_INVOKABLE void markdownAttach(QObject* quickDocument, const QVariantMap& colors);
	Q_INVOKABLE void markdownUpdate(QObject* quickDocument, const QString& markdown);
	Q_INVOKABLE void markdownDetach(QObject* quickDocument);

	// QML 的 QTextDocument 不画 cell border；表格横向分隔线由 QML Canvas 覆盖层绘制。
	// 返回 [{ x, y, w }]（文档坐标）。
	Q_INVOKABLE QVariantList markdownTableLines(QObject* quickDocument);

	// QTextDocument 不支持 inline-code 的圆角/内边距；这里返回每个 inline-code 片段的文档矩形，
	// 由 MarkdownBody 在其背后画圆角底色（正文本身仍由 TextEdit 选中/换行）。
	Q_INVOKABLE QVariantList markdownInlineCodeRects(QObject* quickDocument);

	// CodeBlock 在主题切换后重新取一次高亮 HTML：消息模型里的 html 是装载时烘死的旧色，
	// 这里按当前主题现算（CodeHighlighter 内部有语言+代码+亮暗的缓存）。
	Q_INVOKABLE QString highlightCode(const QString& language, const QString& code) const;

	// UI 侧诊断探针：ULINHUB_UI_PROBE=1 时把帧级滚动/贴底状态写进 logs/general/info.log。
	Q_INVOKABLE bool uiProbeEnabled() const;
	Q_INVOKABLE void uiProbe(const QString& tag, const QString& detail);

signals:
	void currentSessionChanged();
	void initializingChanged();
	void masterSwitchingChanged();
	void masterSwitchFinished(const QString& name);

	// 后端切换完成后请求重新打开当前 Agent 的设置入口；
	// QML 侧转成 sessionBar.openSettingsRequested，扩展接管时由新扩展接手。
	void agentSettingsRequested();

	// 切换刚开始、设置页即将 closePage 之前发出；QML 侧据此关闭动画。
	void agentSwitchStarting();
	void sessionLoadingChanged();
	void statusTextChanged();
	void serverStateChanged();
	void messageCountChanged();
	void traceSummaryChanged();
	void streamingChanged();
	void turnElapsedChanged();
	void cancellingChanged();
	void lastTurnEmptyChanged();
	void statsLineChanged();
	void modelCatalogChanged();
	void themeSwitchingChanged();
	void toolsFilterOpenChanged();
	void intentCatalogChanged();
	void skillsChanged();

	// 当前会话的权限预设变化（read-only / workspace-write / danger-full-access）
	void permissionPresetChanged();

	// 面板栏开合（顶栏 ◫ / 面板 ✕）
	void panelBarOpenChanged();

	// 子代理页签（当前页签组、子代理目录、根标题）变化
	void peerTabsChanged();

	// 后台任务名册变化（整表替换）
	void jobsChanged();
	void todosChanged();
	void goalChanged();
	void scheduleChanged();
	void scheduleOpenChanged();
	void interactionChanged();
	void answerSelectionsChanged();
	void olderChanged();
void pendingAttachmentsChanged();
void attachmentRevisionChanged();
	void olderPrepended();
	void archivedSessionsChanged();
	void sessionCreateFailed(const QString& message);  // 新建会话失败（QML 用 Toast 显示：statusText 只在初始化遮罩里可见）

	// 操作失败/被拒（删工作区、建工作区...）：以前这里是一条空连接，所有错误都被丢掉了 ——
	// 用户看到的就是"点了没反应"。现在转发到 QML，由会话栏弹 Toast。
	void operationFailed(const QString& message);

private:
	void syncPromptTakeover(bool dsh);
	explicit QmlBridge(QObject* parent = nullptr);
	QmlBridge(const QmlBridge&) = delete;
	QmlBridge& operator=(const QmlBridge&) = delete;

	// 接线：把 core 与业务层的信号接到本类/QML 面（init 里调用；只做 connect，不做业务）
	void wireRuntime();
	void wireChat();
	void clearConversationView();

	// 当前会话 → 页签组根（父目录后到时把组从"子代理自己"纠正回真正的父会话）。
	// 只改 m_peerRootId，不发信号（调用方照旧 emit peerTabsChanged，避免同一次刷新发两遍）。
	void refreshPeerRoot();

	ClientRuntime* m_runtime = nullptr;
	int m_attachmentRevision = 0;
	ChatController* m_chat = nullptr;

	// 子代理活动 → 轻量重拉 running 的去抖计时器（wireChat 里起、refreshSessionStates 里用）
	QTimer* m_peerStateTimer = nullptr;	ThemeController* m_theme = nullptr;

	// 增量流式渲染状态：每个 MarkdownBody 的 TextEdit 文档一份。
	struct MarkdownDocumentState
	{
		QString text;
		QVariantMap colors;
		int stableOffset = 0;   // 已提交稳定段的 markdown 字符位置
		int stablePos = 0;      // 已提交内容在 QTextDocument 里的游标位置
	};
	QHash<QObject*, MarkdownDocumentState> m_markdownDocuments;

	ToolsFilter* m_toolsFilter = nullptr;
	ToolsFilterBridge* m_toolsFilterBridge = nullptr;
	SessionListModel* m_sessions = nullptr;
	SessionsBridge* m_sessionsBridge = nullptr;
	SettingsController* m_settings = nullptr;
	SettingsBridge* m_settingsBridge = nullptr;
	PluginMarketController* m_plugins = nullptr;
	PluginMarketBridge* m_pluginsBridge = nullptr;
	ExtensionManagerPage* m_extensions = nullptr;
	ExtensionsBridge* m_extensionsBridge = nullptr;
	CommandController* m_commands = nullptr;
	DshPromptClient* m_dshPromptClient = nullptr;
	bool m_dshPromptTaken = false;
	CommandBridge* m_commandsBridge = nullptr;
	SessionFooterBridge* m_sessionFooter = nullptr;
	QString m_currentSessionId;   // 纯界面状态：当前会话（消息区/跟随流都按它走）
	QString m_permissionPreset;   // 当前会话权限预设；空 = 还没读到投影
	MasterBackendSwitcher* m_masterSwitcher = nullptr;
	ScheduleController* m_schedule = nullptr;
	SkillCatalog* m_skillCatalog = nullptr;

	// 页签组的"主会话"（纯界面状态）：当前会话是某会话的子代理时，它指向父会话；否则就是当前会话。
	// 顶栏把父标题画成第一颗页签；**只有当前会话是子代理时**才画第二颗（当前子代理），
	// 这样"父 ↔ 子"可来回切；父会话本身只显示一颗标题。
	QString m_peerRootId;
	bool m_toolsFilterOpen = false;   // 纯界面状态：Agent 过滤器面板是否打开
	QVariantList m_intentCatalog;
	bool m_intentCatalogBusy = false;
	bool m_panelBarOpen = false;  // 纯界面状态：面板栏是否展开（不落盘，暂不跨会话记忆）

	// 自动化任务页：目录快照 + 页面开合（纯界面状态）
	bool m_scheduleOpen = false;
	bool m_pendingScheduleSessionSelect = false;   // 「新建任务」创建成功后切到新会话
};
