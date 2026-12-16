#pragma once

// 分层：本文件在 common/settings/ —— **领域层**（设置页的数据面与视图状态机：
// provider/凭据/模型写回、Agent 预设、服务端地址、外观项的装配与反馈文案都在这里），
// 与它读写的 ClientSettings / SettingsStore 同层（解析与派生引用仍在 common/agent/ModelSelectionService）。
// 它不 import 任何 QML 概念，可以脱离 QML 引擎单测。QML 面（`Hub.settings` 属性、类型注册）在
// qmlbridge/QmlBridge.* 与 src/core/main.cpp，那边只接线、不放算法。
// 设置页数据面（M6 前置）：把 ModelSelectionService 的既有能力接到 QML。
// 这一页要解决的就是"发消息没有任何输出（MISSING_CREDENTIAL）"：模型与 API key 都由 harness 的
// **凭据服务**持有，客户端不自己存 key（见 ModelSelectionService.h 的注释）。所以流程是：
//  1) fetchView -> 可配置的 provider 清单 + settings 命名空间（settingsNs/settingsPath）
//  2) describeCredential -> 每个 provider 的 key 引用（profile 声明优先，否则按 provider 派生，
//  如 deepseek-official -> DEEPSEEK_API_KEY）配没配、可不可写、来源
//  3) saveCredential -> 写 key（credentials/set）
//  4) discoverModels -> 用刚填的 key 拉候选模型
//  5) addModel -> 把选中的模型写进该命名空间的 models 数组（settings/mutate）
// 逻辑一行没重写：解析、派生引用、读-改-写 models 数组全在既有 ModelSelectionService 里。
// 本类只负责"持有视图状态 + 暴露给 QML + 把回调翻成信号"。

#include "common/agent/ModelSelectionService.h"
#include "VirtualClass/VirtualHostServices.h"

#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

class DshApiClient;
class MasterCoreHub;
class QTimer;

namespace UlinCore { class UlinCoreSettings; }

class SettingsController : public QObject, public VirtualSettingsHost
{
	Q_OBJECT
		Q_INTERFACES(VirtualSettingsHost)
		Q_PROPERTY(bool open READ isOpen NOTIFY openChanged)
		Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
		Q_PROPERTY(bool writable READ writable NOTIFY viewChanged)
		Q_PROPERTY(QString status READ status NOTIFY statusChanged)
		Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
		Q_PROPERTY(QVariantList providers READ providers NOTIFY viewChanged)
		Q_PROPERTY(QVariantList models READ models NOTIFY viewChanged)

		// 目录读取失败的提供方（原版 modelListStatus 会把它们逐个列出来）
		Q_PROPERTY(QVariantList failures READ failures NOTIFY viewChanged)
		Q_PROPERTY(int groupCount READ groupCount NOTIFY viewChanged)

		// 列表级瞬时提示（原版 modelListNotice，4 秒后自隐）
		Q_PROPERTY(QString notice READ notice NOTIFY noticeChanged)

		// 表单反馈行
		Q_PROPERTY(QString formFeedback READ formFeedback NOTIFY formFeedbackChanged)
		Q_PROPERTY(QVariantList candidates READ candidates NOTIFY candidatesChanged)

		// 导航页下标：通用 0=模型 1=Agent 预设 2=服务端 3=外观；
		// ulincore 0=提供商 1=模型 2=运行时 3=数据 4=Agent 5=外观 6=服务
		Q_PROPERTY(int page READ page NOTIFY pageChanged)

		// Agent 预设
		Q_PROPERTY(QVariantList agentPresets READ agentPresets NOTIFY presetsChanged)
		Q_PROPERTY(QString defaultPresetName READ defaultPresetName NOTIFY presetsChanged)
		Q_PROPERTY(QString presetFeedback READ presetFeedback NOTIFY presetsChanged)

		// Agent Master：当前主内核（内置 DSH 与 ULin Core，其余由扩展注册后追加）
		Q_PROPERTY(QString masterBackend READ masterBackend NOTIFY masterBackendChanged)

	// true 仅覆盖 selectMasterBackend() 里 closePage() 的瞬间；QML 设置页据此跳过收回动画。
	Q_PROPERTY(bool switchingBackend READ switchingBackend NOTIFY switchingBackendChanged)
		Q_PROPERTY(QString masterBackendName READ masterBackendName NOTIFY masterBackendChanged)
		Q_PROPERTY(QVariantList masterBackends READ masterBackends NOTIFY masterBackendChanged)

		// 自研内核设置页（data/ulincore/settings.json）：模型、Key、系统提示词、工具线程等
		Q_PROPERTY(QObject* ulincore READ ulincore CONSTANT)

		// 服务端地址
		Q_PROPERTY(QString serverUrl READ serverUrl NOTIFY serverUrlChanged)

		// 外观
		// 该属性**不能**是 CONSTANT。openPage 是先 emit openChanged（QML 的 Loader 是
		// 同步装载，ComboBox 当场绑定 languages）再 refresh → loadAppearance 填数据；
		// 标成 CONSTANT 就等于"绑定时为空、之后永远不再读"，语言下拉会一直空白（无任何报错）。
		Q_PROPERTY(QVariantList languages READ languages NOTIFY languageChanged)
		Q_PROPERTY(QString languageCode READ languageCode NOTIFY languageChanged)
		Q_PROPERTY(int languageIndex READ languageIndex NOTIFY languageChanged)
		Q_PROPERTY(QString appearanceFeedback READ appearanceFeedback NOTIFY languageChanged)

		// DeepSeek 官方账号：getState/getProfile/getBalance，登录跳系统浏览器
		Q_PROPERTY(QVariantMap account READ account NOTIFY accountChanged)
		Q_PROPERTY(bool accountOpen READ accountOpen NOTIFY accountOpenChanged)
		Q_PROPERTY(bool accountLoginHint READ accountLoginHint NOTIFY accountLoginHintChanged)

public:
	explicit SettingsController(MasterCoreHub* hub, DshApiClient* api, QObject* parent = nullptr);

	bool isOpen() const { return m_open; }
	bool busy() const { return m_busy; }
	bool writable() const { return m_view.settingsWritable; }
	QString status() const { return m_status; }
	QString statusText() const;
	QVariantList providers() const { return m_providers; }
	QVariantList models() const { return m_models; }
	QVariantList failures() const { return m_failures; }
	int groupCount() const { return m_groupCount; }
	QString notice() const { return m_notice; }
	QVariantList candidates() const { return m_candidates; }
	int page() const { return m_page; }
	QVariantList agentPresets() const { return m_agentPresets; }
	QString defaultPresetName() const { return m_defaultPresetName; }
	QString presetFeedback() const { return m_presetFeedback; }
	QString masterBackend() const { return m_masterBackend; }
	bool switchingBackend() const { return m_switchingBackend; }
	QString masterBackendName() const;
	QVariantList masterBackends() const;
	QObject* ulincore() const;
	QString serverUrl() const { return m_serverUrl; }
	QVariantList languages() const { return m_languages; }
	QString languageCode() const { return m_languageCode; }
	int languageIndex() const;
	QString appearanceFeedback() const { return m_appearanceFeedback; }
	QVariantMap account() const { return m_account; }
	bool accountOpen() const { return m_accountOpen; }
	bool accountLoginHint() const { return m_accountLoginHint; }
	QString formFeedback() const { return m_formFeedback; }

	void openPage();
	void closePage();
	void setPage(int page);
	// 服务端就绪态由 QmlBridge 同步：statusText 的「未连接」分支需要它，领域层不反向依赖 core。
	void setServerState(const QString& state);

	// 重新拉 provider 清单与凭据状态
	void refresh();

	// 保存 API key（credentials/set）；provider 为路由 id
	void saveApiKey(const QString& provider, const QString& apiKey);

	// 用当前 key（可空 = 用服务端已存/环境里的）拉候选模型
	void discover(const QString& provider, const QString& apiKey);

	// 把候选模型加进该 provider 的 models 列表
	void addModel(const QString& provider, const QString& modelId, const QString& displayName);

	// DSH 自定义提供商：写 llm-pi-ai 的 providers.<route>，并可选保存 API key。
	void createCustomProvider(const QString& route, const QString& displayName,
		const QString& baseUrl, const QString& api, const QString& modelId,
		const QString& modelName, const QString& apiKey);

	// 原版"新增模型"表单的一次提交（校验 → 可选写凭据 → 整份写回模型），文案用原版 qtTrId
	void submitModelForm(const QString& provider, const QString& modelId, const QString& displayName, const QString& contextWindow, const QString& maxTokens, const QString& efforts, const QString& apiKey);

	// 原版 routeHint：写回地址 + 覆盖范围提醒 + 只读提醒（ModelListPanel::routeHint）
	QString routeHint(const QString& provider) const;

	// 该路由是否 pi-ai
	bool routeIsPiAi(const QString& provider) const;

	// VirtualSettingsHost：只转调真实函数，不把实现面直接交给扩展。
	QString SettingsMasterBackend() const override { return masterBackend(); }
	QString SettingsServerUrl() const override { return serverUrl(); }
	bool SettingsOpen() const override { return isOpen(); }
	int SettingsPage() const override { return page(); }
	void SettingsRefresh() override { refresh(); }
	void SettingsRefreshMasterBackends() override { refreshMasterBackends(); }
	void SettingsOpenPage() override { openPage(); }
	void SettingsClosePage() override { closePage(); }
	void SettingsSetPage(int page) override { setPage(page); }

	// 删除一个模型条目（settings/mutate 里整份写回）
	void removeModel(const QString& provider, const QString& modelId);

	// Agent 预设：设为默认（settings/update）
	void selectDefaultPreset(const QString& presetId);
	void selectMasterBackend(const QString& backendId);
	void refreshMasterBackends();

	// 服务端地址：写入本地 SettingsStore 后请宿主重启内置服务端
	void saveServerUrl(const QString& url);

	// 外观：切语言（立即生效，无需重启）与重置风格包
	void setLanguage(const QString& code);
	void resetStyles();

	// ---- DeepSeek 官方账号 ----
	void openAccountPage();
	void dismissAccountLoginHint();
	void closeAccountPage();
	void refreshAccount();
	void startAccountSignIn();
	void cancelAccountSignIn();
	void signOutAccount();
	void openAccountUsage();
	void openAccountTopUp();
	void openAccountAuthorize();

signals:
	void openChanged();
	void busyChanged();
	void viewChanged();
	void statusChanged();
	void statusTextChanged();
	void candidatesChanged();
	void pageChanged();
	void presetsChanged();
	void masterBackendChanged();

	// 后端切换请求：当前只有 DSH，占位给后续后端实现（服务/扩展在这里接管）。
	// 在 closePage() 之前发：让外层先把“本次是切换 Agent”标出来，
	// 这样设置页关闭时可以跳过收回动画。
	void masterSwitchStarting(const QString& backendId);
	void switchingBackendChanged();
	void masterBackendChangeRequested(const QString& backendId);
	void masterBackendSwitchFailed(const QString& backendId, const QString& reason);
	void serverUrlChanged();
	void languageChanged();
	void formFeedbackChanged();
	void noticeChanged();

	// 宿主据此重启内置服务端
	void serverRestartRequested();

	// 新增模型后宿主可以刷新输入区的模型选择器
	void modelAdded(const QString& provider, const QString& modelId);

	// 凭据变化后目录可见性可能变化，宿主应重拉会话模型目录
	void modelCatalogChanged();

	// 风格包已重置（`Style` 单例的磁盘包被清掉并重放），请宿主热重载 QML 侧 token。
	// ⚠️ 本类在 common（领域层），**不许**直接调 qmlbridge 的 ThemeBridge / WindowBridge；
	// 这条信号由 qmlbridge/QmlBridge 接住落地。
	void accountChanged();
	void accountOpenChanged();
	void accountLoginHintChanged();
	void accountAuthorizeRequested(const QString& url);
	void stylesReset();

private:
	const ConfigurableProvider* findProvider(const QString& provider) const;
	const SettingsNamespace* findNamespace(const ConfigurableProvider& provider) const;
	void setBusy(bool busy);
	void setStatus(const QString& text);
	void setFormFeedback(const QString& text);
	void setNotice(const QString& text);
	void rebuildProviders();
	void writeModel(const ConfigurableProvider& provider, const SettingsNamespace& ns, const AddModelRequest& request, bool replacing);
	void loadAgentPresets();
	void loadMasterBackend();
	void loadAppearance();

	MasterCoreHub* m_hub = nullptr;
	DshApiClient* m_api = nullptr;
	ServerModelView m_view;
	QVector<CredentialStatus> m_credentials;
	QVector<DiscoveredModel> m_discovered;
	QVariantList m_providers;
	QVariantList m_models;
	QVariantList m_failures;
	QVariantList m_candidates;
	int m_groupCount = 0;
	QString m_notice;
	QTimer* m_noticeTimer = nullptr;
	QVariantList m_agentPresets;
	QVariantList m_languages;
	QString m_status;
	QString m_serverState;
	QString m_formFeedback;
	QString m_defaultPresetName;
	QString m_presetFeedback;
	QString m_masterBackend = QStringLiteral("dsh");
	bool m_switchingBackend = false;
	QString m_serverUrl;
	QString m_languageCode;
	QString m_appearanceFeedback;
	QVariantMap m_account;
	bool m_accountBusy = false;
	bool m_accountOpen = false;
	bool m_accountLoginHint = false;
	QString m_lastAuthorizeUrl;
	int m_page = 0;
	bool m_open = false;
	bool m_busy = false;
	quint64 m_refreshSeq = 0;   // 刷新代次：看门狗只对最后那次 refresh 生效，迟到的超时不得收掉新一轮的 busy
	int m_refreshRetries = 0;   // 模型目录读取超时后的自动重试次数；拿到回包就清零
	bool m_waitingBaseUrl = false;   // 服务端地址未就位，首轮 RPC 先挂起等 baseUrlChanged
};
