// 见 WindowBridge.h：QML 壳的窗口桥（意图入口 + 可绑定状态）。

#include "qmlbridge/WindowBridge.h"
#ifdef Q_OS_WIN
#  include <windows.h>
#endif

#include "common/platform/win/NativeWindowFilter.h"

#include "common/appearance/ThemeManager.h"
#include "qmlbridge/ThemeBridge.h"

#include <QDebug>
#include <QEvent>
#include <QGuiApplication>
#include <QMouseEvent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QWindow>

namespace
{
	int controlKindFromName(const QString& name)   // QML 侧用字符串避免在 QML 里写魔数（见 TitleBar/WindowButton.qml）
	{
		if (name == QLatin1String("min"))
			return NativeWindowFilter::ControlMinimize;
		if (name == QLatin1String("max"))
			return NativeWindowFilter::ControlMaximize;
		if (name == QLatin1String("close"))
			return NativeWindowFilter::ControlClose;
		return NativeWindowFilter::ControlOther;
	}
}

WindowBridge& WindowBridge::instance()
{
	static WindowBridge bridge;
	return bridge;
}

WindowBridge::WindowBridge(QObject* parent)
	: QObject(parent)
{
	// 换肤后重刷原生着色：由平台实现自己订阅主题信号。
	// shared 侧因此不需要认识任何"窗口"类型（ThemeBridge::changed 已经发出）。
	connect(&ThemeBridge::instance(), &ThemeBridge::changed,
		this, &WindowBridge::notifyThemeChanged);
}

void WindowBridge::attachWindow(QObject* window)
{
	auto* quickWindow = qobject_cast<QQuickWindow*>(window);
	if (!quickWindow) {
		qWarning().noquote() << "[WindowBridge] attachWindow 只接受 QQuickWindow，收到:" << window;
		return;
	}

	if (m_window == quickWindow)
		return;   // 幂等：风格包重载只重挂场景，根 Window 不重建

	m_window = quickWindow;

	NativeWindowFilter::instance().applyNativeStyle(quickWindow);   // 样式位必须在窗口已原生创建之后补；winId() 会强制创建原生窗口
	NativeWindowFilter::instance().applyDarkMode(quickWindow, isDark());   // DWM 边框别在暗色主题下留白边

	connect(quickWindow, &QWindow::windowStateChanged, this,
		[this](Qt::WindowState) { refreshFrameState(); });
	connect(quickWindow, &QWindow::screenChanged, this,
		[this](QScreen*) { refreshFrameState(); });

	if (auto* app = QGuiApplication::instance())   // 指针位置只在"有窗口"之后才有意义，所以过滤器挂在这里而不是构造函数里
		app->installEventFilter(this);

	refreshFrameState();
}

void WindowBridge::attachAuxWindow(QObject* window)
{
	auto* quickWindow = qobject_cast<QQuickWindow*>(window);
	if (!quickWindow) {
		qWarning().noquote() << "[WindowBridge] attachAuxWindow 只接受 QQuickWindow，收到:" << window;
		return;
	}

	// 主窗口的路由已经把它自己记成 m_window 了；这里再调也不要把它当"附加窗口"降级处理
	// （主窗口的样式位本来就是同一套，applyNativeStyle 幂等）。但 m_window 一个字段都不动。
	if (m_window == quickWindow) {
		NativeWindowFilter::instance().applyNativeStyle(quickWindow);
		NativeWindowFilter::instance().applyDarkMode(quickWindow, isDark());
		return;
	}

	// 只补原生样式位：附加窗口没有自绘标题栏、没有窗口按钮、也不参与"弹出位置"上下文
	// （见头文件的说明），所以这里刻意不接信号、不装事件过滤器、不改任何状态。
	NativeWindowFilter::instance().applyNativeStyle(quickWindow);
	NativeWindowFilter::instance().applyDarkMode(quickWindow, isDark());
	m_auxWindow = quickWindow;
	m_auxMinimizeWasMaximized = false;

	// 最小化前若处于最大化，任务栏还原时 Qt 可能先回到 Windowed；
	// 记住这一点并在状态变化时补回 showMaximized，避免“还原后丢失最大化”。
	connect(quickWindow, &QWindow::windowStateChanged, this, [this, quickWindow](Qt::WindowState state) {
		if (m_auxWindow != quickWindow)
			return;
		if (m_auxMinimizeWasMaximized && state == Qt::WindowNoState) {
			m_auxMinimizeWasMaximized = false;
			quickWindow->showMaximized();
		} else if (state == Qt::WindowMaximized) {
			m_auxMinimizeWasMaximized = false;
		}
	});

#ifdef Q_OS_WIN
	// QML 的 Window 若从 Item 里创建，Qt/Windows 可能带 WS_EX_TOOLWINDOW：
	// 任务栏不会有入口，最小化看起来像“缩成一条贴在主窗口上”。
	// 面板栏副窗口是用户可管理的独立顶层窗口，显式改成 APPWINDOW。
	if (HWND hwnd = reinterpret_cast<HWND>(quickWindow->winId())) {
		LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		ex &= ~WS_EX_TOOLWINDOW;
		ex |= WS_EX_APPWINDOW;
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
#endif
}

void WindowBridge::markAppWindow(QObject* window)
{
	auto* quickWindow = qobject_cast<QQuickWindow*>(window);
	if (!quickWindow)
		return;
	NativeWindowFilter::instance().applyNativeStyle(quickWindow);
	NativeWindowFilter::instance().applyDarkMode(quickWindow, isDark());
#ifdef Q_OS_WIN
	if (HWND hwnd = reinterpret_cast<HWND>(quickWindow->winId())) {
		LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
		ex &= ~WS_EX_TOOLWINDOW;
		ex |= WS_EX_APPWINDOW;
		SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
			SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
#endif
}

void WindowBridge::startWindowMove(QObject* window)
{
	if (auto* quickWindow = qobject_cast<QQuickWindow*>(window))
		quickWindow->startSystemMove();
}

void WindowBridge::startWindowResize(QObject* window, int edges)
{
	if (auto* quickWindow = qobject_cast<QQuickWindow*>(window))
		quickWindow->startSystemResize(Qt::Edges(edges));
}

void WindowBridge::auxApplyGeometry(qreal x, qreal y, qreal w, qreal h)
{
	if (!m_auxWindow)
		return;
	m_auxWindow->setGeometry(QRect(qRound(x), qRound(y), qRound(w), qRound(h)));
}

void WindowBridge::auxPrepareLift(qreal x, qreal y, qreal w, qreal h)
{
	m_auxLiftGeometry = QRectF(x, y, w, h);
	m_auxWindowedGeometry = QRectF();
}

void WindowBridge::auxNormalizeLift()
{
	if (!m_auxWindow)
		return;
	m_auxMinimizeWasMaximized = false;
	m_auxWindow->showNormal();
	if (m_auxLiftGeometry.width() > 0 && m_auxLiftGeometry.height() > 0)
		auxApplyGeometry(m_auxLiftGeometry.x(), m_auxLiftGeometry.y(),
			m_auxLiftGeometry.width(), m_auxLiftGeometry.height());
}

void WindowBridge::auxMinimize()
{
	if (!m_auxWindow)
		return;
	m_auxMinimizeWasMaximized = m_auxWindow->windowStates().testFlag(Qt::WindowMaximized);
	m_auxWindow->showMinimized();
}

void WindowBridge::auxToggleMaximize()
{
	if (!m_auxWindow)
		return;
	m_auxMinimizeWasMaximized = false;
	if (m_auxWindow->windowStates().testFlag(Qt::WindowMaximized)) {
		m_auxWindow->showNormal();
		if (m_auxWindowedGeometry.width() > 0 && m_auxWindowedGeometry.height() > 0)
			auxApplyGeometry(m_auxWindowedGeometry.x(), m_auxWindowedGeometry.y(),
				m_auxWindowedGeometry.width(), m_auxWindowedGeometry.height());
	} else {
		m_auxWindowedGeometry = m_auxWindow->geometry();
		m_auxWindow->showMaximized();
	}
}

void WindowBridge::auxResizeBegin(qreal screenX, qreal screenY)
{
	if (!m_auxWindow)
		return;
	m_auxResizePressScreen = QPointF(screenX, screenY);
	m_auxResizePressGeometry = m_auxWindow->geometry();
	m_auxResizeHandedOff = false;
}

void WindowBridge::auxResizeApply(int edges, qreal screenX, qreal screenY, bool handOffToSystem, qreal minWidth, qreal minHeight)
{
	if (!m_auxWindow)
		return;
	if (handOffToSystem) {
		if (m_auxResizeHandedOff)
			return;
		m_auxResizeHandedOff = true;
		m_auxWindow->startSystemResize(Qt::Edges(edges));
		return;
	}

	const qreal dx = screenX - m_auxResizePressScreen.x();
	const qreal dy = screenY - m_auxResizePressScreen.y();
	qreal x = m_auxResizePressGeometry.x();
	qreal y = m_auxResizePressGeometry.y();
	qreal w = m_auxResizePressGeometry.width();
	qreal h = m_auxResizePressGeometry.height();

	if (edges & Qt::LeftEdge) {
		const qreal right = m_auxResizePressGeometry.x() + m_auxResizePressGeometry.width();
		x = qMin(m_auxResizePressGeometry.x() + dx, right - minWidth);
		w = right - x;
	} else if (edges & Qt::RightEdge) {
		w = qMax(minWidth, m_auxResizePressGeometry.width() + dx);
	}
	if (edges & Qt::TopEdge) {
		const qreal bottom = m_auxResizePressGeometry.y() + m_auxResizePressGeometry.height();
		y = qMin(m_auxResizePressGeometry.y() + dy, bottom - minHeight);
		h = bottom - y;
	} else if (edges & Qt::BottomEdge) {
		h = qMax(minHeight, m_auxResizePressGeometry.height() + dy);
	}
	auxApplyGeometry(x, y, w, h);
}

bool WindowBridge::eventFilter(QObject* watched, QEvent* event)
{
	// 只记"按下了 / 松开了"，不看位置变化：弹窗的起点要的是**这次点击落在哪**，
	// 而按下与抬起之间指针可能已经挪动过（拖拽选择之类），记按下那一刻更贴近"点哪儿了"。
	switch (event->type()) {
	case QEvent::MouseButtonPress:
	case QEvent::MouseButtonRelease: {
		// 过滤器挂在 QGuiApplication 上 ⇒ watched 是接收者。Qt Quick 的鼠标事件投给 QQuickWindow
		// （控件层是场景图内部的命中测试），也可能投给某个 QQuickItem，两种都算主窗口的点击。
		const bool fromUs = m_window
			&& (watched == m_window.data()
				|| (qobject_cast<QQuickItem*>(watched) && qobject_cast<QQuickItem*>(watched)->window() == m_window.data()));
		if (!fromUs)
			break;

		// ⚠️ 必须用 scenePosition()，不能用 position()：QQuickItem 的 position() 是相对父项，
		// 而 QML 侧按场景坐标 mapFromItem，用错会把起点算到左上角（覆盖页卡片从左上角长出来）。
		auto* mouse = static_cast<QMouseEvent*>(event);
		m_pointerPos = mouse->scenePosition();
		m_pointerAge.start();   // QElapsedTimer::start() 就是"重启"，重复调用取最近一次
		break;
	}
	default:
		break;
	}
	return QObject::eventFilter(watched, event);
}

QVariant WindowBridge::recentPointerPos(int maxAgeMs) const
{
	if (!m_pointerAge.isValid())
		return QVariant();   // 窗口起来之后还没见过鼠标点击（纯键盘操作）
	if (maxAgeMs > 0 && m_pointerAge.elapsed() > maxAgeMs)
		return QVariant();   // 上一次点击太久了，跟这次弹出没关系
	return m_pointerPos;
}

void WindowBridge::setCaptionItem(QObject* item)
{
	NativeWindowFilter::instance().setCaptionItem(qobject_cast<QQuickItem*>(item));
}

void WindowBridge::addWindowControl(QObject* item, const QString& kind)
{
	NativeWindowFilter::instance().addWindowControl(qobject_cast<QQuickItem*>(item),
		controlKindFromName(kind));
}

void WindowBridge::removeWindowControl(QObject* item)
{
	NativeWindowFilter::instance().removeWindowControl(qobject_cast<QQuickItem*>(item));
}

void WindowBridge::minimize()
{
	if (m_window)
		m_window->showMinimized();
}

void WindowBridge::toggleMaximize()
{
	if (!m_window)
		return;

	if (m_window->windowStates().testFlag(Qt::WindowMaximized))
		m_window->showNormal();
	else
		m_window->showMaximized();
}

void WindowBridge::closeWindow()
{
	if (m_window)
		m_window->close();
}

void WindowBridge::startSystemMove()
{
	if (m_window)
		m_window->startSystemMove();
}

void WindowBridge::startSystemResize(int edges)
{
	if (m_window)   // QML 侧传 Qt.Edge 位（Qt.LeftEdge | Qt.TopEdge ...）
		m_window->startSystemResize(Qt::Edges(edges));
}

void WindowBridge::notifyThemeChanged()
{
	// 换肤/系统深色切换：DWM 画的边框也要跟着切，否则暗色主题四周会留一圈浅色白边。
	// 主窗与脱出的面板副窗都要刷（两者都注册在 NativeWindowFilter 里）。
	NativeWindowFilter& filter = NativeWindowFilter::instance();
	if (m_window)
		filter.applyDarkMode(m_window.data(), isDark());
	if (m_auxWindow)
		filter.applyDarkMode(m_auxWindow.data(), isDark());

	emit themeChanged();
}

QPoint WindowBridge::cursorScreenPos() const
{
	return NativeWindowFilter::cursorScreenPos();
}

bool WindowBridge::leftButtonDown() const
{
	return NativeWindowFilter::leftButtonDown();
}

bool WindowBridge::isMaximized() const
{
	return m_window && m_window->windowStates().testFlag(Qt::WindowMaximized);
}

bool WindowBridge::isFullScreen() const
{
	return m_window && m_window->windowStates().testFlag(Qt::WindowFullScreen);
}

int WindowBridge::contentInset() const
{
	return NativeWindowFilter::instance().maximizedContentInset(m_window.data());
}

bool WindowBridge::nativeWindowButtons() const
{
	return NativeWindowFilter::instance().systemWindowButtons();
}

void WindowBridge::setNativeWindowButtons(bool enabled)
{
	if (nativeWindowButtons() == enabled)
		return;

	NativeWindowFilter::instance().setSystemWindowButtons(enabled);
	emit nativeWindowButtonsChanged();
}

bool WindowBridge::isDark() const
{
	return ThemeManager::instance().isDark();
}

void WindowBridge::refreshFrameState()
{
	emit frameStateChanged();
}
