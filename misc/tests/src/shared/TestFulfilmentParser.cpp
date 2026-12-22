#include "TestFulfilmentParser.h"

#include "common/agent/ulincore/intent/resolve/FulfilmentParser.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

using UlinCore::IntentFulfilmentRequest;
using UlinCore::IntentFulfilmentParser;
using UlinCore::FulfilmentKind;

void TestFulfilmentParser::plainTextFallsBackToPrompt()
{
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("给这个函数加注释"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Prompt);
	QCOMPARE(fulfilment.promptText, QStringLiteral("给这个函数加注释"));
	QCOMPARE(fulfilment.rawText, QStringLiteral("给这个函数加注释"));
}

void TestFulfilmentParser::slashItAloneIsEmptyPrompt()
{
	// 只有 `/it` 没有正文：按空提示词处理（不是错误），交给上层决定是否忽略。
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/it"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Prompt);
	QVERIFY(fulfilment.promptText.isEmpty());
}

void TestFulfilmentParser::slashPrefixWithoutBoundaryIsPrompt()
{
	// `/itx` 是普通文本：`/it` 必须跟空白、`{` 或 `->` 才算命令。
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/itx 不是命令"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Prompt);
	QCOMPARE(fulfilment.promptText, QStringLiteral("/itx 不是命令"));
}

void TestFulfilmentParser::intentNameOnly()
{
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/it weather"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.intentName, QStringLiteral("weather"));
	QVERIFY(fulfilment.args.isEmpty());
	QCOMPARE(fulfilment.promptText, QStringLiteral("weather"));
}

void TestFulfilmentParser::intentNameTerminatedByBrace()
{
	// 名字与参数之间可以没有空格：`{` 本身就是终止符。
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/it foo{a:1}"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.intentName, QStringLiteral("foo"));
	QCOMPARE(fulfilment.args.value(QStringLiteral("a")).toInt(), 1);
}

void TestFulfilmentParser::argumentsWithColonSyntax()
{
	const QString raw = QStringLiteral(R"(/it weather {city:"Paris", days:3, exact:true, note:null})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.intentName, QStringLiteral("weather"));
	QCOMPARE(fulfilment.args.value(QStringLiteral("city")).toString(), QStringLiteral("Paris"));
	QCOMPARE(fulfilment.args.value(QStringLiteral("days")).toInt(), 3);
	QCOMPARE(fulfilment.args.value(QStringLiteral("exact")).toBool(), true);
	QVERIFY(fulfilment.args.value(QStringLiteral("note")).isNull());
}

void TestFulfilmentParser::argumentsWithQuotedKeys()
{
	// 键也可以带引号；值里的逗号不能把参数切开。
	const QString raw = QStringLiteral(R"(/it foo { "a b": 1, "q": "x,y" })");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.args.value(QStringLiteral("a b")).toInt(), 1);
	QCOMPARE(fulfilment.args.value(QStringLiteral("q")).toString(), QStringLiteral("x,y"));
}

void TestFulfilmentParser::argumentsKeepNestedBracesInString()
{
	// 字符串里的 `{}` 不参与配对，否则参数块会被提前截断。
	const QString raw = QStringLiteral(R"(/it foo {q:"{a}"})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.args.value(QStringLiteral("q")).toString(), QStringLiteral("{a}"));
}

void TestFulfilmentParser::unterminatedArgumentsReportError()
{
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/it foo {a:1"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Error);
	QVERIFY2(fulfilment.error.contains(QStringLiteral("unterminated argument block")),
		qPrintable(fulfilment.error));
}

void TestFulfilmentParser::tagsAreReadCaseInsensitive()
{
	// 协议里 tags / Intent 的键大小写不敏感（模型生成时两种都出现过）。
	const QString raw = QStringLiteral(R"(/it foo -> {Tags:["asPrompt","save"]})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.tags, QStringList({ QStringLiteral("asPrompt"), QStringLiteral("save") }));
	QVERIFY(fulfilment.asPrompt());
	QVERIFY(fulfilment.save());
}

void TestFulfilmentParser::callerAgentIsKept()
{
	const QString raw = QStringLiteral(R"(/it foo -> {caller:"agent"})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasCaller);
	QCOMPARE(fulfilment.caller, QStringLiteral("agent"));
}

void TestFulfilmentParser::callerMustBeString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {caller:1})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Error);
	QVERIFY2(fulfilment.error.contains(QStringLiteral("caller must be a string")),
		qPrintable(fulfilment.error));
}

void TestFulfilmentParser::generationModeString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {generationMode:"snapshot"})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasGenerationMode);
	QCOMPARE(fulfilment.generationMode, QStringLiteral("snapshot"));
	QVERIFY(fulfilment.generationRules.isEmpty());
}

void TestFulfilmentParser::generationModeRulesObject()
{
	// 对象形态是规则本身；generationMode 保持默认档位，规则单独带出去。
	const QString raw = QStringLiteral(R"(/it foo -> {generationMode:{"allowBareLiterals":false}})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasGenerationMode);
	QCOMPARE(fulfilment.generationMode, QStringLiteral("ruleDependent"));
	QCOMPARE(fulfilment.generationRules.value(QStringLiteral("allowBareLiterals")).toBool(true), false);
}

void TestFulfilmentParser::promptOverrideString()
{
	const QString raw = QStringLiteral(R"(/it foo -> {prompt:"写一段说明"})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasPromptOverride);
	QCOMPARE(fulfilment.promptOverride.toString(), QStringLiteral("写一段说明"));
}

void TestFulfilmentParser::promptOverrideArrayTemplate()
{
	const QString raw = QStringLiteral(R"(/it foo -> {prompt:["A",{"$ref":"inputs.x"}]})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasPromptOverride);
	QVERIFY(fulfilment.promptOverride.isArray());
	QCOMPARE(fulfilment.promptOverride.toArray().size(), 2);
}

void TestFulfilmentParser::definitionIsParsed()
{
	// 定义块的值必须是合法 JSON（键带引号），外层元数据的键不用。
	const QString raw = QStringLiteral(R"(/it foo -> {Intent:{"name":"bar","prompt":"do it"}})");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QVERIFY(fulfilment.hasDefinition);
	QCOMPARE(fulfilment.definition.name, QStringLiteral("bar"));
	QCOMPARE(fulfilment.definition.prompt.toString(), QStringLiteral("do it"));
}

void TestFulfilmentParser::arrowWithoutBraceReportsError()
{
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(QStringLiteral("/it foo -> bar"));

	QVERIFY(fulfilment.kind == FulfilmentKind::Error);
	QVERIFY2(fulfilment.error.contains(QStringLiteral("expected '{' after '->'")),
		qPrintable(fulfilment.error));
}

void TestFulfilmentParser::textAfterMetadataBecomesPromptFallback()
{
	// 元数据之后剩下的正文是“未知 intent 时”的提示词兜底。
	const QString raw = QStringLiteral(R"(/it foo -> {tags:["asPrompt"]} 补充说明)");
	const IntentFulfilmentRequest fulfilment = IntentFulfilmentParser::parse(raw);

	QVERIFY(fulfilment.kind == FulfilmentKind::Intent);
	QCOMPARE(fulfilment.promptText, QStringLiteral("补充说明"));
}
