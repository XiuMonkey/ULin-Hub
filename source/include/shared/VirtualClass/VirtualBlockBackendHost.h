#pragma once

// 面板块后端替换宿主接口。由 HostUi 实现（登记名 kUiHost，与 VirtualUiHost 同一个单例）。
// 扩展按 owner 为某个 kind 的面板块注册后端对象，宿主之后按 kind 打开/关闭该面板块；Launcher 是会话栏入口登记。

#include <QObject>
#include <QString>
#include <qplugin.h>

class VirtualBlockBackendHost
{
public:
	virtual ~VirtualBlockBackendHost() = default;

	virtual bool SetBlockBackend(const QString& owner, const QString& kind, QObject* backend) = 0;
	virtual void ClearBlockBackend(const QString& owner, const QString& kind) = 0;
	virtual bool HasBlockBackend(const QString& kind) = 0;

	virtual void OpenBlock(const char* kind) = 0;
	virtual QString OpenBlockUrl(const QString& url, const QString& title) = 0;
	virtual bool CloseBlock(const QString& blockId) = 0;

	virtual void RegisterLauncher(const char* kind, const char* label, const char* hint) = 0;
	virtual void UnregisterLauncher(const char* kind) = 0;

	// 登记一种块的**外观 + 视图**（宿主不认识任何插件专属 kind）：
	//   label / icon —— 页签与启动器的中文名、主题图标名（icons/ui/<icon>.svg，不含扩展名）
	//   qmlUrl       —— 视图 QML 的绝对路径（file:/… 或 qrc:/…）；空 = 只登记外观、暂时没有视图
	//   context      —— 可选；视图装载后宿主把它赋给根对象的 `context` 属性（扩展自己的 C++ 句柄）
	//   blockScoped  —— 视图需要当前块的稳定 id（同类多块时靠它换内容，如终端）
	// qmlUrl 是绝对 URL，**不会**过 Style.url()：第三方视图不允许被 <exe>/ui/ 的同名副本遮蔽。
	virtual bool RegisterBlockView(const char* kind, const char* label, const char* icon,
								   const char* qmlUrl, QObject* context, bool blockScoped,
								   const char* detail) = 0;
	virtual void UnregisterBlockView(const char* kind) = 0;   // 只影响之后新开的块；已开的块保留自己的视图

	// 把本地文件塞进输入框；返回入队个数。
	virtual int AttachFilesToComposer(const char* const* paths, int count) = 0;
};
Q_DECLARE_INTERFACE(VirtualBlockBackendHost, "com.ulinhub.VirtualBlockBackendHost/1.1")
