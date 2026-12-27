#include "TestUlinCoreFiller.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"

#include <QFile>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

using namespace UlinCore;

namespace
{
IntentCall tool(const QString& name, const QJsonObject& args = {}, const QJsonObject& meta = {})
{
	IntentCall call;
	call.name = name;
	call.arguments = args;
	call.metadata = meta;
	return call;
}

IntentCall submit(QJsonValue value, QString name = "answer")
{
	const QJsonObject item{{"name", name}, {"value", value}};
	return tool("null", {}, {{"caller", "filler"}, {"defVar", QJsonArray{item}}});
}

class Script : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;
	QList<QList<IntentCall>> responses;
	ModelCallbacks pending;
	std::function<void()> onPending;

	QString name() const override { return "script"; }
	void cancel() override {}
	void start(const ModelRequest& request, const ModelCallbacks& callbacks) override
	{
		requests.append(request);
		if (responses.isEmpty()) {
			pending = callbacks;
			if (onPending)
				onPending();
			return;
		}
		const auto calls = responses.takeFirst();
		callbacks.onComplete(calls, calls.isEmpty() ? "plain text" : "", {}, Usage{2, 1}, "stop");
	}
};

struct Scenario
{
	QTemporaryDir workspace;
	UlinCoreKernel kernel;
	std::shared_ptr<Script> script = std::make_shared<Script>();

	explicit Scenario(QString type = "string", int maxSteps = 12)
	{
		kernel.setModel(script);
		auto options = kernel.options();
		options.toolThreads = 1;
		options.maxSteps = maxSteps;
		options.intentContext.workspaceRoot = workspace.path();
		options.intentContext.allowWrites = true;
		kernel.setOptions(options);
		auto data = QJsonDocument::fromJson(R"({
			"name":"report","chain":[[
				{"id":"reason","intent":"null","metadata":{"caller":"chain","defVar":[
					{"name":"answer","type":"TYPE","description":"Find the answer","source":{"kind":"reasoning"}}
				]}},
				{"id":"show","intent":"output","metadata":{"caller":"chain"},
				 "arguments":{"template":["value=",{"$ref":"variables.answer"}]}}
			]]
		})").object();
		auto report = Intent::fromJson(data);
		auto& meta = report.chain.branches.first().steps.first().metadata;
		auto target = meta["defVar"].toArray().first().toObject();
		target["type"] = type;
		meta["defVar"] = QJsonArray{target};
		kernel.intents().add(report);
	}

	TurnResult run(QString input = "/it report {}")
	{
		QSignalSpy done(&kernel, &UlinCoreKernel::turnFinished);
		QTimer deadline;
		deadline.setSingleShot(true);
		QObject::connect(&deadline, &QTimer::timeout, &kernel, &UlinCoreKernel::cancel);
		deadline.start(4000);
		kernel.run(input);
		if (done.isEmpty() && !done.wait(5000))
			return {};
		return done.first().first().value<TurnResult>();
	}
};
} // namespace

void TestUlinCoreFiller::investigateAndFill()
{
	Scenario s("string", 2);
	QFile file(s.workspace.filePath("note.txt"));
	QVERIFY(file.open(QIODevice::WriteOnly));
	file.write("evidence42");
	file.close();
	s.kernel.intents().add(Intent::fromJson(QJsonDocument::fromJson(R"({
		"name":"lookup","chain":[[{"id":"read","intent":"read_file","arguments":{"path":"note.txt"}}]]
	})").object()));
	s.script->responses = {
		{tool("read_file", {{"path", "note.txt"}}), tool("intent", {{"name","lookup"},{"arguments",QJsonObject{}}})},
		{submit("42")}
	};
	const auto result = s.run();
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, "value=42");
	QCOMPARE(result.steps, 2);
	QCOMPARE(result.usage.promptTokens, 4);
	QCOMPARE(s.script->requests.size(), 2);
	const auto& request = s.script->requests.last();
	const auto& messages = request.messages;
	QCOMPARE(messages.size(), 4);
	for (int i = 0; i < 2; ++i) {
		const auto& reply = messages.at(i + 2);
		QCOMPARE(reply.intentCallId, messages.at(1).intentCalls.at(i).id);
		QVERIFY2(reply.text.contains("evidence42"), qPrintable(reply.text));
	}
	for (const auto& msg : s.kernel.session()->messages())
		QVERIFY(!msg.text.contains("evidence42"));

	QJsonObject schemas;
	for (const auto& entry : Protocol::encodeToolSchemas(request.tools, request.fullToolMetadata)) {
		const auto fn = entry.toObject()["function"].toObject();
		const auto props = fn["parameters"].toObject()["properties"].toObject();
		QVERIFY(!props.contains("stepId"));
		schemas[fn["name"].toString()] = props["__ulincore_meta"].toObject()["properties"];
	}
	QVERIFY(schemas.contains("lookup") && schemas.contains("intent") && schemas.contains("read_file"));
	QVERIFY(!schemas.contains("write_file") && !schemas.contains("terminal") && !schemas.contains("report"));
	QVERIFY(!schemas["lookup"].toObject().contains("defVar"));
	const auto item = schemas["null"].toObject()["defVar"].toObject()["items"].toObject();
	QCOMPARE(item["required"].toArray(), (QJsonArray{"name","value"}));
	QCOMPARE(item["properties"].toObject()["value"].toObject()["type"].toString(), "string");
}

void TestUlinCoreFiller::reasoningOnNonNullStepUsesFiller()
{
	Scenario s;
	QFile file(s.workspace.filePath("note.txt"));
	QVERIFY(file.open(QIODevice::WriteOnly));
	file.write("RAW-STEP-CONTENT");
	file.close();
	s.kernel.intents().add(Intent::fromJson(QJsonDocument::fromJson(R"({
		"name":"report_read",
		"parameters":[{"name":"path","type":"string"}],
		"chain":[[
			{"id":"read","intent":"read_file",
			 "arguments":{"path":{"$ref":"inputs.path"}},
			 "metadata":{"caller":"chain","defVar":[
				{"name":"derived","type":"string",
				 "description":"Infer the meaningful text from the source step result.",
				 "source":{"kind":"reasoning"}}
			 ]}},
			{"id":"show","intent":"output","metadata":{"caller":"chain"},
			 "arguments":{"template":["derived=",{"$ref":"variables.derived"}]}}
		]]
	})").object()));
	s.script->responses = { {submit("INFERRED-FROM-EVIDENCE", "derived")} };
	const TurnResult result = s.run(QStringLiteral(R"(/it report_read {path:"note.txt"})"));
	QVERIFY2(result.ok, qPrintable(result.error));

	// reasoning 变量挂在非 null 的 read 步骤上，也不能被回退成 steps.read 的结果文本。
	QCOMPARE(result.finalText, QStringLiteral("derived=INFERRED-FROM-EVIDENCE"));
	QCOMPARE(s.script->requests.size(), 1);
	const ModelRequest& fill = s.script->requests.first();
	QVERIFY(fill.systemPrompt.contains(QStringLiteral("\"kind\":\"reasoning\"")));
	QVERIFY(fill.systemPrompt.contains(QStringLiteral("\"step\":\"read\"")));
	QVERIFY(fill.systemPrompt.contains(QStringLiteral("RAW-STEP-CONTENT")));
}

void TestUlinCoreFiller::rejectUnauthorizedCalls()
{
	Scenario s;
	s.kernel.setHiddenIntents({"list_dir"});
	Intent alias;
	alias.name = "modify";
	alias.executor = "builtin.write_file";
	s.kernel.intents().add(alias);
	s.kernel.intents().add(Intent::fromJson(QJsonDocument::fromJson(R"({
		"name":"wrapped","chain":[[{"id":"write","intent":"modify","arguments":{"path":"x","content":"bad"}}]]
	})").object()));
	s.script->responses = {{
		tool("intent", {{"name","wrapped"},{"arguments",QJsonObject{}}}),
		tool("modify", {{"path","x"},{"content","bad"}}),
		tool("list_dir"), tool("report"), tool("ask"),
		tool("read_file", {{"path","x"}}, {{"caller","agent"}}),
		tool("search_text", {{"query","x"}}, {{"tags",QJsonArray{"save"}}}),
		tool("read_file", {{"path","../x"}})
	}, {submit("fallback")}};
	const auto result = s.run();
	QVERIFY(result.ok);
	QVERIFY(!QFile::exists(s.workspace.filePath("x")));
	const auto& messages = s.script->requests.last().messages;
	QCOMPARE(messages.size(), 10);
	for (int i = 2; i < messages.size(); ++i)
		QVERIFY2(messages.at(i).isError, qPrintable(messages.at(i).text));
	QVERIFY(messages.last().text.contains("escapes workspace"));
}

void TestUlinCoreFiller::restrictCallerAndCapabilities()
{
	Scenario s;
	auto& store = s.kernel.intents();
	const UlinCoreIntentPlanner restricted(&store, {"list_dir"});
	IntentFulfilmentRequest fulfilment;
	fulfilment.hasCaller = true;
	fulfilment.caller = "filler";
	fulfilment.intentName = "read_file";
	const auto read = store.find(fulfilment.intentName);
	QString error;
	QVERIFY(!UlinCoreIntentPlanner::validateFulfilment(fulfilment, &error));
	for (auto source : {FulfilmentSource::UserText, FulfilmentSource::Agent, FulfilmentSource::Chain})
		QVERIFY(!restricted.planFulfilment(fulfilment, read, source).error.isEmpty());
	QVERIFY(restricted.planFulfilment(fulfilment, read, FulfilmentSource::Filler).error.isEmpty());

	Intent alias;
	alias.name = "alias";
	alias.executor = "builtin.list_dir";
	QVERIFY(!restricted.canInvestigate(alias));
	alias.executor = "builtin.js";
	QVERIFY(!restricted.canInvestigate(alias));
	const UlinCoreIntentPlanner withJs(&store, {}, true);
	QVERIFY(withJs.canInvestigate(alias));
	alias.executor = "builtin.terminal";
	QVERIFY(!withJs.canInvestigate(alias));

	Intent branched;
	branched.name = QStringLiteral("branchedInvestigate");
	ChainBranch allowedBranch;
	ChainStep readStep;
	readStep.id = QStringLiteral("read");
	readStep.intent = QStringLiteral("read_file");
	allowedBranch.steps.append(readStep);
	ChainBranch forbiddenBranch;
	ChainStep writeStep;
	writeStep.id = QStringLiteral("write");
	writeStep.intent = QStringLiteral("write_file");
	forbiddenBranch.steps.append(writeStep);
	branched.chain.branches = { allowedBranch, forbiddenBranch };
	store.add(branched);
	// 任一分支包含未授权操作，整条链都不能用于 filler 调查。
	QVERIFY(!restricted.canInvestigate(branched));
	QVERIFY(!withJs.canInvestigate(branched));
}

void TestUlinCoreFiller::requireOneTypedAssignment()
{
	Scenario s;
	auto missing = submit(QJsonValue(QJsonValue::Undefined));
	auto duplicate = submit("a");
	auto defs = duplicate.metadata["defVar"].toArray();
	defs.append(defs.first());
	duplicate.metadata["defVar"] = defs;
	auto forged = submit("bad");
	forged.metadata["caller"] = "agent";
	s.script->responses = {{}, {missing}, {submit("bad","other")}, {duplicate}, {forged},
		{submit("a"),submit("b")}, {tool("list_dir"),submit("bad")}, {submit(5)}, {submit("correct")}};
	const auto result = s.run();
	QVERIFY(result.ok);
	QCOMPARE(result.finalText, "value=correct");
	QCOMPARE(s.script->requests.size(), 9);
}

void TestUlinCoreFiller::successiveVariables()
{
	Scenario s;
	auto report = s.kernel.intents().find("report");
	auto& meta = report.chain.branches.first().steps.first().metadata;
	auto defs = meta["defVar"].toArray();
	auto first = defs.first().toObject();
	first["name"] = "quantity";
	first["type"] = "integer";
	defs.prepend(first);
	meta["defVar"] = defs;
	s.kernel.intents().add(report);

	s.script->responses = {{tool("list_dir")}, {submit(1.5, "quantity")}, {submit(3, "quantity")}, {submit("three")}};
	const auto result = s.run();
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, "value=three");
	QCOMPARE(s.script->requests.size(), 4);
	const auto& last = s.script->requests.last();
	QCOMPARE(last.messages.size(), 1);
	const auto context = last.systemPrompt.trimmed().section('\n', -1).toUtf8();
	const auto evidence = QJsonDocument::fromJson(context);
	QVERIFY(evidence.isObject());
	QCOMPARE(evidence.object()["variables"].toObject()["quantity"].toInt(), 3);
}

void TestUlinCoreFiller::falseyValues_data()
{
	QTest::addColumn<QString>("type");
	QTest::addColumn<QJsonValue>("value");
	QTest::addColumn<QString>("display");
	QTest::newRow("false") << QString("boolean") << QJsonValue(false) << QString("false");
	QTest::newRow("zero") << QString("number") << QJsonValue(0) << QString("0");
	QTest::newRow("empty") << QString("string") << QJsonValue("") << QString("");
	QTest::newRow("null") << QString("null") << QJsonValue(QJsonValue::Null) << QString("");
	QTest::newRow("array") << QString("array") << QJsonValue(QJsonArray{1}) << QString("[1]");
	QTest::newRow("object") << QString("object") << QJsonValue(QJsonObject{{"a",1}}) << QString("{\"a\":1}");
}

void TestUlinCoreFiller::falseyValues()
{
	QFETCH(QString, type);
	QFETCH(QJsonValue, value);
	QFETCH(QString, display);
	Scenario s(type, 1);
	s.script->responses = {{submit(value)}};
	const auto result = s.run();
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, "value=" + display);
}

void TestUlinCoreFiller::cancellationAndBudget()
{
	Scenario s("string", 1);
	s.script->responses = {{}};
	const auto failure = s.run();
	QVERIFY(!failure.ok && failure.error.contains("limit"));
	s.script->onPending = [&s] { QTimer::singleShot(0, &s.kernel, &UlinCoreKernel::cancel); };
	QVERIFY(s.run().cancelled);
	QVERIFY(s.script->pending.onComplete);
	s.script->pending.onComplete({submit("late")}, {}, {}, {}, "stop");
	s.script->responses = {{submit("fresh")}};
	QCOMPARE(s.run().finalText, "value=fresh");
}

void TestUlinCoreFiller::agentCanReuseChain()
{
	Scenario s;
	s.script->responses = {{tool("report")}, {submit("nested")}, {}};
	const auto result = s.run("run report");
	QVERIFY(result.ok);
	QCOMPARE(s.script->requests.size(), 3);
	QVERIFY(s.script->requests.last().messages.last().text.contains("value=nested"));
}
