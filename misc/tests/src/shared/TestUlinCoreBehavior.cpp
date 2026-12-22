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
// 验证：新格式保留两个分支，缺省步骤 ID 跨分支唯一；只执行入口分支；旧对象格式仍可运行。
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
			[{"intent":"output","metadata":{"caller":"chain"},"arguments":{"template":["branch-0"]}}],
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
		modelCall(QStringLiteral("gen-render"), QStringLiteral("output"), renderArguments, QStringLiteral("render"))
	}, QString(), Usage{ 10, 5 });
	h.model->reply({}, QStringLiteral("done"), Usage{ 3, 1 });

	const TurnResult generated = h.run(QStringLiteral(
		R"(/it extract_note {path:"note.txt"} -> {tags:["save"],generationMode:{"allowBareLiterals":false},prompt:"Read the note file and expose its text as output."})"));
	QVERIFY2(generated.ok, qPrintable(generated.error));
	QCOMPARE(h.model->requests.size(), 2);
	QCOMPARE(generated.finalText, QStringLiteral("done"));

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
	QCOMPARE(h.model->requests.size(), 2);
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
