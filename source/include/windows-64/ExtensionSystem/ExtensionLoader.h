#pragma once

// .ext 包解析安装：info.json5 存身份（所有扩展），优先读取；老包回退 regulation.json5（仅工具扩展的 Function[]）。
// ClientExtension → GUI 线程 QPluginLoader；新包落成双文件布局；Subtype/QQuickSupport 已退役。

#include <QString>
#include <QStringList>   // 身份三件套里的 dependence（QStringList 成员，按值 ⇒ 必须是完整类型）

class ExtensionLoader
{
public:
	struct LoadedExtension
	{
		QString jsonPath;  // 身份文件（info.json5；老包为 regulation.json5）——readDescriptor 读的就是它

		QString regulationJsonPath;  // 注册表文件（regulation.json5，只有工具扩展有；客户端扩展为空）
		QString dllPath;
		QString pluginPath;
		QString pluginName;

		QString type;
		QString declaredName;

		bool isClientExtension = false;  // true = 客户端扩展路线：GUI 线程调 ClientExtension::loadOne，不碰服务端配置

		int uiAbi = -1;  // 扩展声明的界面契约版本（info 的 ABIVersion；未声明 = -1 ⇒ 视为匹配）。 与宿主 ClientInfo::kUiAbi 不符时只落 DLL、不落 ui/（见 loadAndInstall）。

		bool uiAbiMatched = true;  // false = 声明的 ABI 与本宿主不符 ⇒ 本次没装扩展的 ui/（调用方据此给提示）

		QString declaredId;

		QString declaredVersion;  // version：扩展**自身**版本（自由字符串，如 "0.1.0"），与 ABIVersion（界面契约版本）不同。

		QStringList dependencies;  // dependence：依赖的其它扩展 ID 列表。非数组/非字符串项一律忽略（不报错、不拒绝整包）。

		QStringList tags;  // tag：分类标签（自由词，如 ["simulation","com"]），供扩展管理/检索按类筛选。 与 platform 同形——单字符串或数组两种写法都认；本版只登记、不参与装载判定。

		QStringList platforms;  // platform：适用的平台（为跨平台做准备）。接受字符串（"windows"）或数组（["windows","linux"]）两种写法； 空 = 未声明（本版视为"不限平台"，同样不参与判定）。
	};

	// 身份文件路径：<dir>/info.json5 优先；缺了回退 <dir>/regulation.json5（老布局）；都没有返回空。
	// 安装（readDescriptor）、已安装扫描（ClientExtension）、卸载判据共用这一个函数 —— 文件名的规则只有一份。
	static QString infoPath(const QString& dir);

	// 注册表文件路径：<dir>/regulation.json5；没有则返回空（客户端扩展、或纯 DLL 无工具的扩展）。
	// DllCaller 按它装载 Function[]，ExtensionDllLoader 按它扫描。
	static QString regulationPath(const QString& dir);

	// 老布局（只有 regulation.json5、身份混在里面）就地补一份 info.json5，让磁盘布局统一；
	// 已有 info.json5 或连 regulation.json5 都没有时什么都不做（幂等，返回 true）。
	static bool ensureInfoJson(const QString& dir, QString* error = nullptr);

	// 只读"扩展身份"字段（ID / version / dependence / platform）：**尽力而为，不报错、不失败**。
	// 安装路径（readDescriptor）与启动扫描（ClientExtension::loadAll 扫已安装扩展）共用这一份解析，
	// 免得两处各写一份（解析规则一改就漏一处）。本版这些字段只登记、不参与任何装载判定。
	// 传 infoPath()/regulationPath() 得到的路径即可（老包两者同一个文件）。
	static void readIdentityFields(const QString& jsonPath, LoadedExtension* out);

	bool loadAndInstall(const QString& extFilePath, const QString& serverProfilePath, LoadedExtension* out, QString* error = nullptr);

private:
	bool extractArchive(const QString& extFilePath, const QString& destDir, QString* error);
	bool findFiles(const QString& rootDir, LoadedExtension* out, QString* error);
	bool readDescriptor(const QString& jsonPath, LoadedExtension* out, QString* error);
	bool installPlugin(const QString& pluginPath, const QString& serverProfilePath, LoadedExtension* out, QString* error);

	QString m_errorString;
};
