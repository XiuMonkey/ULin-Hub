// 实现 TerminalVtModel.h：网格按行暴露 + 脏行通知 + 键盘编码；绘制在 QML，VT 解析在 common/terminal/TerminalVt。

#include "qmlbridge/TerminalVtModel.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QJsonObject>   // rowSegments 兼容对象内带 rows 数组的形状
#include <QtGlobal>

#include <cstring>
#include <vector>

namespace
{
	constexpr int kWideContinuation = 0;   // 宽字符续格的 cell.width（渲染遇到必须跳过这一格，首格已占两格）

	constexpr uint32_t kAnsiDark[16] = {
		0x000000, 0xCD3131, 0x0DBC79, 0xE5E510, 0x2472C8, 0xBC3FBC, 0x11A8CD, 0xE5E5E5,
		0x666666, 0xF14C4C, 0x23D18B, 0xF5F543, 0x3B8EEA, 0xD670D6, 0x29B8DB, 0xFFFFFF
	};
	constexpr uint32_t kAnsiLight[16] = {
		0x000000, 0xCD3131, 0x00BC00, 0x949800, 0x0451A5, 0xBC05BC, 0x0598BC, 0x555555,
		0x666666, 0xCD3131, 0x14CE12, 0xB5BA00, 0x0451A5, 0xBC05BC, 0x0598BC, 0xA5A5A5
	};

	QString cellText(const TermCell& cell)   // 一格 → 段用的文本。空串 = 宽字符续格（width==0）或真空格
	{
		if (cell.width == 0)
			return QString();   // 续格：渲染跳过
		QString text;
		for (int i = 0; i < 6 && cell.chars[i]; ++i)
			text.append(QString::fromUcs4(reinterpret_cast<const char32_t*>(&cell.chars[i]), 1));
		return text;
	}

	QString specialNameForQtKey(int qtKey)   // Qt::Key_* → TerminalVt::SpecialKey 的名字。返回空 = 不是这批里的
	{
		switch (qtKey)
		{
		case Qt::Key_Return:
		case Qt::Key_Enter:      return QStringLiteral("enter");
		case Qt::Key_Tab:        return QStringLiteral("tab");
		case Qt::Key_Backtab:    return QStringLiteral("tab");   // Shift+Tab：由修饰键带出序列
		case Qt::Key_Backspace:  return QStringLiteral("backspace");
		case Qt::Key_Escape:     return QStringLiteral("escape");
		case Qt::Key_Up:         return QStringLiteral("up");
		case Qt::Key_Down:       return QStringLiteral("down");
		case Qt::Key_Left:       return QStringLiteral("left");
		case Qt::Key_Right:      return QStringLiteral("right");
		case Qt::Key_Insert:     return QStringLiteral("insert");
		case Qt::Key_Delete:     return QStringLiteral("delete");
		case Qt::Key_Home:       return QStringLiteral("home");
		case Qt::Key_End:        return QStringLiteral("end");
		case Qt::Key_PageUp:     return QStringLiteral("pageup");
		case Qt::Key_PageDown:   return QStringLiteral("pagedown");
		default:                 return QString();
		}
	}

	bool specialKeyFromName(const QString& name, TerminalVt::SpecialKey* out)   // 名字 → TerminalVt::SpecialKey。映射只在本文件里有一份（别让 QML 记枚举数字）
	{
		if (!out)
			return false;
		if (name == QLatin1String("enter"))          *out = TerminalVt::KeyEnter;
		else if (name == QLatin1String("tab"))       *out = TerminalVt::KeyTab;
		else if (name == QLatin1String("backspace")) *out = TerminalVt::KeyBackspace;
		else if (name == QLatin1String("escape"))    *out = TerminalVt::KeyEscape;
		else if (name == QLatin1String("up"))        *out = TerminalVt::KeyUp;
		else if (name == QLatin1String("down"))      *out = TerminalVt::KeyDown;
		else if (name == QLatin1String("left"))      *out = TerminalVt::KeyLeft;
		else if (name == QLatin1String("right"))     *out = TerminalVt::KeyRight;
		else if (name == QLatin1String("insert"))    *out = TerminalVt::KeyInsert;
		else if (name == QLatin1String("delete"))    *out = TerminalVt::KeyDelete;
		else if (name == QLatin1String("home"))      *out = TerminalVt::KeyHome;
		else if (name == QLatin1String("end"))       *out = TerminalVt::KeyEnd;
		else if (name == QLatin1String("pageup"))    *out = TerminalVt::KeyPageUp;
		else if (name == QLatin1String("pagedown"))  *out = TerminalVt::KeyPageDown;
		else return false;
		return true;
	}

	// Ctrl+可打印键 → C0 控制码。与 xterm 一致：先按**大写**归一化再 &0x1F；Ctrl+Shift 不归一化
	// （xterm 把 Ctrl+Shift+字母留给快捷键），所以调用方要求没按 Shift。
	bool controlByteFor(uint32_t codepoint, uint32_t* out)
	{
		if (!out || codepoint > 0x7f)
			return false;
		if (codepoint == ' ')
		{
			*out = 0x00;   // Ctrl+空格 = NUL
			return true;
		}
		if (codepoint < '@' || codepoint > 'z')
			return false;
		const uint32_t upper = (codepoint >= 'a' && codepoint <= 'z') ? codepoint - 32 : codepoint;
		if (upper < 'A' && upper != '[' && upper != '\\' && upper != ']' && upper != '^' && upper != '_')
			return false;
		*out = upper & 0x1Fu;
		return true;
	}
}

TerminalVtModel::TerminalVtModel(QObject* parent)
	: QObject(parent)
	, m_vt(24, 80)
{
	setAnsiTheme(true);
}

void TerminalVtModel::feed(const QByteArray& bytes)
{
	if (bytes.isEmpty())
		return;
	m_vt.feed(bytes.constData(), bytes.size());
	afterFeed();
}

void TerminalVtModel::feedSnapshot(const QByteArray& bytes)   // 快照 = xterm 的序列化重放串：它自己以 \e[?25l\e[H\e[2J 起手，语义上就是整屏重来
{
	m_vt.reset();
	if (m_paletteCount > 0)
		m_vt.setAnsiPalette(m_paletteRgb);
	m_vt.feed(bytes.constData(), bytes.size());
	afterFeed();
}

void TerminalVtModel::afterFeed()
{
	const QString title = QString::fromStdString(m_vt.title());
	if (m_title != title) {
		m_title = title;
		emit titleChanged();
	}
	emitDirty();
	emit cursorChanged();
}

void TerminalVtModel::emitDirty()
{
	const std::vector<int> dirty = m_vt.takeDirtyRows();
	if (dirty.empty())
		return;

	QVariantList rows;
	rows.reserve(static_cast<int>(dirty.size()));
	for (int row : dirty)
		rows.append(row);
	emit dirtyRowsChanged(rows);

	if (m_lastScrollback != m_vt.scrollbackLines()) {   // 滚屏/换行会顶掉回滚行数（视图靠它钳住滚动范围），真变了才通知
		m_lastScrollback = m_vt.scrollbackLines();
		emit scrollbackChanged();
	}
}

void TerminalVtModel::setSessionState(const QString& state, const QString& statusText, const QString& title, bool readOnly)
{
	if (m_state != state) {
		m_state = state;
		emit stateChanged();
	}
	if (m_statusText != statusText) {
		m_statusText = statusText;
		emit statusTextChanged();
	}
	if (m_readOnly != readOnly) {
		m_readOnly = readOnly;
		emit readOnlyChanged();
	}
	if (m_title.isEmpty() && !title.isEmpty()) {   // 标题以 VT 里 OSC 0/2 设的为准；VT 还没设过时用引擎报的兜底
		m_title = title;
		emit titleChanged();
	}
}

void TerminalVtModel::setGridSize(int rows, int cols)   // 过小尺寸会让 VT 报 "screen_resize failed"，下限在这里钉住，不依赖调用方
{
	const int safeRows = qBound(2, rows, 500);
	const int safeCols = qBound(4, cols, 1000);
	if (rows < 1 || cols < 1 || (safeRows == m_vt.rows() && safeCols == m_vt.cols()))
		return;
	m_vt.setSize(safeRows, safeCols);
	emit sizeChanged();
	emit scrollbackChanged();
	emit viewOffsetChanged();
	emit cursorChanged();
	emitDirty();
}

QVariantList TerminalVtModel::rowSegments(int first, int last) const
{
	// 段合并只在 rowsJson 里实现一份，这里直接复用；数组与 { rows: [...] } 两种形状都认，
	// 都不匹配时返回空列表，由 QML 侧退回 rowsJson。
	const QByteArray raw = rowsJson(first, last).toUtf8();
	if (raw.isEmpty())
		return {};
	const QJsonDocument doc = QJsonDocument::fromJson(raw);
	if (doc.isArray())
		return doc.array().toVariantList();
	if (doc.isObject())
	{
		const QJsonObject obj = doc.object();
		for (const char* key : { "rows", "r", "data", "items" })
		{
			const QJsonValue value = obj.value(QLatin1String(key));
			if (value.isArray())
				return value.toArray().toVariantList();
		}
	}
	return {};
}

QString TerminalVtModel::rowsJson(int first, int last) const
{
	const int rows = m_vt.rows();
	const int cols = m_vt.cols();
	const int from = qBound(0, first, rows);
	const int to = qBound(from, last, rows - 1);

	// 每行是一组 [text, fg, bg, flags] 段：同样式的连续格合并成一段，QML 侧按段绘制。
	QJsonArray out;
	for (int row = from; row <= to; ++row)
	{
		const TermCell* cells = m_vt.viewRow(row);

		QJsonArray segments;
		QString runText;
		uint32_t runFg = 0;
		uint32_t runBg = 0;
		uint16_t runFlags = 0;
		bool runOpen = false;

		const auto flush = [&segments, &runText, &runFg, &runBg, &runFlags, &runOpen]() {
			if (!runOpen)
				return;
			QJsonArray segment;
			segment.append(runText);
			segment.append(static_cast<int>(runFg));
			segment.append(static_cast<int>(runBg));
			segment.append(static_cast<int>(runFlags));
			segments.append(segment);
			runText.clear();
			runOpen = false;
		};

		for (int col = 0; col < cols; ++col)
		{
			const TermCell& cell = cells[col];

			if (cell.width == 0)
			{
				flush();   // 宽字符续格：自成一段（文本空串 + 专有标志），渲染据此跳过这一格
				QJsonArray segment;
				segment.append(QString());
				segment.append(0);
				segment.append(0);
				segment.append(TermStyle::FgDefault | TermStyle::BgDefault | TermStyle::Conceal);
				segments.append(segment);
				continue;
			}

			if (runOpen && (cell.style.fg != runFg || cell.style.bg != runBg || cell.style.flags != runFlags))
				flush();

			if (!runOpen) {
				runOpen = true;
				runFg = cell.style.fg;
				runBg = cell.style.bg;
				runFlags = cell.style.flags;
			}
			runText += cellText(cell);
		}

		flush();
		out.append(segments);
	}

	return QString::fromUtf8(QJsonDocument(out).toJson(QJsonDocument::Compact));
}

void TerminalVtModel::typeText(const QString& text)
{
	if (text.isEmpty())
		return;

	const QList<uint> codepoints = text.toUcs4();   // QKeyEvent::text 可能带**多个**码点（组合字符等）：逐码点走键盘表，别整串塞进去
	for (uint codepoint : codepoints)
		m_vt.keyUnichar(codepoint, TerminalVt::ModNone);

	collectKeyOutput();
}

void TerminalVtModel::sendKey(const QString& name, int modifiers)
{
	TerminalVt::SpecialKey key = TerminalVt::KeyEnter;
	if (!specialKeyFromName(name, &key))
		return;
	m_vt.keySpecial(key, modifiers);
	collectKeyOutput();
}

void TerminalVtModel::sendFunction(int index, int modifiers)
{
	m_vt.keyFunction(index, modifiers);
	collectKeyOutput();
}

void TerminalVtModel::sendQtKey(int qtKey, int modifiers)
{
	// ① 特殊键先走库的键盘表（方向键在 DECCKM 下有不同序列，只有库知道）
	const QString name = specialNameForQtKey(qtKey);
	if (!name.isEmpty())
	{
		sendKey(name, modifiers);
		return;
	}

	if (qtKey >= Qt::Key_F1 && qtKey <= Qt::Key_F24)
	{
		sendFunction(qtKey - Qt::Key_F1 + 1, modifiers);
		return;
	}

	// ② 可打印键：有 Ctrl 就按控制码规则编；否则当普通 ASCII 字符。
	// **只认 ASCII**：非 ASCII（中文/IME）必须走 typeText(QKeyEvent::text) —— Qt 给中文键的
	// QKeyEvent::key 是 Key_unknown（0x01ffffff），当成码点发过去就是一个乱码字符。
	const bool ctrl = (modifiers & TerminalVt::ModCtrl) != 0;
	const bool shift = (modifiers & TerminalVt::ModShift) != 0;

	if (ctrl && !shift && qtKey >= 0x20 && qtKey <= 0x7e)
	{
		uint32_t control = 0;
		if (controlByteFor(static_cast<uint32_t>(qtKey), &control))
		{
			m_pendingInput.append(static_cast<char>(control));
			emit inputReady();
			return;
		}
	}

	if (qtKey >= 0x20 && qtKey <= 0x7e)
	{
		m_vt.keyUnichar(static_cast<uint32_t>(qtKey), modifiers);
		collectKeyOutput();
	}
}

void TerminalVtModel::handleKey(int qtKey, const QString& text, int qtModifiers)
{
	scrollToBottom();

	int mods = 0;
	if (qtModifiers & Qt::ShiftModifier)
		mods |= TerminalVt::ModShift;
	if (qtModifiers & Qt::AltModifier)
		mods |= TerminalVt::ModAlt;
	if (qtModifiers & Qt::ControlModifier)
		mods |= TerminalVt::ModCtrl;

	const bool isPlainText = (qtModifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) == 0;
	const int first = text.isEmpty() ? -1 : text.at(0).unicode();
	const bool isAsciiPrintable = isPlainText && text.size() == 1 && first >= 0x20 && first <= 0x7e;
	if (isAsciiPrintable) {
		// 可打印 ASCII 必须按 text 发：QKeyEvent::key 对字母永远是大写码点，大小写/符号靠 text。
		typeText(text);
		return;
	}
	sendQtKey(qtKey, mods);
	if (isPlainText && !text.isEmpty() && first > 0x7f)
		typeText(text);
}

void TerminalVtModel::collectKeyOutput()
{
	const std::vector<std::string> output = m_vt.takeKeyOutput();
	if (output.empty())
		return;
	for (const std::string& chunk : output)
		m_pendingInput.append(chunk.data(), static_cast<int>(chunk.size()));
	emit inputReady();
}

QByteArray TerminalVtModel::takePendingInput()
{
	QByteArray out;
	out.swap(m_pendingInput);
	return out;
}

void TerminalVtModel::scrollBy(int lines)
{
	if (lines == 0)
		return;
	const int offset = m_vt.viewOffset() + lines;
	const int clamped = qBound(0, offset, m_vt.scrollbackLines());
	if (clamped == m_vt.viewOffset())
		return;
	m_vt.setViewOffset(clamped);
	emit viewOffsetChanged();
	emitDirty();
	emit cursorChanged();
}

void TerminalVtModel::scrollToBottom()
{
	if (m_vt.viewOffset() == 0)
		return;
	m_vt.setViewOffset(0);
	emit viewOffsetChanged();
	emitDirty();
	emit cursorChanged();
}

void TerminalVtModel::reset()
{
	m_vt.reset();
	if (m_paletteCount > 0)
		m_vt.setAnsiPalette(m_paletteRgb);
	if (!m_title.isEmpty()) {
		m_title.clear();
		emit titleChanged();
	}
	m_lastScrollback = 0;
	emit sizeChanged();
	emit scrollbackChanged();
	emit viewOffsetChanged();
	emit cursorChanged();
	emitDirty();
}

void TerminalVtModel::resizeGrid(int rows, int cols)
{
	setGridSize(rows, cols);
}

void TerminalVtModel::setAnsiTheme(bool dark)
{
	const uint32_t* table = dark ? kAnsiDark : kAnsiLight;
	if (m_paletteCount == 16 && std::memcmp(m_paletteRgb, table, sizeof(m_paletteRgb)) == 0)
		return;
	std::memcpy(m_paletteRgb, table, sizeof(m_paletteRgb));
	m_paletteCount = 16;
	m_vt.setAnsiPalette(m_paletteRgb);
}
