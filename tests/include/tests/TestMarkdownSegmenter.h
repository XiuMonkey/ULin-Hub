#pragma once

// ------------------------------------------------------------------
// TestMarkdownSegmenter.h
// ------------------------------------------------------------------
// split() 的围栏切分规则：prose 交给 MarkdownBody，code 交给 CodeBlock。
// 流式输出每 33ms 就会走一次，切错会直接表现为界面闪烁或代码块错位。
// ------------------------------------------------------------------

#include <QObject>

class TestMarkdownSegmenter : public QObject
{
	Q_OBJECT

private slots:
	void emptyReturnsNoParts();
	void proseOnlyKeepsTextVerbatim();

	void singleCodeBlock();
	void proseAroundCodeIsTrimmed();
	void unclosedFenceKeepsTail();
	void multipleCodeBlocks();
	void fenceLanguageIsTrimmed();
	void codeWithoutLanguageStillHasHtml();
};
