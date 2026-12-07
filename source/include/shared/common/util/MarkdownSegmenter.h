#pragma once

// 用 Qt 6 的 md4c 解析成 QTextDocument 并按 DSH 规格排版；MarkdownBody.qml 持有它并增量插入 fragment。
// split 按代码围栏切 prose/code：拖选可跨段落/表格但不能跨进代码块；colors 键为 text/secondary/link。

#include <QString>
#include <QTextDocumentFragment>
#include <QVariantList>
#include <QVariantMap>

namespace MarkdownSegmenter
{
	// 启动期装载 highlight-rules.json；缺失不报错，仅旧 CodeBlock 调用点用。
	void ensureHighlightRulesLoaded();

	QVariantList split(const QString& markdown);

	// 流式插入 fragment 后重压块级间距：标题下边距等不会被 insertFragment 稳定保留。
	void restyleBlocks(QTextDocument& document, const QVariantMap& colors);

	QTextDocumentFragment renderFragment(const QString& markdown, const QVariantMap& colors);
}
