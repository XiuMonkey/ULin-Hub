#include "TestInvocationParser.h"

#include "common/agent/ulincore/intent/resolve/InvocationParser.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using UlinCore::IntentInvocation;
using UlinCore::IntentInvocationParser;
using UlinCore::InvocationKind;

void TestInvocationParser::plainTextFallsBackToPrompt()
{
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("给这个函数加注释"));

	QVERIFY(invocation.kind == InvocationKind::Prompt);
	QCOMPARE(invocation.promptText, QStringLiteral("给这个函数加注释"));
	QCOMPARE(invocation.rawText, QStringLiteral("给这个函数加注释"));
}

void TestInvocationParser::slashItAloneIsEmptyPrompt()
{
	// 只有 `/it` 没有正文：按空提示词处理（不是错误），交给上层决定是否忽略。
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/it"));

	QVERIFY(invocation.kind == InvocationKind::Prompt);
	QVERIFY(invocation.promptText.isEmpty());
}

void TestInvocationParser::slashPrefixWithoutBoundaryIsPrompt()
{
	// `/itx` 是普通文本：`/it` 必须跟空白、`{` 或 `->` 才算命令。
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/itx 不是命令"));

	QVERIFY(invocation.kind == InvocationKind::Prompt);
	QCOMPARE(invocation.promptText, QStringLiteral("/itx 不是命令"));
}

void TestInvocationParser::intentNameOnly()
{
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/it weather"));

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.intentName, QStringLiteral("weather"));
	QVERIFY(invocation.args.isEmpty());
	QCOMPARE(invocation.promptText, QStringLiteral("weather"));
}

void TestInvocationParser::intentNameTerminatedByBrace()
{
	// 名字与参数之间可以没有空格：`{` 本身就是终止符。
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/it foo{a:1}"));

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.intentName, QStringLiteral("foo"));
	QCOMPARE(invocation.args.value(QStringLiteral("a")).toInt(), 1);
}

void TestInvocationParser::argumentsWithColonSyntax()
{
	const QString raw = QStringLiteral(R"(/it weather {city:"Paris", days:3, exact:true, note:null})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.intentName, QStringLiteral("weather"));
	QCOMPARE(invocation.args.value(QStringLiteral("city")).toString(), QStringLiteral("Paris"));
	QCOMPARE(invocation.args.value(QStringLiteral("days")).toInt(), 3);
	QCOMPARE(invocation.args.value(QStringLiteral("exact")).toBool(), true);
	QVERIFY(invocation.args.value(QStringLiteral("note")).isNull());
}

void TestInvocationParser::argumentsWithQuotedKeys()
{
	// 键也可以带引号；值里的逗号不能把参数切开。
	const QString raw = QStringLiteral(R"(/it foo { "a b": 1, "q": "x,y" })");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.args.value(QStringLiteral("a b")).toInt(), 1);
	QCOMPARE(invocation.args.value(QStringLiteral("q")).toString(), QStringLiteral("x,y"));
}

void TestInvocationParser::argumentsKeepNestedBracesInString()
{
	// 字符串里的 `{}` 不参与配对，否则参数块会被提前截断。
	const QString raw = QStringLiteral(R"(/it foo {q:"{a}"})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.args.value(QStringLiteral("q")).toString(), QStringLiteral("{a}"));
}

void TestInvocationParser::unterminatedArgumentsReportError()
{
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/it foo {a:1"));

	QVERIFY(invocation.kind == InvocationKind::Error);
	QVERIFY2(invocation.error.contains(QStringLiteral("unterminated argument block")),
		qPrintable(invocation.error));
}

void TestInvocationParser::tagsAreReadCaseInsensitive()
{
	// 协议里 tags / Intent 的键大小写不敏感（模型生成时两种都出现过）。
	const QString raw = QStringLiteral(R"(/it foo -> {Tags:["asPrompt","save"]})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.tags, QStringList({ QStringLiteral("asPrompt"), QStringLiteral("save") }));
	QVERIFY(invocation.asPrompt());
	QVERIFY(invocation.save());
}

void TestInvocationParser::callerAgentIsKept()
{
	const QString raw = QStringLiteral(R"(/it foo -> {caller:"agent"})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasCaller);
	QCOMPARE(invocation.caller, QStringLiteral("agent"));
}

void TestInvocationParser::callerMustBeString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {caller:1})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Error);
	QVERIFY2(invocation.error.contains(QStringLiteral("caller must be a string")),
		qPrintable(invocation.error));
}

void TestInvocationParser::generationModeString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {generationMode:"snapshot"})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasGenerationMode);
	QCOMPARE(invocation.generationMode, QStringLiteral("snapshot"));
	QVERIFY(invocation.generationRules.isEmpty());
}

void TestInvocationParser::generationModeRulesObject()
{
	// 对象形态是规则本身；generationMode 保持默认档位，规则单独带出去。
	const QString raw = QStringLiteral(R"(/it foo -> {generationMode:{"allowBareLiterals":false}})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasGenerationMode);
	QCOMPARE(invocation.generationMode, QStringLiteral("ruleDependent"));
	QCOMPARE(invocation.generationRules.value(QStringLiteral("allowBareLiterals")).toBool(true), false);
}

void TestInvocationParser::promptOverrideString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {prompt:"写一段说明"})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasPromptOverride);
	QCOMPARE(invocation.promptOverride.toString(), QStringLiteral("写一段说明"));
}

void TestInvocationParser::promptOverrideArrayTemplate()
{
	const QString raw = QStringLiteral(R"(/it foo -> {prompt:["A",{"$ref":"inputs.x"}]})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasPromptOverride);
	QVERIFY(invocation.promptOverride.isArray());
	QCOMPARE(invocation.promptOverride.toArray().size(), 2);
}

void TestInvocationParser::definitionIsParsed()
{
	// 定义块的值必须是合法 JSON（键带引号），外层元数据的键不用。
	const QString raw = QStringLiteral(R"(/it foo -> {Intent:{"name":"bar","prompt":"do it"}})");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QVERIFY(invocation.hasDefinition);
	QCOMPARE(invocation.definition.name, QStringLiteral("bar"));
	QCOMPARE(invocation.definition.prompt.toString(), QStringLiteral("do it"));
}

void TestInvocationParser::arrowWithoutBraceReportsError()
{
	const IntentInvocation invocation = IntentInvocationParser::parse(QStringLiteral("/it foo -> bar"));

	QVERIFY(invocation.kind == InvocationKind::Error);
	QVERIFY2(invocation.error.contains(QStringLiteral("expected '{' after '->'")),
		qPrintable(invocation.error));
}

void TestInvocationParser::textAfterMetadataBecomesPromptFallback()
{
	// 元数据之后剩下的正文是“未知 intent 时”的提示词兜底。
	const QString raw = QStringLiteral(R"(/it foo -> {tags:["asPrompt"]} 补充说明)");
	const IntentInvocation invocation = IntentInvocationParser::parse(raw);

	QVERIFY(invocation.kind == InvocationKind::Intent);
	QCOMPARE(invocation.promptText, QStringLiteral("补充说明"));
}
