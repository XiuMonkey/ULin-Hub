#include "TestUlinCoreTurn.h"

#include "common/agent/ulincore/core/Journal.h"
#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/core/Session.h"
#include "common/agent/ulincore/model/Model.h"

#include <QDir>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace UlinCore;

namespace
{
class ControlledModel : public UlinCoreModel
{
public:
	ModelCallbacks pending;
	QList<ModelRequest> requests;

	QString name() const override { return "controlled"; }
	void start(const ModelRequest& request, const ModelCallbacks& callbacks) override
	{
		requests.append(request);
		pending = callbacks;
	}
	void cancel() override
	{
		if (pending.onError)
			pending.onError("cancel callback");
	}
	void reply(const QString& text, const QList<IntentCall>& calls = {})
	{
		const auto callbacks = pending;
		pending = {};
		callbacks.onComplete(calls, text, {}, Usage{7, 3}, "stop");
	}
};

struct TurnFixture
{
	QTemporaryDir dir;
	UlinCoreKernel kernel;
	std::shared_ptr<ControlledModel> model = std::make_shared<ControlledModel>();
	QSignalSpy starts{&kernel, &UlinCoreKernel::turnStarted};
	QSignalSpy ends{&kernel, &UlinCoreKernel::turnFinished};
	QSignalSpy errors{&kernel, &UlinCoreKernel::errorOccurred};
	QSignalSpy tools{&kernel, &UlinCoreKernel::intentFulfilmentStarted};

	TurnFixture()
	{
		kernel.setModel(model);
		kernel.setIntentsPath(dir.filePath("intents.json"));
		kernel.setJournalPath(dir.filePath("journal.jsonl"));
	}
	TurnResult last() const { return ends.last().first().value<TurnResult>(); }
};

const auto saveOld = QStringLiteral(R"(/it note {} -> {tags:["save","defineOnly"],Intent:{"name":"note","prompt":"old"}})");
const auto saveNew = QStringLiteral(R"(/it note {} -> {tags:["save","defineOnly"],Intent:{"name":"note","prompt":"new"}})");
const auto authorOnly = QStringLiteral(R"(/it draft {} -> {tags:["save","rawGen","generateOnly"],generationMode:"agentDependent",prompt:"draft"})");
} // namespace

void TestUlinCoreTurn::synchronousRoutes()
{
	TurnFixture f;
	const QStringList requests{
		saveOld,
		"/it note {} -> {tags:[\"getDef\"]}",
		"/it unknown {} -> {tags:[\"getDef\"]}",
		"/it note {} -> {tags:[\"getDef\",\"asPrompt\"]}",
		R"(/it bad {} -> {tags:["save","defineOnly"],Intent:{"chain":[[{"id":"first","intent":"output","arguments":{"template":[{"$ref":"steps.future.content"}]}}]]}})",
		"/it read_file {}",
		"/it missing {}",
		""
	};
	for (int i = 0; i < requests.size(); ++i) {
		f.kernel.run(requests[i]);
		QCOMPARE(f.starts.size(), i + 1);
		QCOMPARE(f.ends.size(), i + 1);
		QVERIFY(!f.kernel.running());
		QVERIFY2(f.last().ok == (i < 2), qPrintable(requests[i] + " " + f.last().error));
		if (i == 4)
			QVERIFY(f.last().error.contains("not prior"));
		if (i == 0)
			QVERIFY(f.last().finalText.contains("saved"));
		if (i >= 2)
			QVERIFY(!f.last().error.isEmpty());
	}
	QCOMPARE(f.errors.count(), requests.size() - 2);
	QVERIFY(f.tools.isEmpty());
	QVERIFY(f.model->requests.isEmpty());
	QStringList ids;
	for (const auto& entry : f.kernel.journal()->readAll()) {
		const QString type = entry["type"].toString();
		if (type == "turn/start" || type == "turn/end") {
			QCOMPARE(type, ids.size() % 2 == 0 ? QString("turn/start") : QString("turn/end"));
			QCOMPARE(entry["turnId"].toString(), f.starts[ids.size() / 2][0].toString());
			ids.append(entry["turnId"].toString());
		}
	}
	QCOMPARE(ids.size(), requests.size() * 2);
}

void TestUlinCoreTurn::persistentReplacement()
{
	TurnFixture f;
	f.kernel.run(saveOld);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	// 保留原文件，用同名目录让 QSaveFile 打开失败，即使测试进程有管理员权限也可复现。
	QDir dir(f.dir.path());
	QVERIFY(dir.rename("intents.json", "original.json"));
	QVERIFY(dir.mkdir("intents.json"));
	f.kernel.run(saveNew);
	QCOMPARE(f.ends.count(), 2);
	QVERIFY(!f.last().ok);
	QVERIFY(f.last().error.contains("intent store"));
	QCOMPARE(f.kernel.intents().find("note").prompt.toString(), QString("old"));
	QVERIFY(dir.rmdir("intents.json"));
	QVERIFY(dir.rename("original.json", "intents.json"));
	UlinCoreKernel reopened;
	reopened.setIntentsPath(dir.filePath("intents.json"));
	QCOMPARE(reopened.intents().find("note").prompt.toString(), QString("old"));
	f.kernel.run(saveNew);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	reopened.setIntentsPath(dir.filePath("intents.json"));
	QCOMPARE(reopened.intents().find("note").prompt.toString(), QString("new"));
}

void TestUlinCoreTurn::failedSaveSkipsExecution()
{
	TurnFixture f;
	f.kernel.setIntentsPath({});
	f.kernel.run(R"(/it publish {} -> {tags:["save"],Intent:{"name":"publish","executor":"builtin.output"}})");
	QCOMPARE(f.ends.size(), 1);
	QVERIFY(!f.last().ok);
	QVERIFY2(f.last().error.contains("store path"), qPrintable(f.last().error));
	QVERIFY(!f.kernel.intents().contains("publish"));
	QVERIFY(f.tools.isEmpty());
	f.kernel.run(R"(/it local {} -> {Intent:{"name":"local","executor":"builtin.output"}})");
	QTRY_COMPARE(f.ends.count(), 2);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	QCOMPARE(f.tools.count(), 1);
}

void TestUlinCoreTurn::authoringUsageAndRetry()
{
	TurnFixture f;
	f.kernel.run(authorOnly);
	QTRY_COMPARE(f.model->requests.count(), 1);
	f.model->reply("invalid");
	QCOMPARE(f.ends.count(), 1);
	QVERIFY(!f.last().ok);
	QCOMPARE(f.last().usage.totalTokens(), 10);
	QVERIFY(!f.kernel.intents().contains("draft"));

	f.kernel.run(R"(/it correct {} -> {tags:["save","rawGen"],generationMode:"agentDependent",prompt:"correct"})");
	QTRY_COMPARE(f.model->requests.count(), 2);
	f.model->reply("invalid");
	QTRY_COMPARE(f.model->requests.count(), 3);
	f.model->reply(R"({"executor":"builtin.read_file","parameters":[{"name":"path","type":"string","default":""}]})");
	QTRY_COMPARE(f.model->requests.count(), 4);
	QCOMPARE(f.ends.count(), 1);
	QCOMPARE(f.errors.count(), 1);
	f.model->reply(R"({"executor":"builtin.output","parameters":[{"name":"template","type":"array","default":["corrected"]}]})");
	QTRY_COMPARE(f.ends.count(), 2);
	QCOMPARE(f.starts.count(), 2);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	QCOMPARE(f.last().finalText, QString("corrected"));
	QCOMPARE(f.last().usage.totalTokens(), 30);
	QCOMPARE(f.kernel.session()->usage().totalTokens(), 40);
	QCOMPARE(f.errors.count(), 1);
}

void TestUlinCoreTurn::skillGenerationAndExecution()
{
	TurnFixture f;
	f.kernel.run(R"(/it skillful {} -> {tags:["save","genSkill"],generationMode:"agentDependent",prompt:"teach"})");
	QTRY_COMPARE(f.model->requests.count(), 1);
	f.model->reply("method");
	QTRY_COMPARE(f.model->requests.count(), 2);
	QCOMPARE(f.starts.count(), 1);
	QVERIFY(f.ends.isEmpty());
	f.model->reply("complete");
	QCOMPARE(f.ends.count(), 1);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	QCOMPARE(f.last().usage.totalTokens(), 20);
	QCOMPARE(f.kernel.intents().find("skillful").skill.toString(), QString("method"));

	f.kernel.run(authorOnly);
	QTRY_COMPARE(f.model->requests.count(), 3);
	f.model->reply(R"({"prompt":"draft"})");
	QCOMPARE(f.starts.count(), 2);
	QCOMPARE(f.ends.count(), 2);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	QCOMPARE(f.last().usage.totalTokens(), 10);
	QCOMPARE(f.kernel.session()->usage().totalTokens(), 30);
}

void TestUlinCoreTurn::generationSaveFailure()
{
	TurnFixture f;
	QVERIFY(QDir(f.dir.path()).mkdir("intents.json"));
	f.kernel.run(authorOnly);
	QTRY_COMPARE(f.model->requests.count(), 1);
	f.model->reply(R"({"prompt":"draft"})");
	QCOMPARE(f.ends.count(), 1);
	QVERIFY(f.last().error.contains("intent store"));
	QCOMPARE(f.last().usage.totalTokens(), 10);
	QVERIFY(!f.kernel.intents().contains("draft"));

	f.kernel.run(R"(/it capture {} -> {tags:["save"],generationMode:"snapshot",prompt:"capture"})");
	QTRY_COMPARE(f.model->requests.count(), 2);
	IntentCall call;
	call.name = "output";
	call.arguments = {{"template", QJsonArray{"result"}}};
	f.model->reply({}, {call});
	// output 成功即结束生成：不再请求模型补一句最终文本。
	QTRY_COMPARE(f.ends.count(), 2);
	QCOMPARE(f.model->requests.count(), 2);
	QVERIFY(!f.last().ok);
	QVERIFY(f.last().error.contains("intent store"));
	QCOMPARE(f.last().usage.totalTokens(), 10);
	QVERIFY(!f.kernel.intents().contains("capture"));
}

void TestUlinCoreTurn::generatedChainWritesEntryBranch()
{
	TurnFixture f;
	f.kernel.run(R"(/it capture {} -> {tags:["save"],generationMode:"snapshot",prompt:"capture"})");
	QTRY_COMPARE(f.model->requests.count(), 1);
	IntentCall call;
	call.name = "output";
	call.arguments = {{"template", QJsonArray{"captured"}}};
	f.model->reply({}, {call});
	QTRY_COMPARE(f.ends.count(), 1);
	QCOMPARE(f.model->requests.count(), 1);
	QVERIFY2(f.last().ok, qPrintable(f.last().error));
	QCOMPARE(f.last().finalText, QStringLiteral("captured"));

	const Intent generated = f.kernel.intents().find("capture");
	QCOMPARE(generated.chain.branches.size(), 1);
	QCOMPARE(generated.chain.branches.at(0).steps.size(), 1);
	QCOMPARE(generated.chain.branches.at(0).steps.at(0).id, QStringLiteral("step_1"));
	QCOMPARE(generated.chain.branches.at(0).steps.at(0).intent, QStringLiteral("output"));
	const QJsonValue storedChain = generated.toJson().value(QStringLiteral("chain"));
	QVERIFY(storedChain.isArray());
	QVERIFY(storedChain.toArray().at(0).isArray());

	UlinCoreKernel reopened;
	reopened.setIntentsPath(f.dir.filePath("intents.json"));
	const Intent reloaded = reopened.intents().find("capture");
	QCOMPARE(reloaded.chain.branches.size(), 1);
	QCOMPARE(reloaded.chain.branches.at(0).steps.size(), 1);
	QCOMPARE(reloaded.chain.branches.at(0).steps.at(0).intent, QStringLiteral("output"));
	QSignalSpy ends(&reopened, &UlinCoreKernel::turnFinished);
	reopened.run(QStringLiteral("/it capture {}"));
	QTRY_COMPARE(ends.count(), 1);
	const TurnResult result = ends.first().first().value<TurnResult>();
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, QStringLiteral("captured"));
}

void TestUlinCoreTurn::toolSaveFailure()
{
	TurnFixture f;
	QVERIFY(QDir(f.dir.path()).mkdir("intents.json"));
	f.kernel.run("save via tool");
	QTRY_COMPARE(f.model->requests.count(), 1);
	IntentCall call;
	call.name = "intent";
	call.id = "definition";
	call.arguments = {{"name","note"},{"arguments",QJsonObject{}}};
	call.metadata = {{"tags",QJsonArray{"save","defineOnly"}},{"Intent",QJsonObject{{"name","note"},{"prompt","hello"}}}};
	f.model->reply({}, {call});
	QTRY_COMPARE(f.model->requests.count(), 2);
	const auto response = f.model->requests.last().messages.last();
	QCOMPARE(response.role, Role::IntentResponse);
	QVERIFY(response.text.contains("intent store"));
	QVERIFY(!f.kernel.intents().contains("note"));
	QVERIFY(f.ends.isEmpty());
	f.model->reply("save failed");
	QCOMPARE(f.ends.count(), 1);
}

void TestUlinCoreTurn::cancelAndDiscardLateReply()
{
	TurnFixture f;
	f.kernel.run(R"(/it pending {} -> {tags:["save"],generationMode:"snapshot",prompt:"wait"})");
	QTRY_COMPARE(f.model->requests.size(), 1);
	const auto pending = f.model->pending;
	f.kernel.cancel();
	f.kernel.cancel();
	QCOMPARE(f.ends.size(), 1);
	QVERIFY(f.last().cancelled);
	f.kernel.run("next");
	QTRY_COMPARE(f.model->requests.size(), 2);
	QVERIFY(!f.model->requests.last().fullToolMetadata);
	pending.onComplete({}, "stale", {}, Usage{33, 44}, "stop");
	QCOMPARE(f.ends.size(), 1);
	f.model->reply("fresh");
	QCOMPARE(f.ends.size(), 2);
	QCOMPARE(f.last().usage.totalTokens(), 10);
	QVERIFY(!f.kernel.intents().contains("pending"));
}
