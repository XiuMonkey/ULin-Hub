#pragma once

// 界面壳重载挂钩（header-only）：core/main.cpp 启动时把"销毁并重建 QML 壳"的闭包塞进来。
//
// ⚠️ 只允许宿主 exe 内部使用（HostUi.cpp 的实函数、QML 侧 HostUi.reloadInterface()）。
// header-only 的函数内 static 在 DLL 里是**另一份空对象**，扩展直调会恒返回 false；
// 扩展必须走 A 类虚接口 VirtualUiHost::ReloadInterface()（R-3.2 A / R-3.1 禁止 Q_INVOKABLE 开扩展接口）。
//
// 为什么需要这一层：QQmlApplicationEngine 是 main() 的局部变量，qmlbridge 在 B 层不能反向依赖它；
// 用这个无依赖的小挂钩接线，两边都不用把 engine 变成全局。
//
// 约定：没装挂钩（如单测、无壳场景）时 canReload()=false、reload()=false —— 调用方此时应降级为
// 重启进程（扩展侧 restartClient），不要当成成功。

#include <functional>
#include <utility>

namespace UiShell
{
	class ReloadHook
	{
	public:
		static ReloadHook& instance()
		{
			static ReloadHook hook;
			return hook;
		}

		void setReloader(std::function<bool()> reloader)
		{
			m_reloader = std::move(reloader);
		}

		bool canReload() const { return static_cast<bool>(m_reloader); }

		// true = 界面已重建；false = 没有挂钩或重建失败（rootObjects 为空等）
		bool reload() { return m_reloader ? m_reloader() : false; }

	private:
		ReloadHook() = default;
		std::function<bool()> m_reloader;
	};
}
