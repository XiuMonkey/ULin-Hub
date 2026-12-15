#pragma once

// 扩展 UI 注入宿主接口。由 HostUi 实现（登记名 kUiHost）。

#include <QObject>
#include <QString>
#include <QStringList>
#include <qplugin.h>

class VirtualUiHost
{
public:
	virtual ~VirtualUiHost() = default;

	// 宿主登记的具名控件：按名字取对象，HostItemNames 列出全部名字。
	virtual QObject* HostItem(const char* name) = 0;
	virtual QStringList HostItemNames() = 0;

	// owner = 扩展安装目录名；返回句柄，失败为空串。
	virtual QString MountInto(const char* owner, const char* hostItem, const char* qmlUrl, QObject* context) = 0;

	// 按 owner 摘掉全部注入项，返回摘下的个数。
	virtual int UnmountOwner(const char* owner) = 0;

	// 窗口按 owner 记账（每个 owner 至多一扇），CloseWindow 返回是否真关掉了。
	virtual QString OpenWindow(const char* owner, const char* qmlUrl, QObject* context, const char* title) = 0;
	virtual int CloseWindow(const char* owner) = 0;
	virtual QString OpenWebWindow(const char* owner, const char* url, const char* title) = 0;

	// 账户入口接管：扩展接管后宿主不再打开内置账户页。
	virtual bool ClaimAccountEntry(const char* owner) { Q_UNUSED(owner); return false; }
	virtual void ReleaseAccountEntry(const char* owner) { Q_UNUSED(owner); }

	// 只重载 QML 壳（销毁并重建 Main.qml 根），进程 / QML 单例 / 会话 / 后端连接全都不动。
	// 换风格包的覆盖件后调用它即可生效，不必重启客户端。
	// 返回 false = 宿主没装重载挂钩或重建失败，调用方应降级（如重启进程）。
	// 追加在末尾：vtable 槽位只增不改，老扩展不受影响（R-3.2 A）。
	virtual bool ReloadInterface() { return false; }
};
Q_DECLARE_INTERFACE(VirtualUiHost, "com.ulinhub.VirtualUiHost/1.0")
