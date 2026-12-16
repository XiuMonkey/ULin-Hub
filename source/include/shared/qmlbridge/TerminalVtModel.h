#pragma once

// TerminalVtModel —— 终端网格的 QML 可见桥：TerminalSession（协议）→ TerminalVt（VT 状态）→ 本类 → TerminalView.qml。
// 只做三件事：① 把会话身份/状态露给 QML（rows/cols/state/statusText/readOnly/title）；
// ② 网格按行暴露 + 脏行通知（渲染只重画脏行）；③ 把 QML 的键盘事件翻译成回写 PTY 的字节。
// 暴露"行 + 同样式合并的段"而非每格一个 QVariantMap：一屏 80×30 就是 2400 格，逐格构造 map 会吃满主线程。
// 键盘编码放 C++ 是因为 libvterm 的键盘表是权威（DECCKM 下方向键序列不同），QML 只做 KeyEvent → 码点/特殊键。

#include "common/terminal/TerminalVt.h"

#include <QByteArray>
#include <QObject>
#include <QString>
#include <QVariantList>

class TerminalVtModel : public QObject
{
	Q_OBJECT
		Q_PROPERTY(int rows READ rows NOTIFY sizeChanged)                     // 网格行数
		Q_PROPERTY(int cols READ cols NOTIFY sizeChanged)                     // 网格列数
		Q_PROPERTY(int scrollback READ scrollback NOTIFY scrollbackChanged)   // 可回滚历史行数
		Q_PROPERTY(int viewOffset READ viewOffset NOTIFY viewOffsetChanged)   // 0 = 贴实时画面
		Q_PROPERTY(int cursorRow READ cursorRow NOTIFY cursorChanged)         // 视口行；-1 = 不在视口内
		Q_PROPERTY(int cursorCol READ cursorCol NOTIFY cursorChanged)
		Q_PROPERTY(bool cursorVisible READ cursorVisible NOTIFY cursorChanged)
		Q_PROPERTY(QString title READ title NOTIFY titleChanged)
		Q_PROPERTY(QString state READ state NOTIFY stateChanged)
		Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
		Q_PROPERTY(bool readOnly READ readOnly NOTIFY readOnlyChanged)

public:
	explicit TerminalVtModel(QObject* parent = nullptr);

	void feed(const QByteArray& bytes);

	// 快照帧：xterm 序列化重放串语义上就是"整屏重画"，先硬复位再喂（调色板会被重放）
	void feedSnapshot(const QByteArray& bytes);

	// 键盘等要回写给 PTY 的字节（模型只攒着，由会话取走）
	QByteArray takePendingInput();
	bool hasPendingInput() const { return !m_pendingInput.isEmpty(); }

	// 会话状态的镜像（QML 据此画状态行 / 只读提示）
	void setSessionState(const QString& state, const QString& statusText, const QString& title, bool readOnly);

	// 网格尺寸跟着面板走：会话把引擎侧尺寸推给引擎，这里只同步本地 VT
	void setGridSize(int rows, int cols);

	Q_INVOKABLE QVariantList rowSegments(int first, int last) const;   // 不能叫 rows()：本类已有 int rows() 返回行数，同名会让 QML 拿到 int

	Q_INVOKABLE QString rowsJson(int first, int last) const;

	void typeText(const QString& text);

	// 特殊键：name 见 TerminalVt::SpecialKey 的 kebab 名（enter/tab/backspace/escape/up/down/left/right/
	// insert/delete/home/end/pageup/pagedown），modifiers = Shift 1 / Alt 2 / Ctrl 4 的或值
	void sendKey(const QString& name, int modifiers);

	// F1..F24（index 从 1 起）
	void sendFunction(int index, int modifiers);

	// Qt::Key_* 里映射不到名字键的那批（Backspace/Tab/Return/Enter/Escape + 方向/编辑/翻页/功能键）
	void sendQtKey(int qtKey, int modifiers);

	// QML 键盘入口：qtKey / text / Qt::KeyboardModifiers 一次性翻译成 PTY 字节。
	Q_INVOKABLE void handleKey(int qtKey, const QString& text, int qtModifiers);

	Q_INVOKABLE void scrollBy(int lines);        // 滚轮：正数 = 往历史里滚
	void scrollToBottom();
	Q_INVOKABLE void reset();

	// 面板量出来的网格尺寸。**真变了才动 VT**（改尺寸会整屏重排 + 整屏重画，别每帧调）。
	Q_INVOKABLE void resizeGrid(int rows, int cols);

	// 切换内置 ANSI 16 色表（dark/light 两套都在 C++；QML 不再保留色表数组）。
	Q_INVOKABLE void setAnsiTheme(bool dark);

	int rows() const { return m_vt.rows(); }
	int cols() const { return m_vt.cols(); }
	int scrollback() const { return m_vt.scrollbackLines(); }
	int viewOffset() const { return m_vt.viewOffset(); }
	int cursorRow() const { return m_vt.cursorViewRow(); }
	int cursorCol() const { return m_vt.cursorCol(); }
	bool cursorVisible() const { return m_vt.cursorVisible(); }
	QString title() const { return m_title; }
	QString state() const { return m_state; }
	QString statusText() const { return m_statusText; }
	bool readOnly() const { return m_readOnly; }

signals:
	// 自上次通知以来变化的视口行（升序、不重复；size == rows 表示整屏）
	void dirtyRowsChanged(const QVariantList& rows);
	void sizeChanged();
	void scrollbackChanged();
	void viewOffsetChanged();
	void cursorChanged();
	void titleChanged();
	void stateChanged();
	void statusTextChanged();
	void readOnlyChanged();

	// 攒下了要回写 PTY 的字节（会话据此取走并写 terminal/write）
	void inputReady();

private:
	// VT 状态变过之后的统一收尾：光标/脏行/回滚/标题的通知都从这里出，保证"喂完必通知"
	void afterFeed();
	void emitDirty();

	// 库键盘表攒下的序列 → m_pendingInput（发 inputReady）
	void collectKeyOutput();

	TerminalVt m_vt;
	QByteArray m_pendingInput;

	QString m_title;
	QString m_state = QStringLiteral("idle");
	QString m_statusText;
	bool m_readOnly = false;

	// 上次通知过的回滚行数（只在真变了才发 scrollbackChanged）
	int m_lastScrollback = 0;

	// 宿主给的 ANSI 前 16 色（0xRRGGBB）；m_paletteCount==0 = 还没设过，用库内置默认
	uint32_t m_paletteRgb[16] = {};
	int m_paletteCount = 0;
};
