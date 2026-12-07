#pragma once

// 宿主登记名的中性词汇表：宿主登记与插件查询必须用同一份；独立成文件避免下层反向依赖 ExtensionSystem。
// 纯字符串无编译期检查，拼错会静默拿到空对象。
namespace DshHostIndex
{
	inline constexpr const char* kMainWindow = "mainWindow";

	// 左/顶栏与消息区对象：QML 根在 onCompleted 里经 HostUi.registerItem 登记；topBar 的根是 Row。
	inline constexpr const char* kShell = "shell";
	inline constexpr const char* kTitleBar = "titleBar";
	inline constexpr const char* kTopBar = "topBar";
	inline constexpr const char* kSessionBar = "sessionBar";
	inline constexpr const char* kComposer = "composer";

	// Composer 的命令 UI 扩展位：commandButton 是 Row（追加按钮），commandPanel 是自由 Item（注入 Popup/面板）。
	inline constexpr const char* kComposerCommandButton = "composer.commandButton";
	inline constexpr const char* kComposerCommandPanel = "composer.commandPanel";

	inline constexpr const char* kMessageList = "messageList";  // 消息区 / 设置页 / 面板栏根：与上面同级的 QML 宿主对象，扩展可直接注入。
	inline constexpr const char* kSettingsPage = "settingsPage";
	inline constexpr const char* kPanelBar = "panelBar";

	// UI 宿主单例：VirtualUiHost* 挂载扩展 QML；同一实例也实现 VirtualBlockBackendHost*。
	inline constexpr const char* kUiHost = "uiHost";

	// 主题单例：VirtualTheme* 提供应用/重载/深色判断/切换（切换免重启）。
	inline constexpr const char* kThemeManager = "themeManager";

	// 多语言单例（TranslationNotifier），Translation::init 里登记；插件转成 VirtualTranslation* 读/改当前语言。
	inline constexpr const char* kTranslationNotifier = "translationNotifier";

	// 信号槽登记表单例（ConnectionManager）：插件只能匿名接管或订阅白名单内信号，宿主的 RegisterConnection 不在其上。
	inline constexpr const char* kConnectionManager = "connectionManager";

	// 通用宿主层：VirtualApiHost* 提供 Takenover / CompleteCall / FailCall；每次 attachHost 重新取。
	inline constexpr const char* kApiClient = "apiClient";
	inline constexpr const char* kApiSink = "apiSink";

	// DSH 专属宿主：VirtualDshHost* 提供带认证 HTTP 与服务器地址；通用扩展只用 kApiClient。
	inline constexpr const char* kDshHost = "dshHost";

	// 面板栏块模型本体：可直调全部 Q_INVOKABLE；VirtualBlockBackendHost 适合只需稳定 ABI 的扩展。
	inline constexpr const char* kPanelBarDock = "panelBarDock";

	inline constexpr const char* kSessionList = "sessionList";  // 业务对象：与上面同级的单例；顺序固定，新增只追加，扩展侧按同一份 HostIndex 查询。
	inline constexpr const char* kSettingsController = "settingsController";
	inline constexpr const char* kChatController = "chatController";
	inline constexpr const char* kCommandController = "commandController";

	inline constexpr const char* kUlinCoreExecutorHost = "ulincoreExecutorHost";  // ULinCore 执行器注册宿主（UlinCoreMasterAgent）。
	inline constexpr const char* kPluginMarket = "pluginMarket";
	inline constexpr const char* kFileBrowser = "fileBrowser";
	inline constexpr const char* kExtensionManager = "extensionManager";
}
