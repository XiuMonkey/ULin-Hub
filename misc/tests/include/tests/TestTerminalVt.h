#pragma once

// ------------------------------------------------------------------
// TestTerminalVt.h
// ------------------------------------------------------------------
// 终端 VT 核心：PTY 字节 → 屏幕网格。不碰网络、不碰 QObject，可脱离窗口单测。
// 覆盖文本/SGR/光标/标题/回滚/改尺寸/键盘回写，以及宽字符的两格布局。
// ------------------------------------------------------------------

#include <QObject>

class TestTerminalVt : public QObject
{
	Q_OBJECT

private slots:
	void plainTextFillsRow();
	void newlineMovesCursor();

	void sgrAppliesBoldAndColor();
	void cursorVisibilityToggle();
	void windowTitleFromOsc();

	void scrollbackAfterOverflow();
	void setSizeUpdatesGrid();

	void keySpecialEnterEmitsCr();
	void keySpecialArrowEmitsCsi();
	void keyUnicharEmitsUtf8();

	void wideCharUsesTwoCells();
	void dirtyRowsFullRepaintOnStart();
};
