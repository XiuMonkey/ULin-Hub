#include "TestMarkdownSegmenter.h"

#include "common/util/MarkdownSegmenter.h"

#include <QTest>
#include <QVariantList>
#include <QVariantMap>

namespace
{
QVariantMap partAt(const QVariantList& parts, int index)
{
	return parts.at(index).toMap();
}

QString kindAt(const QVariantList& parts, int index)
{
	return partAt(parts, index).value(QStringLiteral("kind")).toString();
}
} // namespace

void TestMarkdownSegmenter::emptyReturnsNoParts()
{
	QVERIFY(MarkdownSegmenter::split(QString()).isEmpty());
}

void TestMarkdownSegmenter::proseOnlyKeepsTextVerbatim()
{
	// 没有围栏时走快路径：整段原样返回，一个字符都不该动。
	const QString markdown = QStringLiteral("\n\n第一段\n第二段\n\n");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 1);
	QCOMPARE(kindAt(parts, 0), QStringLiteral("prose"));
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("text")).toString(), markdown);
}

void TestMarkdownSegmenter::singleCodeBlock()
{
	const QString markdown = QStringLiteral("```cpp\nint x = 1;\n```");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 1);
	QCOMPARE(kindAt(parts, 0), QStringLiteral("code"));
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("language")).toString(), QStringLiteral("cpp"));
	// 代码正文不含围栏本身。
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("text")).toString(), QStringLiteral("int x = 1;"));
}

void TestMarkdownSegmenter::proseAroundCodeIsTrimmed()
{
	const QString markdown = QStringLiteral("前文\n\n```\ncode\n```\n\n后文");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 3);
	QCOMPARE(kindAt(parts, 0), QStringLiteral("prose"));
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("text")).toString(), QStringLiteral("前文"));
	QCOMPARE(kindAt(parts, 1), QStringLiteral("code"));
	QCOMPARE(partAt(parts, 1).value(QStringLiteral("text")).toString(), QStringLiteral("code"));
	QCOMPARE(kindAt(parts, 2), QStringLiteral("prose"));
	QCOMPARE(partAt(parts, 2).value(QStringLiteral("text")).toString(), QStringLiteral("后文"));
}

void TestMarkdownSegmenter::unclosedFenceKeepsTail()
{
	// 流式输出中间态：围栏开了还没闭合，尾部必须仍然按代码块渲染。
	const QVariantList parts = MarkdownSegmenter::split(QStringLiteral("```cpp\nint x"));

	QCOMPARE(parts.size(), 1);
	QCOMPARE(kindAt(parts, 0), QStringLiteral("code"));
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("language")).toString(), QStringLiteral("cpp"));
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("text")).toString(), QStringLiteral("int x"));
}

void TestMarkdownSegmenter::multipleCodeBlocks()
{
	const QString markdown = QStringLiteral("```cpp\na\n```\n中间\n```js\nb\n```");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 3);
	QCOMPARE(kindAt(parts, 0), QStringLiteral("code"));
	QCOMPARE(kindAt(parts, 1), QStringLiteral("prose"));
	QCOMPARE(partAt(parts, 1).value(QStringLiteral("text")).toString(), QStringLiteral("中间"));
	QCOMPARE(kindAt(parts, 2), QStringLiteral("code"));
	QCOMPARE(partAt(parts, 2).value(QStringLiteral("language")).toString(), QStringLiteral("js"));
}

void TestMarkdownSegmenter::fenceLanguageIsTrimmed()
{
	const QString markdown = QStringLiteral("```  python  \nprint(1)\n```");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 1);
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("language")).toString(), QStringLiteral("python"));
}

void TestMarkdownSegmenter::codeWithoutLanguageStillHasHtml()
{
	// 没有语言标注时也必须有 html：QML 侧只认 html 字段，空了就是一片白。
	const QString markdown = QStringLiteral("```\nplain <tag> & text\n```");
	const QVariantList parts = MarkdownSegmenter::split(markdown);

	QCOMPARE(parts.size(), 1);
	QVERIFY(!partAt(parts, 0).value(QStringLiteral("html")).toString().isEmpty());
	QCOMPARE(partAt(parts, 0).value(QStringLiteral("text")).toString(),
		QStringLiteral("plain <tag> & text"));
}
