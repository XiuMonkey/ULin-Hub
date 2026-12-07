#pragma once

// QPlugin 生命周期接口：虚接口以 Virtual 开头，实现类以 Plugin 结尾；必须全内联、不派生 QObject。
// 导出函数见 HostExports.h；可选槽 detachHost 允许安全卸载 DLL，实现时需摘掉所有宿主挂载。

#include <QObject>

class VirtualPlugin
{
public:
	virtual ~VirtualPlugin() = default;

	virtual void attachHost() = 0;  // 挂载：ABI 握手 → 取宿主对象 → 建控件/注册服务。 会被多次调用（同名扩展二次装载会再 attach 一次），实现必须可重复挂载。
};
Q_DECLARE_INTERFACE(VirtualPlugin, "com.ulinhub.VirtualPlugin/1.0")
