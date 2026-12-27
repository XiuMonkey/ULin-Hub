#include "TestUlinCoreBehavior.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/core/Session.h"
#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/types/Types.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

using namespace UlinCore;

// 行为测试的结构：
// - BehaviorHarness 创建独立的 QTemporaryDir 作为工作区，挂上真实的 UlinCoreKernel。
//   每个场景只用内存 Store 和该临时目录，不接触用户的 intents.json 或历史会话。
// - ScriptedModel 预排模型回包：文本、IntentCall 列表和 Usage 都可由场景指定；
//   未预排回包时保留 ModelCallbacks，供取消与迟到回调场景使用。
// - 场景通过 /it 文本或模型工具调用驱动完整回合，最后检查 TurnResult、Store、工作区
//   文件、会话消息和模型请求次数，而不是直接调用内部步骤函数。
// - 每个场景开头注释说明行为、验证点和失败模式。顺序从基础回合到定义、链、约束、
//   多分支、填充、生成、保存、拒绝与取消。新增场景时同步 TestUlinCoreBehavior.h
//   的 slot 声明和本文件的实现即可；控制台会自动发现新函数。
// - onFalse 场景额外检查 IntentResult.data._onFalseEvidence：每条记录包含
//   fromChain/fromStep/toChain、首个假值的 constraint 下标、已解析的 when 与 because；
//   条件全部成立时不产生该字段，求值错误不会按假值跳转。
// - 运行时作用域测试让触发步声明 defConst/defVar，再让目标分支重新声明同名符号：
//   若假跳转没有恢复进入触发步前的作用域，applyStepConstants/applyStepVariables
//   会报“已存在”，从而与静态路径校验形成互补。
// - 两个约束共用同一 onFalse 时，分别让第一、第二项为假，并从信号捕获的 IntentResult
//   确认 constraint 下标和 because 随首个假值变化。
// - 工作调用夹带 onFalse 的拒绝路径也在本文件，覆盖 /it 元数据和脚本模型工具调用。
// - 以上场景全部只读本机临时目录，不访问真实模型网络或用户数据。
namespace
{
// 一次预排的模型回包。finishReason 默认 stop；场景可改 Usage 来验证用量累加。
struct ScriptedResponse
{
	QList<IntentCall> calls;
	QString text;
	Usage usage{ 1, 1 };
	QString finishReason = QStringLiteral("stop");
};

// 脚本模型只记录请求并按顺序返回预排回包，不访问网络。
// 队列为空时把回调留作 pending，测试可以模拟“模型尚未返回”的中间状态。
class ScriptedModel : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;
	QList<ScriptedResponse> responses;
	ModelCallbacks pending;
	std::function<void()> onPending;

	QString name() const override { return QStringLiteral("behavior-script"); }
	void cancel() override {}

	void reply(const QList<IntentCall>& calls = {}, const QString& text = {},
		const Usage& usage = Usage{ 2, 1 })
	{
		ScriptedResponse response;
		response.calls = calls;
		response.text = text;
		response.usage = usage;
		responses.append(response);
	}

	void start(const ModelRequest& request, const ModelCallbacks& callbacks) override
	{
		requests.append(request);
		pending = {};
		if (responses.isEmpty()) {
			pending = callbacks;
			if (onPending)
				onPending();
			return;
		}
		const ScriptedResponse response = responses.takeFirst();
		if (callbacks.onComplete)
			callbacks.onComplete(response.calls, response.text, QString(), response.usage, response.finishReason);
	}
};

// 每个场景的隔离环境：临时工作区、内核、信号计数器和脚本模型。
// 构造后内核已加载内置 Intent；调用方可以继续调用 kernel.intents() 添加定义。
struct BehaviorHarness
{
	QTemporaryDir dir;
	QString workspace;
	UlinCoreKernel kernel;
	std::shared_ptr<ScriptedModel> model = std::make_shared<ScriptedModel>();
	QSignalSpy ends{ &kernel, &UlinCoreKernel::turnFinished };
	QSignalSpy errors{ &kernel, &UlinCoreKernel::errorOccurred };
	QList<IntentResult> fulfilledResults;

	explicit BehaviorHarness(bool allowWrites = true)
	{
		workspace = dir.filePath(QStringLiteral("workspace"));
		QDir().mkpath(workspace);
		kernel.setModel(model);
		kernel.setIntentsPath(dir.filePath(QStringLiteral("intents.json")));
		kernel.setJournalPath(dir.filePath(QStringLiteral("journal.jsonl")));
		UlinCoreKernel::Options options = kernel.options();
		options.toolThreads = 1;
		options.maxSteps = 24;
		options.systemPrompt = QStringLiteral("ULinCore behavior test.");
		options.intentContext.workspaceRoot = workspace;
		options.intentContext.allowWrites = allowWrites;
		kernel.setOptions(options);
		QObject::connect(&kernel, &UlinCoreKernel::intentFulfilmentFinished, &kernel,
			[this](const QString&, const QString&, const QString&, const IntentResult& result) {
				fulfilledResults.append(result);
			});
	}

	// 写临时工作区文件；测试只使用相对路径，不能逃出 QTemporaryDir。
	bool writeText(const QString& relative, const QString& content)
	{
		const QString path = QDir(workspace).filePath(relative);
		QDir().mkpath(QFileInfo(path).absolutePath());
		QFile file(path);
		if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		const QByteArray bytes = content.toUtf8();
		return file.write(bytes) == bytes.size();
	}

	// 读回临时工作区文件；失败时返回空串，由具体断言判断内容。
	QString readText(const QString& relative) const
	{
		QFile file(QDir(workspace).filePath(relative));
		if (!file.open(QIODevice::ReadOnly))
			return {};
		return QString::fromUtf8(file.readAll());
	}

	// 发送一条用户输入并等待本次回合的唯一 turnFinished；超时返回默认失败结果。
	TurnResult run(const QString& text)
	{
		const int before = ends.count();
		kernel.run(text);
		if (ends.count() == before && !ends.wait(5000))
			return {};
		return ends.at(before).first().value<TurnResult>();
	}
};

// 构造 {"$ref": path} 与紧凑 JSON 文本，供定义和 /it 命令复用。
QJsonObject ref(const QString& path)
{
	return QJsonObject{ { QStringLiteral("$ref"), path } };
}

// 把定义对象和数组压成单行文本，方便嵌入 /it 的 metadata。
QString compactJson(const QJsonValue& value)
{
	if (value.isObject())
		return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
	if (value.isArray())
		return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
	return {};
}

// 脚本模型生成工具调用的简写：id 用于配对工具回包，stepId/metadata 是内核协议字段。
IntentCall modelCall(const QString& id, const QString& name, const QJsonObject& arguments = {},
	const QString& stepId = {}, const QJsonObject& metadata = {})
{
	IntentCall call;
	call.id = id;
	call.name = name;
	call.arguments = arguments;
	call.stepId = stepId;
	call.metadata = metadata;
	return call;
}

// 生成 defineOnly 命令，同时验证通过 /it 保存内联 Intent 的公开入口。
QString defineOnlyCommand(const QJsonObject& definition)
{
	return QStringLiteral("/it %1 {} -> {tags:[\"save\",\"defineOnly\"],Intent:%2}")
		.arg(definition.value(QStringLiteral("name")).toString(), compactJson(definition));
}

// 在 intents.json 的顶层数组中按 name 找定义，用于确认落盘内容。
bool containsIntentNamed(const QJsonArray& array, const QJsonObject& intent)
{
	for (const QJsonValue& value : array) {
		if (value.toObject().value(QStringLiteral("name")).toString() == intent.value(QStringLiteral("name")).toString())
			return true;
	}
	return false;
}

// 最近一次 Intent 履行的结构化结果；直接 /it 由 DirectExecutionRunner 发出一次该信号。
IntentResult lastFulfilmentResult(const BehaviorHarness& harness)
{
	if (harness.fulfilledResults.isEmpty())
		return {};
	return harness.fulfilledResults.last();
}
}

// 行为：一条普通用户消息进入真实模型回合并得到最终文本。
// 验证：回合只收尾一次，用量与步数累计正确，模型收到系统提示、工具表和用户原文。
// 失败模式：回合没有结束事件、用量丢失、系统提示或工具表为空、用户消息被改写。
void TestUlinCoreBehavior::chatRoundTrip()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	h.model->reply({}, QStringLiteral("hello from model"), Usage{ 11, 4 });

	const TurnResult result = h.run(QStringLiteral("hi there"));
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, QStringLiteral("hello from model"));
	QCOMPARE(result.steps, 1);
	QCOMPARE(result.usage.totalTokens(), 15);
	QCOMPARE(h.model->requests.size(), 1);
	QCOMPARE(h.ends.count(), 1);
	const ModelRequest& request = h.model->requests.first();
	QVERIFY(!request.systemPrompt.trimmed().isEmpty());
	QVERIFY(!request.tools.isEmpty());
	QVERIFY(!request.messages.isEmpty());
	QCOMPARE(request.messages.last().text, QStringLiteral("hi there"));
}

// 行为：直接履行内置原生工具，不启动模型回合。
// 验证：写文件后能读回原文；越过 workspace 的路径写入被拒绝且不留下文件。
// 失败模式：工具越界写入成功、模型被无故调用、写入内容或读回文本不一致。
void TestUlinCoreBehavior::nativeWorkspaceSafety()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());

	const TurnResult write = h.run(QStringLiteral(R"(/it write_file {path:"inside.txt",content:"written-by-behavior"})"));
	QVERIFY2(write.ok, qPrintable(write.error));
	QCOMPARE(h.readText(QStringLiteral("inside.txt")), QStringLiteral("written-by-behavior"));
	QVERIFY(h.model->requests.isEmpty());

	const TurnResult escaped = h.run(QStringLiteral(R"(/it write_file {path:"../escape.txt",content:"bad"})"));
	QVERIFY(!escaped.ok);
	QVERIFY2(escaped.error.contains(QStringLiteral("escapes workspace")), qPrintable(escaped.error));
	QVERIFY(!QFile::exists(h.dir.filePath(QStringLiteral("escape.txt"))));
	QCOMPARE(h.model->requests.size(), 0);

	const TurnResult read = h.run(QStringLiteral(R"(/it read_file {path:"inside.txt"})"));
	QVERIFY2(read.ok, qPrintable(read.error));
	QCOMPARE(read.finalText, QStringLiteral("written-by-behavior"));
}

// 行为：保存一个带参数引用的 chain Intent，再在不同输入下复用。
// 验证：定义写入新的 chain 分支数组格式；路径引用随输入变化；重启后仍能读取并执行。
// 失败模式：保存格式退化、参数被固化成样例路径、重启丢失定义或模型被用于链执行。
void TestUlinCoreBehavior::chainDefinitionReuse()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("first.txt"), QStringLiteral("alpha")));
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"note_reader",
		"description":"Read a note and render it.",
		"parameters":[{"name":"path","type":"string"}],
		"chain":[[
			{"id":"read","intent":"read_file","metadata":{"caller":"chain"},
			 "arguments":{"path":{"$ref":"inputs.path"}}},
			{"id":"render","intent":"output","metadata":{"caller":"chain"},
			 "arguments":{"template":[{"$ref":"steps.read.content"}]}}
		]]
	})json").object();

	const TurnResult saved = h.run(defineOnlyCommand(definition));
	QVERIFY2(saved.ok, qPrintable(saved.error));
	QVERIFY(saved.finalText.contains(QStringLiteral("saved")));
	QCOMPARE(h.model->requests.size(), 0);
	const Intent stored = h.kernel.intents().find(QStringLiteral("note_reader"));
	QCOMPARE(stored.chain.branches.size(), 1);
	QCOMPARE(stored.chain.branches.at(0).steps.size(), 2);
	QCOMPARE(stored.chain.branches.at(0).steps.at(0).id, QStringLiteral("read"));
	QCOMPARE(stored.chain.branches.at(0).steps.at(1).intent, QStringLiteral("output"));

	QFile store(h.dir.filePath(QStringLiteral("intents.json")));
	QVERIFY(store.open(QIODevice::ReadOnly));
	const QJsonArray savedIntents = QJsonDocument::fromJson(store.readAll()).array();
	QVERIFY(containsIntentNamed(savedIntents, definition));
	QJsonObject savedDefinition;
	for (const QJsonValue& value : savedIntents) {
		if (value.toObject().value(QStringLiteral("name")).toString() == QStringLiteral("note_reader"))
			savedDefinition = value.toObject();
	}
	const QJsonValue savedChain = savedDefinition.value(QStringLiteral("chain"));
	QVERIFY(savedChain.isArray());
	QCOMPARE(savedChain.toArray().size(), 1);
	QVERIFY(savedChain.toArray().at(0).isArray());

	const TurnResult first = h.run(QStringLiteral(R"(/it note_reader {path:"first.txt"})"));
	QVERIFY2(first.ok, qPrintable(first.error));
	QCOMPARE(first.finalText, QStringLiteral("alpha"));
	QVERIFY(h.writeText(QStringLiteral("first.txt"), QStringLiteral("beta")));
	const TurnResult second = h.run(QStringLiteral(R"(/it note_reader {path:"first.txt"})"));
	QVERIFY2(second.ok, qPrintable(second.error));
	QCOMPARE(second.finalText, QStringLiteral("beta"));
	QCOMPARE(h.model->requests.size(), 0);

	UlinCoreKernel reopened;
	UlinCoreKernel::Options options = reopened.options();
	options.toolThreads = 1;
	options.intentContext.workspaceRoot = h.workspace;
	reopened.setOptions(options);
	reopened.setIntentsPath(h.dir.filePath(QStringLiteral("intents.json")));
	QCOMPARE(reopened.intents().find(QStringLiteral("note_reader")).chain.branches.size(), 1);
	QSignalSpy reopenedEnds(&reopened, &UlinCoreKernel::turnFinished);
	reopened.run(QStringLiteral(R"(/it note_reader {path:"first.txt"})"));
	QTRY_COMPARE(reopenedEnds.count(), 1);
	const TurnResult reloaded = reopenedEnds.first().first().value<TurnResult>();
	QVERIFY2(reloaded.ok, qPrintable(reloaded.error));
	QCOMPARE(reloaded.finalText, QStringLiteral("beta"));
}

// 行为：链步骤携带生成期捕获的 metadata.Intent。普通内联调用按原始定义执行，
// defineOnly 定义步骤只登记到本次链的局部表、不执行也不落盘；后续同名步骤
// 使用原始内联定义而不是同名已保存版本。未单独保存的辅助 Intent 也能重放。
// 失败模式：仍被“chain step cannot define or save an Intent”拒绝、误用旧保存版本、
// 执行后改写 IntentStore/磁盘，或未保存依赖在重启后无法运行。
void TestUlinCoreBehavior::inlineChainIntentDefinitionsReplay()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	const QJsonObject saved = QJsonDocument::fromJson(R"json({
		"name":"inline_helper",
		"description":"saved stale helper",
		"parameters":[],
		"chain":[[{"id":"render","intent":"output","arguments":{"template":["STALE"]},
			"metadata":{"caller":"chain"}}]]
	})json").object();
	const QJsonObject outer = QJsonDocument::fromJson(R"json({
		"name":"inline_outer",
		"description":"Replay inline definitions.",
		"parameters":[{"name":"value","type":"string"}],
		"chain":[[
			{"id":"defineHelper","intent":"inline_helper","arguments":{},
			 "metadata":{"caller":"chain","tags":["save","defineOnly"],"Intent":{
				"name":"inline_helper","description":"inline fresh helper",
				"parameters":[{"name":"value","type":"string"}],
				"chain":[[{"id":"render","intent":"output",
					"arguments":{"template":[{"$ref":"inputs.value"}]},"metadata":{"caller":"chain"}}]]
			 }}},
			{"id":"helper","intent":"inline_helper","arguments":{"value":{"$ref":"inputs.value"}},
			 "metadata":{"caller":"chain"}},
			{"id":"show","intent":"output","arguments":{"template":[{"$ref":"steps.helper.content"}]},
			 "metadata":{"caller":"chain"}}
		]]
	})json").object();
	const QJsonObject outerUnsaved = QJsonDocument::fromJson(R"json({
		"name":"inline_outer_unsaved",
		"description":"Replay an inline definition never persisted separately.",
		"parameters":[{"name":"value","type":"string"}],
		"chain":[[
			{"id":"helper","intent":"inline_unsaved","arguments":{"value":{"$ref":"inputs.value"}},
			 "metadata":{"caller":"chain","tags":["save"],"Intent":{
				"name":"inline_unsaved","description":"inline helper never saved",
				"parameters":[{"name":"value","type":"string"}],
				"chain":[[{"id":"render","intent":"output",
					"arguments":{"template":[{"$ref":"inputs.value"}]},"metadata":{"caller":"chain"}}]]
			 }}},
			{"id":"show","intent":"output","arguments":{"template":[{"$ref":"steps.helper.content"}]},
			 "metadata":{"caller":"chain"}}
		]]
	})json").object();
	for (const QJsonObject& definition : { saved, outer, outerUnsaved }) {
		const TurnResult save = h.run(defineOnlyCommand(definition));
		QVERIFY2(save.ok, qPrintable(save.error));
	}
	QFile storeBefore(h.dir.filePath(QStringLiteral("intents.json")));
	QVERIFY(storeBefore.open(QIODevice::ReadOnly));
	const QByteArray bytesBefore = storeBefore.readAll();
	storeBefore.close();
	QCOMPARE(h.model->requests.size(), 0);

	UlinCoreKernel reopened;
	UlinCoreKernel::Options options = reopened.options();
	options.toolThreads = 1;
	options.intentContext.workspaceRoot = h.workspace;
	reopened.setOptions(options);
	reopened.setIntentsPath(h.dir.filePath(QStringLiteral("intents.json")));
	QSignalSpy ends(&reopened, &UlinCoreKernel::turnFinished);

	reopened.run(QStringLiteral(R"(/it inline_outer {value:"fresh"})"));
	QTRY_COMPARE(ends.count(), 1);
	const TurnResult inlineResult = ends.first().first().value<TurnResult>();
	QVERIFY2(inlineResult.ok, qPrintable(inlineResult.error));
	QCOMPARE(inlineResult.finalText, QStringLiteral("fresh"));

	reopened.run(QStringLiteral(R"(/it inline_outer_unsaved {value:"fresh-unsaved"})"));
	QTRY_COMPARE(ends.count(), 2);
	const TurnResult unsavedResult = ends.at(1).first().value<TurnResult>();
	QVERIFY2(unsavedResult.ok, qPrintable(unsavedResult.error));
	QCOMPARE(unsavedResult.finalText, QStringLiteral("fresh-unsaved"));
	QVERIFY(!reopened.intents().contains(QStringLiteral("inline_unsaved")));

	reopened.run(QStringLiteral(R"(/it inline_helper {})"));
	QTRY_COMPARE(ends.count(), 3);
	const TurnResult savedStillUsed = ends.at(2).first().value<TurnResult>();
	QVERIFY2(savedStillUsed.ok, qPrintable(savedStillUsed.error));
	QCOMPARE(savedStillUsed.finalText, QStringLiteral("STALE"));
	QFile storeAfter(h.dir.filePath(QStringLiteral("intents.json")));
	QVERIFY(storeAfter.open(QIODevice::ReadOnly));
	QCOMPARE(storeAfter.readAll(), bytesBefore);
	storeAfter.close();
}

// 行为：没有 save 的内联定义只在本次调用可用。验证通过后不进入内存 Store，
// 下一轮目录/工具 Schema 不再出现，按名字再次调用报 unknown intent。
// 失败模式：无 save 定义被留在全局内存表，后续回合把它当已保存 Intent 暴露。
void TestUlinCoreBehavior::unsavedDefinitionIsOneShot()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"once_say",
		"description":"One-shot inline definition must not enter the store.",
		"parameters":[{"name":"value","type":"string"}],
		"chain":[[
			{"id":"render","intent":"output","arguments":{"template":[{"$ref":"inputs.value"}]},
			 "metadata":{"caller":"chain"}}
		]]
	})json").object();
	QVERIFY(!h.kernel.intents().contains(QStringLiteral("once_say")));

	const TurnResult first = h.run(QStringLiteral("/it once_say {value:\"first\"} -> {Intent:%1}")
		.arg(compactJson(definition)));
	QVERIFY2(first.ok, qPrintable(first.error));
	QCOMPARE(first.finalText, QStringLiteral("first"));
	QVERIFY2(!h.kernel.intents().contains(QStringLiteral("once_say")),
		"unsaved inline definition leaked into the in-memory IntentStore");
	QVERIFY(!QFile::exists(h.dir.filePath(QStringLiteral("intents.json"))));

	const TurnResult second = h.run(QStringLiteral(R"(/it once_say {value:"second"})"));
	QVERIFY(!second.ok);
	// 名字未被登记，后续 /it 不能被当作已保存 Intent 直接履行的路径复用。
	QVERIFY2(second.error.contains(QStringLiteral("prompt")), qPrintable(second.error));
	QVERIFY(!h.kernel.intents().contains(QStringLiteral("once_say")));

	// 下一轮模型请求的 Saved intents 目录和工具 Schema 也不能出现该临时名字。
	h.model->reply({}, QStringLiteral("plain reply"));
	QVERIFY(h.run(QStringLiteral("hello")).ok);
	QVERIFY(!h.model->requests.isEmpty());
	const ModelRequest& next = h.model->requests.last();
	QVERIFY(!next.systemPrompt.contains(QStringLiteral("once_say")));
	const QString toolsJson = QString::fromUtf8(QJsonDocument(next.tools).toJson(QJsonDocument::Compact));
	QVERIFY(!toolsJson.contains(QStringLiteral("once_say")));
}

// 行为：builtin.js 的结果统一从 data.value 引用。脚本按约定 return {value:...}
// 时不再包第二层；旧脚本返回不含 value 的对象或标量/数组时由运行时放入 data.value。
// 失败模式：data.value.value 双层、旧脚本读不到、新脚本直接 data.* 或路径回归。
void TestUlinCoreBehavior::jsResultsUseDataValue()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	UlinCoreKernel::Options options = h.kernel.options();
	options.intentContext.allowShell = true;
	options.intentContext.allowFullAccess = true;
	h.kernel.setOptions(options);
	const QJsonObject jsDefinition = QJsonDocument::fromJson(R"json({
		"name":"js_sum_direct",
		"description":"Return an explicit value envelope.",
		"executor":"builtin.js",
		"parameters":[
			{"name":"a","type":"number"},
			{"name":"b","type":"number"},
			{"name":"script","type":"string","default":"(() => ({ value: { sum: args.a + args.b, product: args.a * args.b } }))()"}
		]
	})json").object();
	const QJsonObject legacyDefinition = QJsonDocument::fromJson(R"json({
		"name":"js_sum_legacy",
		"description":"Return a bare object without value.",
		"executor":"builtin.js",
		"parameters":[
			{"name":"a","type":"number"},
			{"name":"b","type":"number"},
			{"name":"script","type":"string","default":"(() => ({ sum: args.a + args.b, product: args.a * args.b }))()"}
		]
	})json").object();
	const QJsonObject replayDefinition = QJsonDocument::fromJson(R"json({
		"name":"js_sum_replay",
		"description":"Read both JS result conventions through data.value.",
		"parameters":[{"name":"a","type":"number"},{"name":"b","type":"number"}],
		"chain":[[
			{"id":"calc","intent":"js_sum_direct",
			 "arguments":{"a":{"$ref":"inputs.a"},"b":{"$ref":"inputs.b"}},
			 "metadata":{"caller":"chain"}},
			{"id":"legacy","intent":"js_sum_legacy",
			 "arguments":{"a":{"$ref":"inputs.a"},"b":{"$ref":"inputs.b"}},
			 "metadata":{"caller":"chain"}},
			{"id":"render","intent":"output",
			 "arguments":{"template":["sum=",{"$ref":"steps.calc.data.value.sum"},
				" legacy=",{"$ref":"steps.legacy.data.value.sum"},
				" product=",{"$ref":"steps.legacy.data.value.product"}]},
			 "metadata":{"caller":"chain"}}
		]]
	})json").object();
	const QJsonObject fieldPathDefinition = QJsonDocument::fromJson(R"json({
		"name":"js_step_fields",
		"description":"Project two scalar fields from one JS result.",
		"parameters":[{"name":"a","type":"number"},{"name":"b","type":"number"}],
		"chain":[[
			{"id":"calc","intent":"js_sum_direct",
			 "arguments":{"a":{"$ref":"inputs.a"},"b":{"$ref":"inputs.b"}},
			 "metadata":{"caller":"chain","defVar":[
				{"name":"sum","type":"number","description":"sum field",
				 "source":{"kind":"step","path":"data.value.sum"}},
				{"name":"product","type":"number","description":"product field",
				 "source":{"kind":"step","path":"data.value.product"}}
			 ]}},
			{"id":"render","intent":"output",
			 "arguments":{"template":["sum=",{"$ref":"variables.sum"},
				" product=",{"$ref":"variables.product"}]},
			 "metadata":{"caller":"chain"}}
		]]
	})json").object();
	const QJsonObject arrayArgDefinition = QJsonDocument::fromJson(R"json({
		"name":"js_array_arg",
		"description":"Expose an array parameter as a real JavaScript Array.",
		"executor":"builtin.js",
		"parameters":[
			{"name":"items","type":"array"},
			{"name":"script","type":"string","default":"(() => ({ value: { isArray: Array.isArray(args.items), length: args.items.length, first: args.items[0][0] } }))()"}
		]
	})json").object();
	for (const QJsonObject& definition : { jsDefinition, legacyDefinition, replayDefinition,
		fieldPathDefinition, arrayArgDefinition }) {
		const TurnResult save = h.run(defineOnlyCommand(definition));
		QVERIFY2(save.ok, qPrintable(save.error));
	}
	const TurnResult direct = h.run(QStringLiteral(R"(/it js_sum_direct {a:2,b:3})"));
	QVERIFY2(direct.ok, qPrintable(direct.error));
	const QJsonObject directData = lastFulfilmentResult(h).data;
	QCOMPARE(directData.value(QStringLiteral("value")).toObject().value(QStringLiteral("sum")).toInt(), 5);
	QCOMPARE(directData.value(QStringLiteral("value")).toObject().value(QStringLiteral("product")).toInt(), 6);
	QVERIFY(!directData.contains(QStringLiteral("sum")));

	const TurnResult legacy = h.run(QStringLiteral(R"(/it js_sum_legacy {a:2,b:3})"));
	QVERIFY2(legacy.ok, qPrintable(legacy.error));
	const QJsonObject legacyData = lastFulfilmentResult(h).data;
	QCOMPARE(legacyData.value(QStringLiteral("value")).toObject().value(QStringLiteral("sum")).toInt(), 5);
	QVERIFY(!legacyData.contains(QStringLiteral("sum")));

	const TurnResult replayed = h.run(QStringLiteral(R"(/it js_sum_replay {a:2,b:3})"));
	QVERIFY2(replayed.ok, qPrintable(replayed.error));
	QCOMPARE(replayed.finalText, QStringLiteral("sum=5 legacy=5 product=6"));

	// step 来源不是步骤结果的别名：回放时必须通过 filler 推断，并告知源头 step。
	for (const auto& [name, value] : {
		std::pair<QString, QJsonValue>{ QStringLiteral("sum"), 5 },
		std::pair<QString, QJsonValue>{ QStringLiteral("product"), 6 } }) {
		h.model->reply({ modelCall(QStringLiteral("fill-%1").arg(name), QStringLiteral("null"),
			QJsonObject(), QString(),
			QJsonObject{
				{ QStringLiteral("caller"), QStringLiteral("filler") },
				{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
					{ QStringLiteral("name"), name }, { QStringLiteral("value"), value } } } }
			}) }, QString(), Usage{ 4, 1 });
	}
	const TurnResult fields = h.run(QStringLiteral(R"(/it js_step_fields {a:2,b:3})"));
	QVERIFY2(fields.ok, qPrintable(fields.error));
	QCOMPARE(fields.finalText, QStringLiteral("sum=5 product=6"));
	QCOMPARE(h.model->requests.size(), 2);
	const QString& firstFillPrompt = h.model->requests.at(0).systemPrompt;
	QVERIFY(firstFillPrompt.contains(QStringLiteral("Fill only the current runtime variable")));
	QVERIFY(firstFillPrompt.contains(QStringLiteral("\"kind\":\"step\"")));
	QVERIFY(firstFillPrompt.contains(QStringLiteral("\"stepId\":\"calc\"")));
	QVERIFY(firstFillPrompt.contains(QStringLiteral("\"path\":\"data.value.sum\"")));

	const TurnResult arrayArg = h.run(QStringLiteral(R"(/it js_array_arg {items:[["A",1],["B",2]]})"));
	QVERIFY2(arrayArg.ok, qPrintable(arrayArg.error));
	const QJsonObject arrayData = lastFulfilmentResult(h).data.value(QStringLiteral("value")).toObject();
	QVERIFY(arrayData.value(QStringLiteral("isArray")).toBool());
	QCOMPARE(arrayData.value(QStringLiteral("length")).toInt(), 2);
	QCOMPARE(arrayData.value(QStringLiteral("first")).toString(), QStringLiteral("A"));
	QCOMPARE(h.model->requests.size(), 2);
}

// 行为：链中带 metadata.constraints 的写步骤只在条件成立时执行。
// 验证：条件命中时写入成功；条件未命中时整条链失败，理由包含 because 文本且没有副作用。
// 失败模式：未命中仍写入、错误丢失条件下标或理由、条件满足时反而被跳过。
void TestUlinCoreBehavior::conditionalStepStop()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("status=OPEN\npayload")));
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"gate_write",
		"description":"Write only when the marker is present.",
		"parameters":[
			{"name":"path","type":"string"},
			{"name":"marker","type":"string"},
			{"name":"dest","type":"string"}
		],
		"chain":[[
			{"id":"read","intent":"read_file","metadata":{"caller":"chain"},
			 "arguments":{"path":{"$ref":"inputs.path"}}},
			{"id":"write","intent":"write_file","metadata":{"caller":"chain","constraints":[
				{"when":{"left":{"$ref":"steps.read.content"},"op":"contains","right":{"$ref":"inputs.marker"}},
				 "because":"marker not found"}
			 ]},"arguments":{"path":{"$ref":"inputs.dest"},"content":{"$ref":"steps.read.content"}}}
		]]
	})json").object();
	const TurnResult saved = h.run(defineOnlyCommand(definition));
	QVERIFY2(saved.ok, qPrintable(saved.error));

	const TurnResult hit = h.run(QStringLiteral(R"(/it gate_write {path:"note.txt",marker:"OPEN",dest:"out/gate.txt"})"));
	QVERIFY2(hit.ok, qPrintable(hit.error));
	QCOMPARE(h.readText(QStringLiteral("out/gate.txt")), QStringLiteral("status=OPEN\npayload"));

	const TurnResult miss = h.run(QStringLiteral(R"(/it gate_write {path:"note.txt",marker:"CLOSED",dest:"out/closed.txt"})"));
	QVERIFY(!miss.ok);
	QVERIFY2(miss.error.contains(QStringLiteral("constraints[0]")), qPrintable(miss.error));
	QVERIFY2(miss.error.contains(QStringLiteral("marker not found")), qPrintable(miss.error));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("out/closed.txt"))));
	QVERIFY(h.model->requests.isEmpty());
}

// 行为：读取新平级链 JSON 和旧单链 JSON，并从 branches[0] 执行。
// 验证：新格式保留两个分支，缺省步骤 ID 跨分支唯一；入口步骤带条件恒真的 onFalse 使分支 1 可达但运行时不跳转；旧对象格式仍可运行。
// 失败模式：分支丢失、缺省 ID 冲突、执行了非入口分支、旧文件无法加载或请求模型。
void TestUlinCoreBehavior::multiBranchAndLegacy()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"branch_demo",
		"description":"Two flat branches; entry is branch zero.",
		"parameters":[],
		"chain":[
			[{"intent":"output","onFalse":1,
			  "metadata":{"caller":"chain","constraints":[
				{"when":{"left":"entry","op":"==","right":"entry"}}
			  ]},
			  "arguments":{"template":["branch-0"]}}],
			[{"intent":"output","metadata":{"caller":"chain"},"arguments":{"template":["branch-1"]}}]
		]
	})json").object();
	const TurnResult saved = h.run(defineOnlyCommand(definition));
	QVERIFY2(saved.ok, qPrintable(saved.error));
	const Intent stored = h.kernel.intents().find(QStringLiteral("branch_demo"));
	QCOMPARE(stored.chain.branches.size(), 2);
	QCOMPARE(stored.chain.branches.at(0).steps.at(0).id, QStringLiteral("step_1"));
	QCOMPARE(stored.chain.branches.at(1).steps.at(0).id, QStringLiteral("step_2"));

	const TurnResult entry = h.run(QStringLiteral("/it branch_demo {}"));
	QVERIFY2(entry.ok, qPrintable(entry.error));
	QCOMPARE(entry.finalText, QStringLiteral("branch-0"));
	QVERIFY(h.model->requests.isEmpty());

	QFile legacy(h.dir.filePath(QStringLiteral("legacy-intents.json")));
	QVERIFY(legacy.open(QIODevice::WriteOnly | QIODevice::Truncate));
	legacy.write(R"json([
		{"name":"legacy_output","description":"Old single-chain shape",
		 "chain":{"steps":[{"id":"render","intent":"output","metadata":{"caller":"chain"},
		  "arguments":{"template":["legacy-ok"]}}]}}
	])json");
	legacy.close();

	UlinCoreKernel oldKernel;
	UlinCoreKernel::Options options = oldKernel.options();
	options.toolThreads = 1;
	options.intentContext.workspaceRoot = h.workspace;
	oldKernel.setOptions(options);
	oldKernel.setIntentsPath(legacy.fileName());
	const Intent loaded = oldKernel.intents().find(QStringLiteral("legacy_output"));
	QCOMPARE(loaded.chain.branches.size(), 1);
	QVERIFY(loaded.toJson().value(QStringLiteral("chain")).isArray());
	QSignalSpy oldEnds(&oldKernel, &UlinCoreKernel::turnFinished);
	oldKernel.run(QStringLiteral("/it legacy_output {}"));
	QTRY_COMPARE(oldEnds.count(), 1);
	const TurnResult oldResult = oldEnds.first().first().value<TurnResult>();
	QVERIFY2(oldResult.ok, qPrintable(oldResult.error));
	QCOMPARE(oldResult.finalText, QStringLiteral("legacy-ok"));
}

// 行为：步骤顶层的 onFalse 按真实条件跳转，不执行原链尾部；目标分支保留进入触发步前的作用域。
// 验证：连续跳转 0→1→2、命中分支后停止、共享作用域可读；求值错误即使带 onFalse 也报错且不跳；
//       两项约束共用同一跳转。全程不调用模型。
// 失败模式：原链尾部仍执行、跳转丢前置步骤作用域、求值错误被当成假值跳转。
void TestUlinCoreBehavior::onFalseJumpsBetweenBranches()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("status=INFO\npayload")));
	const QJsonObject jumps = QJsonDocument::fromJson(R"json({
		"name":"branch_jumps",
		"description":"Probe markers through chained onFalse branches.",
		"parameters":[{"name":"marker","type":"string"}],
		"chain":[
			[
				{"id":"read","intent":"read_file","metadata":{"caller":"chain"},
				 "arguments":{"path":"note.txt"}},
				{"id":"gate0","intent":"write_file","onFalse":1,
				 "arguments":{"path":"chain0.txt","content":"zero"},
				 "metadata":{"caller":"chain","constraints":[
					{"when":{"left":{"$ref":"inputs.marker"},"op":"==","right":"ERROR"},"because":"not ERROR"}]}},
				{"id":"out0","intent":"output","arguments":{"template":["chain-0"]},
				 "metadata":{"caller":"chain"}}
			],
			[
				{"id":"gate1","intent":"write_file","onFalse":2,
				 "arguments":{"path":"chain1.txt","content":"one"},
				 "metadata":{"caller":"chain","constraints":[
					{"when":{"left":{"$ref":"inputs.marker"},"op":"==","right":"WARN"},"because":"not WARN"}]}},
				{"id":"out1","intent":"output","arguments":{"template":["chain-1"]},
				 "metadata":{"caller":"chain"}}
			],
			[
				{"id":"out2","intent":"output","metadata":{"caller":"chain"},
				 "arguments":{"template":["fallback:",{"$ref":"steps.read.content"}]}}
			]
		]
	})json").object();
	const TurnResult saved = h.run(defineOnlyCommand(jumps));
	QVERIFY2(saved.ok, qPrintable(saved.error));

	const TurnResult info = h.run(QStringLiteral(R"(/it branch_jumps {marker:"INFO"})"));
	QVERIFY2(info.ok, qPrintable(info.error));
	QCOMPARE(info.finalText, QStringLiteral("fallback:status=INFO\npayload"));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("chain0.txt"))));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("chain1.txt"))));
	const QJsonArray infoEvidence = lastFulfilmentResult(h).data.value(QStringLiteral("_onFalseEvidence")).toArray();
	QCOMPARE(infoEvidence.size(), 2);
	const QJsonObject firstJump = infoEvidence.at(0).toObject();
	QCOMPARE(firstJump.value(QStringLiteral("fromChain")).toInt(), 0);
	QCOMPARE(firstJump.value(QStringLiteral("fromStep")).toString(), QStringLiteral("gate0"));
	QCOMPARE(firstJump.value(QStringLiteral("toChain")).toInt(), 1);
	QCOMPARE(firstJump.value(QStringLiteral("constraint")).toInt(), 0);
	QCOMPARE(firstJump.value(QStringLiteral("because")).toString(), QStringLiteral("not ERROR"));
	const QJsonObject firstWhen = firstJump.value(QStringLiteral("when")).toObject();
	QCOMPARE(firstWhen.value(QStringLiteral("left")).toString(), QStringLiteral("INFO"));
	QCOMPARE(firstWhen.value(QStringLiteral("op")).toString(), QStringLiteral("=="));
	QCOMPARE(firstWhen.value(QStringLiteral("right")).toString(), QStringLiteral("ERROR"));
	QVERIFY(firstJump.value(QStringLiteral("reason")).toString().contains(QStringLiteral("condition not met")));
	const QJsonObject secondJump = infoEvidence.at(1).toObject();
	QCOMPARE(secondJump.value(QStringLiteral("fromChain")).toInt(), 1);
	QCOMPARE(secondJump.value(QStringLiteral("fromStep")).toString(), QStringLiteral("gate1"));
	QCOMPARE(secondJump.value(QStringLiteral("toChain")).toInt(), 2);
	QCOMPARE(secondJump.value(QStringLiteral("because")).toString(), QStringLiteral("not WARN"));
	QCOMPARE(secondJump.value(QStringLiteral("when")).toObject().value(QStringLiteral("left")).toString(),
		QStringLiteral("INFO"));

	const TurnResult warn = h.run(QStringLiteral(R"(/it branch_jumps {marker:"WARN"})"));
	QVERIFY2(warn.ok, qPrintable(warn.error));
	QCOMPARE(warn.finalText, QStringLiteral("chain-1"));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("chain0.txt"))));
	QCOMPARE(h.readText(QStringLiteral("chain1.txt")), QStringLiteral("one"));
	const QJsonArray warnEvidence = lastFulfilmentResult(h).data.value(QStringLiteral("_onFalseEvidence")).toArray();
	QCOMPARE(warnEvidence.size(), 1);
	QCOMPARE(warnEvidence.at(0).toObject().value(QStringLiteral("because")).toString(), QStringLiteral("not ERROR"));

	const TurnResult error = h.run(QStringLiteral(R"(/it branch_jumps {marker:"ERROR"})"));
	QVERIFY2(error.ok, qPrintable(error.error));
	QCOMPARE(error.finalText, QStringLiteral("chain-0"));
	QCOMPARE(h.readText(QStringLiteral("chain0.txt")), QStringLiteral("zero"));
	QVERIFY(!lastFulfilmentResult(h).data.contains(QStringLiteral("_onFalseEvidence")));
	QVERIFY(h.model->requests.isEmpty());

	// 两项约束共用同一个 onFalse：第一项假、第二项假都应跳转，且不写 gate 文件。
	const QJsonObject shared = QJsonDocument::fromJson(R"json({
		"name":"shared_gate",
		"parameters":[{"name":"a","type":"integer"},{"name":"b","type":"integer"}],
		"chain":[
			[{"id":"gate","intent":"write_file","onFalse":1,
			  "arguments":{"path":"shared.txt","content":"bad"},
			  "metadata":{"caller":"chain","constraints":[
				{"when":{"left":{"$ref":"inputs.a"},"op":"==","right":1},"because":"first"},
				{"when":{"left":{"$ref":"inputs.b"},"op":"==","right":2},"because":"second"}]}}],
			[{"id":"fallback","intent":"output","arguments":{"template":["shared-fallback"]},
			  "metadata":{"caller":"chain"}}]
		]
	})json").object();
	const TurnResult sharedSaved = h.run(defineOnlyCommand(shared));
	QVERIFY2(sharedSaved.ok, qPrintable(sharedSaved.error));
	for (const QString& args : { QStringLiteral("{a:0,b:2}"), QStringLiteral("{a:1,b:0}") }) {
		const TurnResult result = h.run(QStringLiteral("/it shared_gate %1").arg(args));
		QVERIFY2(result.ok, qPrintable(result.error));
		QCOMPARE(result.finalText, QStringLiteral("shared-fallback"));
		QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("shared.txt"))));
		const QJsonArray evidence = lastFulfilmentResult(h).data.value(QStringLiteral("_onFalseEvidence")).toArray();
		QCOMPARE(evidence.size(), 1);
		const QJsonObject jump = evidence.at(0).toObject();
		QCOMPARE(jump.value(QStringLiteral("fromChain")).toInt(), 0);
		QCOMPARE(jump.value(QStringLiteral("fromStep")).toString(), QStringLiteral("gate"));
		QCOMPARE(jump.value(QStringLiteral("toChain")).toInt(), 1);
		const bool firstConstraintFalse = args == QStringLiteral("{a:0,b:2}");
		QCOMPARE(jump.value(QStringLiteral("constraint")).toInt(), firstConstraintFalse ? 0 : 1);
		QCOMPARE(jump.value(QStringLiteral("because")).toString(),
			firstConstraintFalse ? QStringLiteral("first") : QStringLiteral("second"));
	}

	// 没有 onFalse 时，两项约束分别失败都报条件未满足，且理由对应当前首个假值。
	const QJsonObject sharedStop = QJsonDocument::fromJson(R"json({
		"name":"shared_stop",
		"parameters":[{"name":"a","type":"integer"},{"name":"b","type":"integer"}],
		"chain":[[{"id":"gate","intent":"write_file",
			"arguments":{"path":"stopped.txt","content":"bad"},
			"metadata":{"caller":"chain","constraints":[
				{"when":{"left":{"$ref":"inputs.a"},"op":"==","right":1},"because":"first-failed"},
				{"when":{"left":{"$ref":"inputs.b"},"op":"==","right":2},"because":"second-failed"}]}}]]
	})json").object();
	const TurnResult stopSaved = h.run(defineOnlyCommand(sharedStop));
	QVERIFY2(stopSaved.ok, qPrintable(stopSaved.error));
	const TurnResult firstFalse = h.run(QStringLiteral("/it shared_stop {a:0,b:2}"));
	QVERIFY(!firstFalse.ok);
	QVERIFY2(firstFalse.error.contains(QStringLiteral("constraints[0]"))
		&& firstFalse.error.contains(QStringLiteral("first-failed"))
		&& !firstFalse.error.contains(QStringLiteral("second-failed")), qPrintable(firstFalse.error));
	const TurnResult secondFalse = h.run(QStringLiteral("/it shared_stop {a:1,b:0}"));
	QVERIFY(!secondFalse.ok);
	QVERIFY2(secondFalse.error.contains(QStringLiteral("constraints[1]"))
		&& secondFalse.error.contains(QStringLiteral("second-failed"))
		&& !secondFalse.error.contains(QStringLiteral("first-failed")), qPrintable(secondFalse.error));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("stopped.txt"))));

	// 引用合法但运行期类型不符：是求值错误，必须报错，不能当作假值跳转。
	const QJsonObject evalError = QJsonDocument::fromJson(R"json({
		"name":"eval_error_jump",
		"chain":[
			[{"id":"read","intent":"read_file","arguments":{"path":"note.txt"},"metadata":{"caller":"chain"}},
			 {"id":"gate","intent":"write_file","onFalse":1,
			  "arguments":{"path":"eval-bad.txt","content":"bad"},
			  "metadata":{"caller":"chain","constraints":[
				{"when":{"left":{"$ref":"steps.read.content"},"op":">","right":3},"because":"numeric"}]}}],
			[{"id":"fallback","intent":"output","arguments":{"template":["must-not-run"]},
			  "metadata":{"caller":"chain"}}]
		]
	})json").object();
	const TurnResult evalSaved = h.run(defineOnlyCommand(evalError));
	QVERIFY2(evalSaved.ok, qPrintable(evalSaved.error));
	const TurnResult evalFailed = h.run(QStringLiteral("/it eval_error_jump {}"));
	QVERIFY(!evalFailed.ok);
	QVERIFY2(evalFailed.error.contains(QStringLiteral("requires numbers")), qPrintable(evalFailed.error));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("eval-bad.txt"))));
	QVERIFY(!evalFailed.finalText.contains(QStringLiteral("must-not-run")));

	// 触发步自己的 defConst / defVar 在假跳转时不能泄漏到目标分支；目标分支可以重新声明同名符号。
	// gate 的 defConst 供自身的 arguments 使用；目标分支 prepare 的 read_file 结果是
	// gateVar 的推断证据（不再依赖保存后被删除的 defVar.value 样例），由 filler 填值。
	// fallback 引用到 fresh/ok 才算恢复到了进入 gate 前的 scope。
	QVERIFY(h.writeText(QStringLiteral("scope-ok.txt"), QStringLiteral("ok")));
	const QJsonObject scoped = QJsonDocument::fromJson(R"json({
		"name":"jump_scope_runtime",
		"chain":[
			[{"id":"gate","intent":"write_file","onFalse":1,
			  "arguments":{"path":"leak.txt","content":{"$ref":"constants.gateConst"}},
			  "metadata":{"caller":"chain",
				"defConst":[{"name":"gateConst","value":"bad"}],
				"defVar":[{"name":"gateVar","type":"string","description":"trigger var"}],
				"constraints":[{"when":{"left":1,"op":"==","right":2},"because":"always false"}]}}],
			[{"id":"prepare","intent":"read_file","arguments":{"path":"scope-ok.txt"},
			  "metadata":{"caller":"chain",
				"defConst":[{"name":"gateConst","value":"fresh"}],
				"defVar":[{"name":"gateVar","type":"string","description":"fallback var","source":{"kind":"step"}}]}},
			 {"id":"fallback","intent":"output","metadata":{"caller":"chain"},
			  "arguments":{"template":["fresh:",{"$ref":"constants.gateConst"},"/",{"$ref":"variables.gateVar"}]}}]
		]
	})json").object();
	const TurnResult scopeSaved = h.run(defineOnlyCommand(scoped));
	QVERIFY2(scopeSaved.ok, qPrintable(scopeSaved.error));
	h.model->reply({ modelCall(QStringLiteral("fill-gateVar"), QStringLiteral("null"), QJsonObject(), QString(),
		QJsonObject{
			{ QStringLiteral("caller"), QStringLiteral("filler") },
			{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
				{ QStringLiteral("name"), QStringLiteral("gateVar") }, { QStringLiteral("value"), QStringLiteral("ok") } } } }
		}) }, QString(), Usage{ 4, 1 });
	const TurnResult scopeResult = h.run(QStringLiteral("/it jump_scope_runtime {}"));
	QVERIFY2(scopeResult.ok, qPrintable(scopeResult.error));
	QCOMPARE(scopeResult.finalText, QStringLiteral("fresh:fresh/ok"));
	QCOMPARE(h.model->requests.size(), 1);
	const QString& gateFillPrompt = h.model->requests.at(0).systemPrompt;
	QVERIFY(gateFillPrompt.contains(QStringLiteral("\"kind\":\"step\"")));
	QVERIFY(gateFillPrompt.contains(QStringLiteral("\"stepId\":\"prepare\"")));
	QVERIFY(!QFile::exists(QDir(h.workspace).filePath(QStringLiteral("leak.txt"))));
	const QJsonArray scopeEvidence = lastFulfilmentResult(h).data.value(QStringLiteral("_onFalseEvidence")).toArray();
	QCOMPARE(scopeEvidence.size(), 1);
	QCOMPARE(scopeEvidence.at(0).toObject().value(QStringLiteral("fromStep")).toString(), QStringLiteral("gate"));
	QCOMPARE(scopeEvidence.at(0).toObject().value(QStringLiteral("because")).toString(),
		QStringLiteral("always false"));
}

// 行为：onFalse 只能写在完整 Intent 定义的步骤顶层；工作调用元数据夹带跳转要被拒绝。
// 验证：/it 的 -> {onFalse}、模型工具调用的 __ulincore_meta.onFalse 都报错且不执行。
// 失败模式：元数据静默忽略跳转、调用被当作普通执行继续。
void TestUlinCoreBehavior::workingCallCannotCarryOnFalse()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("note")));

	const TurnResult rejected = h.run(QStringLiteral("/it any_intent {} -> {onFalse:1}"));
	QVERIFY(!rejected.ok);
	QVERIFY2(rejected.error.contains(QStringLiteral("onFalse")), qPrintable(rejected.error));
	QVERIFY2(rejected.error.contains(QStringLiteral("working calls")), qPrintable(rejected.error));
	QCOMPARE(h.model->requests.size(), 0);

	h.model->reply({ modelCall(QStringLiteral("bad-jump"), QStringLiteral("read_file"),
		QJsonObject{{QStringLiteral("path"), QStringLiteral("note.txt")}}, QString(),
		QJsonObject{{QStringLiteral("onFalse"), 1}}) });
	h.model->reply({}, QStringLiteral("after-rejection"), Usage{ 2, 1 });
	const TurnResult result = h.run(QStringLiteral("try a working call"));
	Q_UNUSED(result);
	QCOMPARE(h.model->requests.size(), 2);
	bool sawRejection = false;
	for (const Message& message : h.model->requests.at(1).messages) {
		if (message.text.contains(QStringLiteral("onFalse")) && message.text.contains(QStringLiteral("working calls"))) {
			sawRejection = true;
			break;
		}
	}
	QVERIFY(sawRejection);
}

// 行为：链步骤的 reasoning defVar 触发 Filler 独立调查回合。
// 验证：模型先只读读文件，再单独提交 null 赋值；链继续运行并输出变量值。
// 同时确认调查证据只留在填充上下文，不污染外层会话消息。
// 失败模式：没有触发填充、提交被拒、上下文缺证据、填充记录泄漏到外层会话。
void TestUlinCoreBehavior::fillerReasoningValue()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("evidence.txt"), QStringLiteral("YES evidence")));
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"report_bool",
		"description":"Read evidence and report whether it contains YES.",
		"parameters":[{"name":"path","type":"string"}],
		"chain":[[
			{"id":"reason","intent":"null","metadata":{"caller":"chain","defVar":[
				{"name":"answer","type":"boolean",
				 "description":"Read inputs.path and set answer to true if it contains YES.",
				 "source":{"kind":"reasoning"}}
			 ]}},
			{"id":"show","intent":"output","metadata":{"caller":"chain"},
			 "arguments":{"template":["answer=",{"$ref":"variables.answer"}]}}
		]]
	})json").object();
	const TurnResult saved = h.run(defineOnlyCommand(definition));
	QVERIFY2(saved.ok, qPrintable(saved.error));

	h.model->reply({ modelCall(QStringLiteral("fill-read"), QStringLiteral("read_file"),
		QJsonObject{ { QStringLiteral("path"), QStringLiteral("evidence.txt") } }) },
		QString(), Usage{ 5, 2 });
	QJsonObject submitMetadata{
		{ QStringLiteral("caller"), QStringLiteral("filler") },
		{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
			{ QStringLiteral("name"), QStringLiteral("answer") },
			{ QStringLiteral("value"), true }
		} } }
	};
	h.model->reply({ modelCall(QStringLiteral("fill-submit"), QStringLiteral("null"),
		QJsonObject(), QString(), submitMetadata) }, QString(), Usage{ 4, 1 });

	const TurnResult result = h.run(QStringLiteral(R"(/it report_bool {path:"evidence.txt"})"));
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, QStringLiteral("answer=true"));
	QCOMPARE(h.model->requests.size(), 2);
	QVERIFY(h.model->requests.at(0).systemPrompt.contains(QStringLiteral("Fill only the current runtime variable")));
	QVERIFY(h.model->requests.at(0).systemPrompt.contains(QStringLiteral("answer")));
	bool sawEvidence = false;
	for (const Message& message : h.model->requests.at(1).messages) {
		if (message.text.contains(QStringLiteral("YES evidence"))) {
			sawEvidence = true;
			break;
		}
	}
	QVERIFY(sawEvidence);
	for (const Message& message : h.kernel.session()->messages())
		QVERIFY(!message.text.contains(QStringLiteral("YES evidence")));
}

// 行为：生成期遇到没有样例值的 reasoning 变量时也走 filler；保存的链回放时同样重新推断。
// 验证：非 null 生产步骤上的变量不会退回 read 的 result.content；两次 filler 各产出一版输出；
// description.needs 引用当前生产步骤自身（steps.read）可以保存并在回放时作为证据。
void TestUlinCoreBehavior::liveReasoningVariableUsesFiller()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("FIRST")));
	const QJsonObject metadata{
		{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
			{ QStringLiteral("name"), QStringLiteral("outText") },
			{ QStringLiteral("type"), QStringLiteral("string") },
			{ QStringLiteral("description"), QJsonObject{
				{ QStringLiteral("desc"), QStringLiteral("Return the exact text read from the file.") },
				{ QStringLiteral("needs"), QJsonArray{
					QStringLiteral("inputs.path"), QStringLiteral("steps.read")
				} }
			} },
			{ QStringLiteral("source"), QJsonObject{ { QStringLiteral("kind"), QStringLiteral("reasoning") } } }
		} } }
	};
	h.model->reply({
		modelCall(QStringLiteral("gen-read"), QStringLiteral("read_file"),
			QJsonObject{ { QStringLiteral("path"), ref(QStringLiteral("inputs.path")) } },
			QStringLiteral("read"), metadata),
		modelCall(QStringLiteral("gen-output"), QStringLiteral("output"),
			QJsonObject{ { QStringLiteral("template"), QJsonArray{ ref(QStringLiteral("variables.outText")) } } })
	}, QString(), Usage{ 10, 5 });
	auto replyWithValue = [&h](const QString& text) {
		h.model->reply({ modelCall(QStringLiteral("fill-outText"), QStringLiteral("null"), QJsonObject(), QString(),
			QJsonObject{
				{ QStringLiteral("caller"), QStringLiteral("filler") },
				{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
					{ QStringLiteral("name"), QStringLiteral("outText") }, { QStringLiteral("value"), text } } } }
			}) }, QString(), Usage{ 4, 1 });
	};
	replyWithValue(QStringLiteral("FIRST"));
	const QJsonObject generationMeta{
		{ QStringLiteral("tags"), QJsonArray{ QStringLiteral("save") } },
		{ QStringLiteral("generationMode"), QJsonObject{ { QStringLiteral("allowBareLiterals"), false } } },
		{ QStringLiteral("prompt"), QStringLiteral("Read the file and return its exact text.") }
	};
	const TurnResult generated = h.run(QStringLiteral("/it reasoning_generated {path:\"note.txt\"} -> %1")
		.arg(compactJson(generationMeta)));
	QVERIFY2(generated.ok, qPrintable(generated.error));
	QCOMPARE(generated.finalText, QStringLiteral("FIRST"));
	QCOMPARE(h.model->requests.size(), 2);
	const QString& liveFillPrompt = h.model->requests.at(1).systemPrompt;
	QVERIFY(liveFillPrompt.contains(QStringLiteral("Fill only the current runtime variable")));
	QVERIFY(liveFillPrompt.contains(QStringLiteral("\"kind\":\"reasoning\"")));
	QVERIFY(liveFillPrompt.contains(QStringLiteral("\"step\":\"read\"")));

	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("SECOND")));
	replyWithValue(QStringLiteral("SECOND"));
	const TurnResult reused = h.run(QStringLiteral(R"(/it reasoning_generated {path:"note.txt"})"));
	QVERIFY2(reused.ok, qPrintable(reused.error));
	QCOMPARE(reused.finalText, QStringLiteral("SECOND"));
	QCOMPARE(h.model->requests.size(), 3);
	QVERIFY(h.model->requests.at(2).systemPrompt.contains(QStringLiteral("\"step\":\"read\"")));
}

// 行为：ruleDependent 生成回合捕获两次工具调用并固化为 chain。
// 验证：$ref 参数、步骤 ID、defVar/defConst 规则、output 的动态引用在固化后保留；
// 换文件内容后直接复用，结果随输入变化且不再请求模型。
// 失败模式：生成被规则拒绝、固化丢失引用或步骤、复用仍写死样例内容。
void TestUlinCoreBehavior::ruleDependentGenerationReuse()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("ALPHA-7")));
	const QJsonObject readArguments{
		{ QStringLiteral("path"), ref(QStringLiteral("inputs.path")) }
	};
	const QJsonObject renderArguments{
		{ QStringLiteral("template"), QJsonArray{ ref(QStringLiteral("steps.read.content")) } }
	};
	h.model->reply({
		modelCall(QStringLiteral("gen-read"), QStringLiteral("read_file"), readArguments, QStringLiteral("read")),
		modelCall(QStringLiteral("gen-render"), QStringLiteral("output"), renderArguments, QStringLiteral("render")),
		modelCall(QStringLiteral("after-output"), QStringLiteral("write_file"),
			QJsonObject{{QStringLiteral("path"), QStringLiteral("after.txt")},
				{QStringLiteral("content"), QStringLiteral("must-not-write")}})
	}, QString(), Usage{ 10, 5 });

	const TurnResult generated = h.run(QStringLiteral(
		R"(/it extract_note {path:"note.txt"} -> {tags:["save"],generationMode:{"allowBareLiterals":false},prompt:"Read the note file and expose its text as output."})"));
	QVERIFY2(generated.ok, qPrintable(generated.error));
	// output 成功即结束生成：不再向模型要“最终说明”，同一批中 output 后面的调用也不执行。
	QCOMPARE(h.model->requests.size(), 1);
	QCOMPARE(generated.finalText, QStringLiteral("ALPHA-7"));
	QVERIFY(!QFile::exists(h.dir.filePath(QStringLiteral("workspace/after.txt"))));

	const Intent intent = h.kernel.intents().find(QStringLiteral("extract_note"));
	QVERIFY(!intent.name.isEmpty());
	QCOMPARE(intent.parameters.size(), 1);
	QCOMPARE(intent.parameters.at(0).name, QStringLiteral("path"));
	QCOMPARE(intent.chain.branches.size(), 1);
	QCOMPARE(intent.chain.branches.at(0).steps.size(), 2);
	const ChainStep& readStep = intent.chain.branches.at(0).steps.at(0);
	const ChainStep& renderStep = intent.chain.branches.at(0).steps.at(1);
	QCOMPARE(readStep.id, QStringLiteral("read"));
	QCOMPARE(readStep.intent, QStringLiteral("read_file"));
	QCOMPARE(readStep.arguments.value(QStringLiteral("path")).toObject()
		.value(QStringLiteral("$ref")).toString(), QStringLiteral("inputs.path"));
	QCOMPARE(readStep.metadata.value(QStringLiteral("caller")).toString(), QStringLiteral("chain"));
	QCOMPARE(renderStep.id, QStringLiteral("render"));
	QCOMPARE(renderStep.intent, QStringLiteral("output"));
	QCOMPARE(renderStep.arguments.value(QStringLiteral("template")).toArray().at(0).toObject()
		.value(QStringLiteral("$ref")).toString(), QStringLiteral("steps.read.content"));

	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("BETA-9")));
	const TurnResult reused = h.run(QStringLiteral(R"(/it extract_note {path:"note.txt"})"));
	QVERIFY2(reused.ok, qPrintable(reused.error));
	QCOMPARE(reused.finalText, QStringLiteral("BETA-9"));
	QCOMPARE(h.model->requests.size(), 1);
}

// 行为：生成期某一步已声明 defVar 后，后续步骤再次声明同名变量应作为工具错误
// 返回给模型，而不是等到最终保存时才拒绝整条 Intent。
// 验证：模型下一轮收到“同名变量不允许重定义”；模型去掉重复声明后可成功保存并输出。
// 失败模式：重复只在日志里 warning、业务步骤继续成功，随后整条生成被丢弃。
void TestUlinCoreBehavior::duplicateGeneratedDefVarReturnedAsToolError()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	QVERIFY(h.writeText(QStringLiteral("note.txt"), QStringLiteral("ALPHA-7")));
	const QJsonArray duplicateDefVar{ QJsonObject{
		{ QStringLiteral("name"), QStringLiteral("finalText") },
		{ QStringLiteral("type"), QStringLiteral("string") },
		{ QStringLiteral("description"), QStringLiteral("写入后原样返回的文本") },
		{ QStringLiteral("value"), QStringLiteral("ALPHA-7") }
	} };
	const QJsonObject readArguments{
		{ QStringLiteral("path"), ref(QStringLiteral("inputs.path")) }
	};
	const QJsonObject outputArguments{
		{ QStringLiteral("template"), QJsonArray{ ref(QStringLiteral("variables.finalText")) } }
	};
	h.model->reply({
		modelCall(QStringLiteral("gen-read"), QStringLiteral("read_file"), readArguments,
			QStringLiteral("read"), QJsonObject{{QStringLiteral("defVar"), duplicateDefVar}}),
		modelCall(QStringLiteral("gen-output-duplicate"), QStringLiteral("output"), outputArguments,
			QStringLiteral("render"), QJsonObject{{QStringLiteral("defVar"), duplicateDefVar}})
	});
	h.model->reply({
		modelCall(QStringLiteral("gen-output-corrected"), QStringLiteral("output"), outputArguments,
			QStringLiteral("render"))
	});

	const TurnResult result = h.run(QStringLiteral(
		R"(/it duplicate_var_note {path:"note.txt"} -> {tags:["save"],generationMode:{"allowBareLiterals":false},prompt:"Read the note and expose its text as output."})"));
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(result.finalText, QStringLiteral("ALPHA-7"));
	QCOMPARE(h.model->requests.size(), 2);
	QVERIFY(h.kernel.intents().contains(QStringLiteral("duplicate_var_note")));

	bool sawDuplicateError = false;
	for (const Message& message : h.model->requests.at(1).messages) {
		if (message.text.contains(QStringLiteral("同名变量不允许重定义"))
			&& message.text.contains(QStringLiteral("finalText"))) {
			sawDuplicateError = true;
			break;
		}
	}
	QVERIFY2(sawDuplicateError, "duplicate defVar error was not returned to the model");
}

// 行为：rawGen 纯编写新格式 Intent 并只保存，不执行业务步骤。
// 验证：作者提示词正确、生成的新 chain 分支结构入库、后续 /it 可直接执行。
// 失败模式：作者 JSON 解析失败、未保存、误执行生成步骤或复用时再次请求模型。
void TestUlinCoreBehavior::rawGenAuthoringSave()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	const QString authored = QStringLiteral(R"json({
		"name":"authored_chain",
		"description":"Authored by the behavior test.",
		"parameters":[],
		"prompt":"",
		"skill":"",
		"executor":"",
		"chain":[[
			{"id":"render","intent":"output","metadata":{"caller":"chain"},
			 "arguments":{"template":["authored-ok"]}}
		]]
	})json");
	h.model->reply({}, authored, Usage{ 30, 20 });
	const TurnResult result = h.run(QStringLiteral(
		R"(/it authored_chain {} -> {tags:["save","rawGen","generateOnly"],generationMode:"agentDependent",prompt:"Author a reusable chain."})"));
	QVERIFY2(result.ok, qPrintable(result.error));
	QCOMPARE(h.model->requests.size(), 1);
	const QString authoringPrompt = h.model->requests.at(0).systemPrompt;
	QVERIFY(authoringPrompt.contains(QStringLiteral("Return ONLY one complete ULinCore Intent JSON object")));
	QVERIFY(result.finalText.contains(QStringLiteral("authored_chain")));
	const Intent stored = h.kernel.intents().find(QStringLiteral("authored_chain"));
	QVERIFY(stored.hasChain());
	QCOMPARE(stored.chain.branches.size(), 1);
	QCOMPARE(stored.chain.branches.at(0).steps.size(), 1);
	QCOMPARE(stored.chain.branches.at(0).steps.at(0).intent, QStringLiteral("output"));

	const TurnResult reused = h.run(QStringLiteral("/it authored_chain {}"));
	QVERIFY2(reused.ok, qPrintable(reused.error));
	QCOMPARE(reused.finalText, QStringLiteral("authored-ok"));
	QCOMPARE(h.model->requests.size(), 1);
}

// 行为：提交引用后续步骤结果的手写链定义。
// 验证：定义校验在保存前拒绝，错误指出引用不是前序步骤，Store 与磁盘均无残留。
// 失败模式：错误定义被保存、错误信息不可诊断、或进入模型回合。
void TestUlinCoreBehavior::invalidDefinitionRejected()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	const QJsonObject definition = QJsonDocument::fromJson(R"json({
		"name":"forward_bad",
		"description":"Forward reference must be rejected.",
		"chain":[[
			{"id":"early","intent":"output","metadata":{"caller":"chain"},
			 "arguments":{"template":[{"$ref":"steps.late.content"}]}},
			{"id":"late","intent":"read_file","metadata":{"caller":"chain"},
			 "arguments":{"path":"missing.txt"}}
		]]
	})json").object();
	const TurnResult result = h.run(defineOnlyCommand(definition));
	QVERIFY(!result.ok);
	QVERIFY2(result.error.contains(QStringLiteral("not prior")), qPrintable(result.error));
	QVERIFY(!h.kernel.intents().contains(QStringLiteral("forward_bad")));
	QVERIFY(!QFile::exists(h.dir.filePath(QStringLiteral("intents.json"))));
	QVERIFY(h.model->requests.isEmpty());
}

// 行为：工具失败停止阈值来自 Kernel::Options；默认 0 为不限，正数才在对应
// 连续失败次数后收尾。验证默认允许超过旧硬编码 3 次同错继续，以及配置的阈值会停止。
// 失败模式：默认仍被写死阈值截断，或设置后不生效、在达到阈值前错误结束。
void TestUlinCoreBehavior::toolFailureLimitIsConfigurable()
{
	BehaviorHarness unlimited;
	QVERIFY(unlimited.dir.isValid());
	QCOMPARE(unlimited.kernel.options().maxToolFailures, 0);
	for (int i = 0; i < 4; ++i) {
		unlimited.model->reply({ modelCall(QStringLiteral("err-%1").arg(i), QStringLiteral("read_file"),
			QJsonObject{{QStringLiteral("path"), QStringLiteral("missing.txt")}}) });
	}
	unlimited.model->reply({}, QStringLiteral("done"), Usage{ 2, 1 });
	const TurnResult continued = unlimited.run(QStringLiteral("keep trying"));
	QVERIFY2(continued.ok, qPrintable(continued.error));
	QCOMPARE(continued.finalText, QStringLiteral("done"));
	QCOMPARE(unlimited.model->requests.size(), 5);

	BehaviorHarness limited;
	QVERIFY(limited.dir.isValid());
	UlinCoreKernel::Options options = limited.kernel.options();
	options.maxToolFailures = 2;
	limited.kernel.setOptions(options);
	limited.model->reply({ modelCall(QStringLiteral("err-1"), QStringLiteral("read_file"),
		QJsonObject{{QStringLiteral("path"), QStringLiteral("missing.txt")}}) });
	limited.model->reply({ modelCall(QStringLiteral("err-2"), QStringLiteral("read_file"),
		QJsonObject{{QStringLiteral("path"), QStringLiteral("missing.txt")}}) });
	const TurnResult stopped = limited.run(QStringLiteral("stop after two"));
	QVERIFY(!stopped.ok);
	QVERIFY2(stopped.error.contains(QStringLiteral("too many tool failures")), qPrintable(stopped.error));
	QCOMPARE(limited.model->requests.size(), 2);
}

// 行为：模型没有文本也没有工具调用时，空响应错误必须保留 finish_reason 与用量，
// 不能把“输出预算耗尽”和“模型正常但没写内容”都压成同一句话。
void TestUlinCoreBehavior::emptyResponseReportsFinishReason()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	ScriptedResponse empty;
	empty.usage = Usage{ 700, 8192 };
	empty.finishReason = QStringLiteral("length");
	h.model->responses.append(empty);
	const TurnResult result = h.run(QStringLiteral("diagnose empty response"));
	QVERIFY(!result.ok);
	QVERIFY2(result.error.contains(QStringLiteral("model returned an empty response")), qPrintable(result.error));
	QVERIFY2(result.error.contains(QStringLiteral("finish_reason=length")), qPrintable(result.error));
	QVERIFY2(result.error.contains(QStringLiteral("prompt_tokens=700")), qPrintable(result.error));
	QVERIFY2(result.error.contains(QStringLiteral("completion_tokens=8192")), qPrintable(result.error));
	QCOMPARE(h.model->requests.size(), 1);
}

// 行为：模型回调未到达时取消回合，随后旧回调迟到。
// 验证：取消立即收尾并标记 cancelled，迟到回调不再产生事件或步数；新回合仍能正常完成。
// 失败模式：取消后仍收尾两次、迟到回包污染新回合、取消后的新请求无法启动。
void TestUlinCoreBehavior::cancelDropsLateReply()
{
	BehaviorHarness h;
	QVERIFY(h.dir.isValid());
	h.kernel.run(QStringLiteral("wait for me"));
	QTRY_COMPARE(h.model->requests.size(), 1);
	QCOMPARE(h.ends.count(), 0);
	const ModelCallbacks pending = h.model->pending;
	QVERIFY(pending.onComplete);

	h.kernel.cancel();
	QCOMPARE(h.ends.count(), 1);
	const TurnResult cancelled = h.ends.at(0).first().value<TurnResult>();
	QVERIFY(cancelled.cancelled);
	QVERIFY(!cancelled.ok);

	pending.onComplete({}, QStringLiteral("late reply"), QString(), Usage{ 9, 9 }, QStringLiteral("stop"));
	QTest::qWait(10);
	QCOMPARE(h.ends.count(), 1);
	QCOMPARE(h.model->requests.size(), 1);

	h.model->reply({}, QStringLiteral("fresh reply"), Usage{ 2, 2 });
	const TurnResult fresh = h.run(QStringLiteral("try again"));
	QVERIFY2(fresh.ok, qPrintable(fresh.error));
	QCOMPARE(fresh.finalText, QStringLiteral("fresh reply"));
	QCOMPARE(h.model->requests.size(), 2);
	QCOMPARE(h.ends.count(), 2);
}
