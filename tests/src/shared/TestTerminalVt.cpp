#include "TestTerminalVt.h"

#include "common/terminal/TerminalVt.h"

#include <QByteArray>
#include <QString>
#include <QTest>

namespace
{
void feed(TerminalVt& vt, const QByteArray& bytes)
{
	vt.feed(bytes.constData(), static_cast<int>(bytes.size()));
}
} // namespace

void TestTerminalVt::plainTextFillsRow()
{
	TerminalVt vt(3, 10);
	feed(vt, QByteArrayLiteral("hello"));

	const TermCell* cells = vt.viewRow(0);
	QVERIFY(cells != nullptr);
	QCOMPARE(cells[0].chars[0], static_cast<uint32_t>('h'));
	QCOMPARE(cells[4].chars[0], static_cast<uint32_t>('o'));
	QCOMPARE(cells[0].width, static_cast<uint8_t>(1));
	QCOMPARE(vt.cursorCol(), 5);
	QCOMPARE(vt.cursorViewRow(), 0);
}

void TestTerminalVt::newlineMovesCursor()
{
	TerminalVt vt(3, 10);
	feed(vt, QByteArrayLiteral("ab\r\ncd"));

	QCOMPARE(vt.cursorViewRow(), 1);
	QCOMPARE(vt.cursorCol(), 2);
	QCOMPARE(vt.viewRow(1)[0].chars[0], static_cast<uint32_t>('c'));
}

void TestTerminalVt::sgrAppliesBoldAndColor()
{
	TerminalVt vt(2, 10);
	// 未设 SGR 时前景是“主题默认”，不能用 0 冒充黑色。
	const TermCell* initial = vt.viewRow(0);
	QVERIFY(initial[0].style.test(TermStyle::FgDefault));

	feed(vt, QByteArrayLiteral("\x1b[1;31mX"));

	const TermCell& cell = vt.viewRow(0)[0];
	QVERIFY(cell.style.test(TermStyle::Bold));
	QVERIFY(!cell.style.test(TermStyle::FgDefault));

	// ANSI 31 取调色板第 1 号色：换主题就是换这张表，不能把红写死。
	uint32_t palette[16] = {};
	palette[1] = 0xFF0000;
	TerminalVt themed(2, 10);
	themed.setAnsiPalette(palette);
	feed(themed, QByteArrayLiteral("\x1b[31mY"));
	QCOMPARE(themed.viewRow(0)[0].style.fg, static_cast<uint32_t>(0xFF0000));
}

void TestTerminalVt::cursorVisibilityToggle()
{
	TerminalVt vt(2, 10);
	QVERIFY(vt.cursorVisible());

	feed(vt, QByteArrayLiteral("\x1b[?25l"));
	QVERIFY(!vt.cursorVisible());

	feed(vt, QByteArrayLiteral("\x1b[?25h"));
	QVERIFY(vt.cursorVisible());
}

void TestTerminalVt::windowTitleFromOsc()
{
	TerminalVt vt(2, 10);
	feed(vt, QByteArrayLiteral("\x1b]0;build shell\x07"));

	QCOMPARE(QString::fromStdString(vt.title()), QStringLiteral("build shell"));
}

void TestTerminalVt::scrollbackAfterOverflow()
{
	TerminalVt vt(2, 10);
	feed(vt, QByteArrayLiteral("a\r\nb\r\nc"));

	// 两行屏写三行：最早那行进回滚，屏幕留着后两行。
	QCOMPARE(vt.scrollbackLines(), 1);
	QCOMPARE(vt.viewRow(0)[0].chars[0], static_cast<uint32_t>('b'));

	vt.setViewOffset(1);
	QCOMPARE(vt.viewOffset(), 1);
	QCOMPARE(vt.viewRow(0)[0].chars[0], static_cast<uint32_t>('a'));

	vt.setViewOffset(0);
	QCOMPARE(vt.viewOffset(), 0);
}

void TestTerminalVt::setSizeUpdatesGrid()
{
	TerminalVt vt(2, 10);
	vt.setSize(4, 20);

	QCOMPARE(vt.rows(), 4);
	QCOMPARE(vt.cols(), 20);

	// 非法尺寸直接忽略，别把网格改成 0 列。
	vt.setSize(0, 20);
	QCOMPARE(vt.rows(), 4);
	QCOMPARE(vt.cols(), 20);
}

void TestTerminalVt::keySpecialEnterEmitsCr()
{
	TerminalVt vt(2, 10);
	vt.keySpecial(TerminalVt::KeyEnter, TerminalVt::ModNone);

	const std::vector<std::string> output = vt.takeKeyOutput();
	QCOMPARE(output.size(), static_cast<size_t>(1));
	QCOMPARE(QString::fromStdString(output.at(0)), QStringLiteral("\r"));

	// 取走即清空。
	QVERIFY(vt.takeKeyOutput().empty());
}

void TestTerminalVt::keySpecialArrowEmitsCsi()
{
	TerminalVt vt(2, 10);
	vt.keySpecial(TerminalVt::KeyUp, TerminalVt::ModNone);

	const std::vector<std::string> output = vt.takeKeyOutput();
	QCOMPARE(output.size(), static_cast<size_t>(1));
	QCOMPARE(QString::fromStdString(output.at(0)), QStringLiteral("\x1b[A"));
}

void TestTerminalVt::keyUnicharEmitsUtf8()
{
	TerminalVt vt(2, 10);
	vt.keyUnichar(0x4E2D, TerminalVt::ModNone);   // 中

	const std::vector<std::string> output = vt.takeKeyOutput();
	QCOMPARE(output.size(), static_cast<size_t>(1));
	QCOMPARE(QString::fromUtf8(output.at(0).c_str()), QStringLiteral("中"));
}

void TestTerminalVt::wideCharUsesTwoCells()
{
	TerminalVt vt(2, 10);
	feed(vt, QStringLiteral("中").toUtf8());

	const TermCell* cells = vt.viewRow(0);
	QCOMPARE(cells[0].chars[0], static_cast<uint32_t>(0x4E2D));
	QCOMPARE(cells[0].width, static_cast<uint8_t>(2));
	// 续格必须 width=0，渲染时跳过；当成空格会让整行右移。
	QCOMPARE(cells[1].width, static_cast<uint8_t>(0));
	QCOMPARE(vt.cursorCol(), 2);
}

void TestTerminalVt::dirtyRowsFullRepaintOnStart()
{
	TerminalVt vt(4, 10);

	// 首次取脏行是全量重绘：QML 侧要靠它画第一帧。
	const std::vector<int> first = vt.takeDirtyRows();
	QCOMPARE(first.size(), static_cast<size_t>(4));

	// 没有新字节时不该反复要求重绘。
	QVERIFY(vt.takeDirtyRows().empty());

	feed(vt, QByteArrayLiteral("x"));
	QVERIFY(!vt.takeDirtyRows().empty());
}
