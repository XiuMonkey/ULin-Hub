#pragma once

// 客户端扩展：装进本进程、在 GUI 线程操作宿主界面的 QPlugin DLL；与 DllCaller 工具扩展靠 info.json5 的 Type 分流。
// attachHost 会查注册表并挂控件到宿主树，因此装载与 attach 必须在 GUI 线程。

#include <QString>
#include <QStringList>

namespace ClientExtension
{
	QString extensionDirectory();  // 目录：默认 <exe>/extensions，环境变量 ULINHUB_CLIENT_EXTENSION_DIR 可覆盖。

	QStringList loadedNames();  // 已装载的扩展名（= 安装目录名；info.json5 的 Name 决定它）。同时是防重复装载的依据。

	// 已安装的扩展名：扫 <dir>/<Name>/info.json5（老扩展为 regulation.json5，规则见 ExtensionLoader::infoPath）—— 安装与移除都以它为判据；与 loadedNames 的区别是它反映磁盘状态（重启后仍在、装载失败也在）。
	QStringList installedNames();

	// 移除一个已安装的扩展。返回值 = 目录是否真的删干净了：false 表示判据已删（不再算已安装、下次启动也不再装载）但仍有文件被占用，error 带回可直接展示的说明。
	bool remove(const QString& name, QString* error = nullptr);

	bool isClientExtensionType(const QString& type);  // info.json5 的 Type 是否为客户端扩展类型（ClientExtension[Debug]，大小写不敏感）。

	QStringList loadAll();  // 扫目录并逐个装载（取 <dir>/<Name>/ 下的 dll，main.dll 优先）；必须在 GUI 线程、窗口与注册表就绪之后调用；返回本次成功装载的名字。

	// 装载指定的一个 DLL；名字已在 loadedNames 里则不重复装载 dll，只重新 attach。必须在 GUI 线程调用，失败原因写进 error（可选）。
	bool loadOne(const QString& dllPath, const QString& name, QString* error = nullptr);

	// 只让插件退场（调 detachHost），**不卸载 DLL、不摘 loader** —— 之后 loadAll() 会重新 attach。
	// 界面重载（销毁并重建 QML 壳）前必须调：插件手里握着旧壳里的注入项与窗口指针。
	int detachAll();

	// 退出收尾（幂等）：同步 detachHost + 收回架空台；loader 不析构，避免 ~QApplication 卸 DLL 时卡在 QProcess。
	void shutdownForExit();
}
