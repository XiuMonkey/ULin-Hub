#include "TestUlinCoreTypes.h"

#include "common/agent/ulincore/types/Types.h"
#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace UlinCore;

void TestUlinCoreTypes::workflowSkillPrompt()
{
	PromptContext ctx;
	const QString header = QStringLiteral("---\nname: ulincore-reusable-intent-core\ndescription: Core\n---\n");
	const QString body = QStringLiteral(R"(# Rules
Keep  these spaces.
```json
{
  "text": "two  words \"a b\" \\ end",
  "test": [ true, 1.00 ]
}
```
```json
{ "example": ... }
```
```text
  fixed  layout
```)");
	for (const auto& newline : {QStringLiteral("\n"), QStringLiteral("\r\n")}) {
		ctx.workflowSkill = (header + body).replace("\n", newline);
		const auto prompt = UlinCorePromptBuilder::buildSystemPrompt(ctx);
		QVERIFY(!prompt.contains("description: Core"));
		QVERIFY(prompt.contains("Keep  these spaces."));
		QVERIFY(prompt.contains(R"("text":"two  words \"a b\" \\ end")"));
		QVERIFY(prompt.contains(R"("test":[true,1.00])"));
		QVERIFY(prompt.contains(R"({ "example": ... })"));
		QVERIFY(prompt.contains("  fixed  layout"));
	}
	ctx.workflowSkill = QStringLiteral("---\nname: custom\ndescription: Keep\n---\nBody");
	QVERIFY(UlinCorePromptBuilder::buildSystemPrompt(ctx).contains(ctx.workflowSkill));
}

void TestUlinCoreTypes::sharedGenerationMetadata()
{
	const auto rules = Protocol::generationMetadataRules();
	QVERIFY(rules.contains("<metadata_rules>"));
	QVERIFY(rules.contains("constraints[].when.left"));
	QVERIFY(rules.contains("Intent.executor"));
	PromptContext ctx;
	for (const auto& mode : {"snapshot", "agentDependent", "ruleDependent"}) {
		ctx.phase = PromptContract::Phase::Generation;
		ctx.generationMode = mode;
		QCOMPARE(UlinCorePromptBuilder::buildSystemPrompt(ctx).count(rules), 1);
	}
	for (auto phase : {PromptContract::Phase::Chat, PromptContract::Phase::Authoring, PromptContract::Phase::SkillAuthoring}) {
		ctx.phase = phase;
		QVERIFY(!UlinCorePromptBuilder::buildSystemPrompt(ctx).contains("<metadata_rules>"));
	}

	// 比较所有字段、类型、枚举和约束；只排除字符串说明，保留 defVar.description 等字段。
	const auto structure = [](auto&& self, QJsonObject obj) -> QJsonObject {
		if (obj.value("description").isString())
			obj.remove("description");
		for (auto it = obj.begin(); it != obj.end(); ++it) {
			if (it.value().isObject())
				it.value() = self(self, it.value().toObject());
		}
		return obj;
	};
	const auto original = Protocol::metadataSchema(true, true);
	QVERIFY(!original.value(QStringLiteral("properties")).toObject().contains(QStringLiteral("caller")));
	QVERIFY(!Protocol::metadataSchema(false, false).value(QStringLiteral("properties")).toObject()
		.contains(QStringLiteral("caller")));
	const auto tools = QJsonDocument::fromJson(R"([
		{"function":{"name":"read_file"}},{"function":{"name":"intent"}}
	])").array();
	for (const QJsonValue tool : Protocol::encodeToolSchemas(tools, true)) {
		const auto meta = tool["function"]["parameters"]["properties"]["__ulincore_meta"].toObject();
		QCOMPARE(structure(structure, meta), structure(structure, original));
		QVERIFY(meta["description"].toString().contains("<metadata_rules>"));
		const auto props = meta["properties"].toObject();
		QVERIFY(!props.contains("caller"));
		QVERIFY(props["Intent"].toObject()["description"].isString());
		QVERIFY(props["defConst"].toObject()["description"].isString());
		QVERIFY(props["defVar"].toObject()["description"].isString());
		QVERIFY(!props["tags"].toObject().contains("description"));
		const auto constraints = props["constraints"].toObject();
		const auto item = constraints["items"]["properties"].toObject();
		QVERIFY(!constraints["description"].toString().isEmpty());
		QVERIFY(!item["because"]["description"].toString().isEmpty());
		QVERIFY(!item["when"]["properties"]["op"]["description"].toString().isEmpty());
		QVERIFY(!props["defConst"]["items"]["properties"]["forceConst"]["description"].toString().isEmpty());
		QVERIFY(!props["defVar"]["items"]["properties"]["value"]["description"].toString().isEmpty());
	}
}

void TestUlinCoreTypes::constraintProtocolRoundTrip()
{
	const auto tools = QJsonDocument::fromJson(R"([
		{"function":{"name":"read_file"}},{"function":{"name":"intent"}}
	])").array();
	for (bool generation : {false, true}) {
		for (const auto& tool : Protocol::encodeToolSchemas(tools, generation)) {
			const auto fn = tool.toObject()["function"].toObject();
			const auto properties = fn["parameters"].toObject()["properties"].toObject();
			const auto meta = properties["__ulincore_meta"].toObject()["properties"].toObject();
			const bool full = generation || fn["name"].toString() == "intent";
			QCOMPARE(meta.contains("Intent"), full);
			QCOMPARE(meta.contains("defConst"), full);
			QCOMPARE(meta.contains("defVar"), full);
			QVERIFY(!properties.contains("constraints"));
			QCOMPARE(meta.contains("constraints"), generation);
			if (generation) {
				const auto constraints = meta["constraints"].toObject();
				QCOMPARE(constraints["type"].toString(), QStringLiteral("array"));
				const auto item = constraints["items"].toObject();
				QCOMPARE(item["required"].toArray(), QJsonArray{"when"});
				const auto fields = item["properties"].toObject();
				QCOMPARE(fields["because"].toObject()["type"].toString(), QStringLiteral("string"));
				const auto when = fields["when"].toObject();
				QCOMPARE(when["type"].toString(), QStringLiteral("object"));
				QCOMPARE(when["required"].toArray(), (QJsonArray{"left", "op", "right"}));
				QCOMPARE(when["properties"].toObject()["op"].toObject()["enum"].toArray(), kConstraintOperators);
			}
		}
	}
	const auto wire = QJsonDocument::fromJson(R"({"path":{"$ref":"inputs.path"},"stepId":"read",
		"__ulincore_meta":{"constraints":[{"when":{"left":{"$ref":"inputs.ok"},"op":"==","right":true},"because":"ready"}]}})").object();
	IntentCall call;
	call.name = "read_file";
	call.arguments = wire;
	QString error;
	QVERIFY(Protocol::decodeToolArguments(call, tools, &error));
	QCOMPARE(Protocol::encodeToolArguments(call), wire);
	ChainStep step;
	step.id = call.stepId;
	step.metadata = call.metadata;
	const auto stored = step.toJson();
	QVERIFY(!stored.contains("constraints"));
	QCOMPARE(ChainStep::fromJson(stored).metadata, wire["__ulincore_meta"].toObject());
}

void TestUlinCoreTypes::roleNameRoundTrip()
{
	// 落 JSON 用 OpenAI 兼容角色名；IntentResponse 在 wire 上是 tool。
	QCOMPARE(roleName(Role::System), QStringLiteral("system"));
	QCOMPARE(roleName(Role::User), QStringLiteral("user"));
	QCOMPARE(roleName(Role::Assistant), QStringLiteral("assistant"));
	QCOMPARE(roleName(Role::IntentResponse), QStringLiteral("tool"));

	QVERIFY(roleFromName(QStringLiteral("system")) == Role::System);
	QVERIFY(roleFromName(QStringLiteral("user")) == Role::User);
	QVERIFY(roleFromName(QStringLiteral("assistant")) == Role::Assistant);
	QVERIFY(roleFromName(QStringLiteral("tool")) == Role::IntentResponse);
	// 未知角色按 user 处理，别让旧数据把会话读崩。
	QVERIFY(roleFromName(QStringLiteral("none")) == Role::User);
}

void TestUlinCoreTypes::intentCallJsonRoundTrip()
{
	IntentCall call;
	call.id = QStringLiteral("call-1");
	call.stepId = QStringLiteral("forecast");
	call.name = QStringLiteral("weather");
	call.arguments = QJsonObject{ { QStringLiteral("city"), QStringLiteral("Paris") } };
	call.metadata = QJsonObject{ { QStringLiteral("tags"), QJsonArray{ QStringLiteral("save") } } };

	const IntentCall restored = IntentCall::fromJson(call.toJson());

	QCOMPARE(restored.id, call.id);
	QCOMPARE(restored.stepId, call.stepId);
	QCOMPARE(restored.name, call.name);
	QCOMPARE(restored.arguments, call.arguments);
	QCOMPARE(restored.metadata, call.metadata);
}

void TestUlinCoreTypes::stepIdProtocolRoundTrip()
{
	const QJsonArray tools = QJsonDocument::fromJson(R"([
		{"function":{"name":"read_file","parameters":{"properties":{"path":{"type":"string"}}}}},
		{"function":{"name":"intent","parameters":{"properties":{"arguments":{"type":"object"}}}}}
	])").array();
	for (bool full : {false, true}) {
		for (const auto& tool : Protocol::encodeToolSchemas(tools, full)) {
			const auto params = tool.toObject()["function"].toObject()["parameters"].toObject();
			const auto properties = params["properties"].toObject();
			QCOMPARE(properties["stepId"].toObject()["type"].toString(), QStringLiteral("string"));
			QVERIFY(!properties["__ulincore_meta"].toObject()["properties"].toObject().contains("stepId"));
		}
	}
	IntentCall call;
	call.id = QStringLiteral("call-1");
	call.name = QStringLiteral("read_file");
	call.arguments = QJsonDocument::fromJson(R"({"stepId":"read","path":"a.txt"})").object();
	const auto original = call.arguments;
	QString error;
	QVERIFY(Protocol::decodeToolArguments(call, tools, &error));
	QCOMPARE(call.id, QStringLiteral("call-1"));
	QCOMPARE(call.stepId, QStringLiteral("read"));
	QVERIFY(call.metadata.isEmpty());
	QVERIFY(!call.arguments.contains("stepId"));
	QCOMPARE(Protocol::encodeToolArguments(call), original);
}

void TestUlinCoreTypes::stepIdLegacyAndConflicts()
{
	const auto legacy = QJsonDocument::fromJson(R"({"stepId":"read","defVar":[{"source":{"stepId":"other"}}]})").object();
	const auto history = IntentCall::fromJson(QJsonObject{{"metadata", legacy}});
	QCOMPARE(history.stepId, QStringLiteral("read"));
	QVERIFY(!history.metadata.contains("stepId"));
	QCOMPARE(history.metadata["defVar"], legacy["defVar"]);
	IntentCall call;
	QString error;
	call.arguments = QJsonObject{{"__ulincore_meta", legacy}};
	QVERIFY(Protocol::decodeToolArguments(call, {}, &error));
	QCOMPARE(Protocol::encodeToolArguments(call), Protocol::encodeToolArguments(history));
	call.arguments = QJsonObject{{"stepId", "new"}, {"__ulincore_meta", legacy}};
	QVERIFY(!Protocol::decodeToolArguments(call, {}, &error));
	QVERIFY(error.contains("conflicting"));
}

void TestUlinCoreTypes::stepIdBusinessParameter()
{
	const auto tools = QJsonDocument::fromJson(R"([
		{"function":{"name":"lookup","parameters":{"properties":{"stepId":{"type":"number"}}}}}
	])").array();
	const auto function = Protocol::encodeToolSchemas(tools).first().toObject()["function"].toObject();
	const auto properties = function["parameters"].toObject()["properties"].toObject();
	QCOMPARE(properties["stepId"].toObject()["type"].toString(), QStringLiteral("number"));
	IntentCall call;
	call.name = QStringLiteral("lookup");
	call.arguments = QJsonObject{{"stepId", 42}};
	QString error;
	QVERIFY(Protocol::decodeToolArguments(call, tools, &error));
	QVERIFY(call.stepId.isEmpty());
	QCOMPARE(call.arguments["stepId"].toInt(), 42);

	call.name = QStringLiteral("intent");
	call.arguments = QJsonDocument::fromJson(R"({"stepId":"find","name":"lookup","arguments":{"stepId":42}})").object();
	const auto original = call.arguments;
	QVERIFY(Protocol::decodeToolArguments(call, tools, &error));
	QCOMPARE(call.stepId, QStringLiteral("find"));
	QCOMPARE(call.arguments["arguments"].toObject()["stepId"].toInt(), 42);
	QCOMPARE(Protocol::encodeToolArguments(call), original);
}

void TestUlinCoreTypes::messageJsonRoundTrip()
{
	Message message = Message::assistant(QStringLiteral("正文"), QStringLiteral("思考"));
	message.createdAt = 1700000000000LL;
	IntentCall call;
	call.id = QStringLiteral("c1");
	call.name = QStringLiteral("echo");
	message.intentCalls.append(call);

	const Message restored = Message::fromJson(message.toJson());

	QVERIFY(restored.role == Role::Assistant);
	QCOMPARE(restored.text, QStringLiteral("正文"));
	QCOMPARE(restored.thinking, QStringLiteral("思考"));
	QCOMPARE(restored.createdAt, 1700000000000LL);
	QCOMPARE(restored.intentCalls.size(), 1);
	QCOMPARE(restored.intentCalls.at(0).name, QStringLiteral("echo"));
}

void TestUlinCoreTypes::messageFactories()
{
	const Message user = Message::user(QStringLiteral("问题"));
	QVERIFY(user.role == Role::User);
	QCOMPARE(user.text, QStringLiteral("问题"));
	QVERIFY(user.createdAt > 0);

	const Message result = Message::intentResult(QStringLiteral("c1"), QStringLiteral("echo"),
		QStringLiteral("boom"), true);
	QVERIFY(result.role == Role::IntentResponse);
	QCOMPARE(result.intentCallId, QStringLiteral("c1"));
	QCOMPARE(result.intentName, QStringLiteral("echo"));
	QVERIFY(result.isError);
	QVERIFY(result.createdAt > 0);
}

void TestUlinCoreTypes::usageAccumulates()
{
	Usage usage;
	usage.add(Usage{ 10, 5 });
	usage.add(Usage{ 1, 2 });

	QCOMPARE(usage.promptTokens, 11);
	QCOMPARE(usage.completionTokens, 7);
	QCOMPARE(usage.totalTokens(), 18);

	// totalTokens 只写不读：读回来得靠自己加，别把冗余字段当输入。
	const Usage restored = Usage::fromJson(usage.toJson());
	QCOMPARE(restored.promptTokens, 11);
	QCOMPARE(restored.completionTokens, 7);
	QCOMPARE(restored.totalTokens(), 18);
}

void TestUlinCoreTypes::executeResultFailureText()
{
	const ExecuteResult result = ExecuteResult::failure(QStringLiteral("bad input"));

	QVERIFY(!result.ok);
	QCOMPARE(result.error, QStringLiteral("bad input"));
	QCOMPARE(result.content, QStringLiteral("error: bad input"));
}

void TestUlinCoreTypes::intentResultSuccessFallsBackToText()
{
	// data 为空时把 content 塞进 data.text，否则纯文本结果到模型手里就成了空对象。
	const IntentResult result = IntentResult::success(QStringLiteral("完成"));
	const QJsonObject json = result.toJson();

	QVERIFY(json.value(QStringLiteral("ok")).toBool());
	QCOMPARE(json.value(QStringLiteral("data")).toObject()
		.value(QStringLiteral("text")).toString(), QStringLiteral("完成"));
	QVERIFY(json.value(QStringLiteral("error")).isNull());
}

void TestUlinCoreTypes::intentResultFailureEnvelope()
{
	IntentResult result = IntentResult::failure(QStringLiteral("boom"));
	result.errorCode = QStringLiteral("intent_timeout");

	const QJsonObject error = result.toJson().value(QStringLiteral("error")).toObject();
	QCOMPARE(error.value(QStringLiteral("code")).toString(), QStringLiteral("intent_timeout"));
	QCOMPARE(error.value(QStringLiteral("message")).toString(), QStringLiteral("boom"));

	// 默认错误码不能空着，否则前端只能显示 null。
	const IntentResult plain = IntentResult::failure(QStringLiteral("x"));
	QCOMPARE(plain.toJson().value(QStringLiteral("error")).toObject()
		.value(QStringLiteral("code")).toString(), QStringLiteral("intent_error"));
	QCOMPARE(plain.kind, QStringLiteral("error"));
}

void TestUlinCoreTypes::intentResultKeepsDisplay()
{
	IntentResult result = IntentResult::success(QStringLiteral("raw"));
	result.display = QStringLiteral("展示文本");

	QCOMPARE(result.toJson().value(QStringLiteral("display")).toString(),
		QStringLiteral("展示文本"));
}

void TestUlinCoreTypes::intentResultTruncatesLargeData()
{
	const QString huge(10000, QLatin1Char('x'));
	const IntentResult result = IntentResult::success(huge);

	const int budget = 200;
	const QJsonObject json = result.toJson(budget);
	const int bytes = QJsonDocument(json).toJson(QJsonDocument::Compact).size();
	QVERIFY2(bytes <= budget, qPrintable(QStringLiteral("实际 %1 字节").arg(bytes)));

	// 截断后仍是结构化对象，不是半个 JSON 字符串。
	const QJsonObject data = json.value(QStringLiteral("data")).toObject();
	QVERIFY(data.value(QStringLiteral("truncated")).toBool());
	// originalBytes 记的是被截对象的紧凑 JSON 长度（含 {"text":…} 外壳），不会小于正文。
	QVERIFY(data.value(QStringLiteral("originalBytes")).toInt() >= 10000);
}

void TestUlinCoreTypes::intentJsonRoundTrip()
{
	Intent intent;
	intent.name = QStringLiteral("demo");
	intent.description = QStringLiteral("示例");
	intent.prompt = QJsonArray{ QStringLiteral("A"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.q") } } };
	intent.skill = QStringLiteral("方法说明");
	intent.executor = QStringLiteral("native.echo");

	IntentParameter parameter;
	parameter.name = QStringLiteral("q");
	parameter.type = QStringLiteral("string");
	intent.parameters.append(parameter);

	ChainStep step;
	step.id = QStringLiteral("s1");
	step.intent = QStringLiteral("echo");
	ChainStep fallback;
	fallback.id = QStringLiteral("s2");
	fallback.intent = QStringLiteral("output");
	ChainBranch entry;
	entry.steps.append(step);
	ChainBranch branch;
	branch.steps.append(fallback);
	intent.chain.branches = { entry, branch };

	const Intent restored = Intent::fromJson(intent.toJson());

	QCOMPARE(restored.name, intent.name);
	QCOMPARE(restored.description, intent.description);
	QCOMPARE(restored.prompt, intent.prompt);
	QCOMPARE(restored.skill.toString(), QStringLiteral("方法说明"));
	QCOMPARE(restored.executor, QStringLiteral("native.echo"));
	QCOMPARE(restored.parameters.size(), 1);
	QCOMPARE(restored.parameters.at(0).name, QStringLiteral("q"));
	QCOMPARE(restored.chain.branches.size(), 2);
	QCOMPARE(restored.chain.branches.at(0).steps.size(), 1);
	QCOMPARE(restored.chain.branches.at(0).steps.at(0).id, QStringLiteral("s1"));
	QCOMPARE(restored.chain.branches.at(1).steps.size(), 1);
	QCOMPARE(restored.chain.branches.at(1).steps.at(0).id, QStringLiteral("s2"));
	QVERIFY(restored.hasChain());
}

void TestUlinCoreTypes::chainStepStripsDefVarValue()
{
	// 落盘的 defVar 只留声明，值由运行期填充 —— 否则会把一次运行的结果固化进定义。
	ChainStep step;
	step.id = QStringLiteral("s1");
	step.intent = QStringLiteral("echo");
	step.metadata = QJsonObject{
		{ QStringLiteral("defVar"), QJsonArray{
			QJsonObject{
				{ QStringLiteral("name"), QStringLiteral("v") },
				{ QStringLiteral("value"), 42 },
				{ QStringLiteral("description"), QStringLiteral("要填的东西") }
			}
		} }
	};

	const QJsonObject stored = step.toJson().value(QStringLiteral("metadata")).toObject()
		.value(QStringLiteral("defVar")).toArray().at(0).toObject();

	QVERIFY(!stored.contains(QStringLiteral("value")));
	QCOMPARE(stored.value(QStringLiteral("name")).toString(), QStringLiteral("v"));
	QCOMPARE(stored.value(QStringLiteral("description")).toString(), QStringLiteral("要填的东西"));
}

void TestUlinCoreTypes::chainFillsDefaultStepIds()
{
	const IntentChain chain = IntentChain::fromJson(QJsonObject{
		{ QStringLiteral("steps"), QJsonArray{
			QJsonObject{ { QStringLiteral("intent"), QStringLiteral("echo") } },
			QJsonObject{ { QStringLiteral("intent"), QStringLiteral("echo") } }
		} }
	});

	QCOMPARE(chain.branches.size(), 1);
	QCOMPARE(chain.branches.at(0).steps.size(), 2);
	QCOMPARE(chain.branches.at(0).steps.at(0).id, QStringLiteral("step_1"));
	QCOMPARE(chain.branches.at(0).steps.at(1).id, QStringLiteral("step_2"));
}

void TestUlinCoreTypes::chainBranchesJsonContract()
{
	const QJsonObject legacyEmpty{ { QStringLiteral("steps"), QJsonArray{} } };
	const IntentChain empty = IntentChain::fromJson(legacyEmpty);
	QVERIFY(empty.isEmpty());
	QVERIFY(empty.branches.isEmpty());
	Intent promptOnly;
	promptOnly.name = QStringLiteral("emptyChain");
	promptOnly.prompt = QStringLiteral("hi");
	promptOnly.chain = IntentChain::fromJson(legacyEmpty);
	QVERIFY(!promptOnly.hasChain());
	QVERIFY(!promptOnly.toJson().contains(QStringLiteral("chain")));

	const QJsonValue chainValue = QJsonDocument::fromJson(R"([
		[
			{"id":"read","intent":"read_file","arguments":{"path":{"$ref":"inputs.path"}}},
			{"intent":"echo","metadata":{"defVar":[{"name":"v","value":1,"description":"value"}]}}
		],
		[
			{"intent":"echo"},
			{"id":"step_1","intent":"output"}
		]
	])").array();
	Intent intent;
	intent.name = QStringLiteral("branched");
	intent.chain = IntentChain::fromJson(chainValue);
	QVERIFY(intent.hasChain());
	QCOMPARE(intent.chain.branches.size(), 2);
	QCOMPARE(intent.chain.branches.at(0).steps.size(), 2);
	QCOMPARE(intent.chain.branches.at(0).steps.at(0).id, QStringLiteral("read"));
	QCOMPARE(intent.chain.branches.at(0).steps.at(0).arguments.value(QStringLiteral("path")).toObject()
		.value(QStringLiteral("$ref")).toString(), QStringLiteral("inputs.path"));
	QCOMPARE(intent.chain.branches.at(0).steps.at(1).id, QStringLiteral("step_2"));
	QCOMPARE(intent.chain.branches.at(1).steps.size(), 2);
	QCOMPARE(intent.chain.branches.at(1).steps.at(0).id, QStringLiteral("step_3"));
	QCOMPARE(intent.chain.branches.at(1).steps.at(1).id, QStringLiteral("step_1"));

	const QJsonValue stored = intent.toJson().value(QStringLiteral("chain"));
	QVERIFY(stored.isArray());
	const QJsonArray branches = stored.toArray();
	QCOMPARE(branches.size(), 2);
	QVERIFY(branches.at(0).isArray());
	QCOMPARE(branches.at(0).toArray().size(), 2);
	QCOMPARE(branches.at(0).toArray().at(1).toObject().value(QStringLiteral("metadata")).toObject()
		.value(QStringLiteral("defVar")).toArray().at(0).toObject().value(QStringLiteral("value")), QJsonValue(QJsonValue::Undefined));
	QCOMPARE(branches.at(1).toArray().at(1).toObject().value(QStringLiteral("id")).toString(),
		QStringLiteral("step_1"));

	const Intent restored = Intent::fromJson(intent.toJson());
	QCOMPARE(restored.chain.branches.size(), 2);
	QCOMPARE(restored.chain.branches.at(1).steps.at(0).id, QStringLiteral("step_3"));
}

void TestUlinCoreTypes::chainStepOnFalseRoundTrip()
{
	// 缺省与 0 必须分开：0 是明确的“跳到分支 0”，不能当没有跳转。
	ChainStep absent;
	absent.id = QStringLiteral("s1");
	absent.intent = QStringLiteral("output");
	QVERIFY(!absent.toJson().contains(QStringLiteral("onFalse")));

	ChainStep zero;
	zero.id = QStringLiteral("s1");
	zero.intent = QStringLiteral("output");
	zero.onFalse = 0;
	const QJsonObject stored = zero.toJson();
	QVERIFY(stored.contains(QStringLiteral("onFalse")));
	QCOMPARE(stored.value(QStringLiteral("onFalse")).toInt(-1), 0);

	const ChainStep restored = ChainStep::fromJson(stored);
	QVERIFY(restored.onFalse.isDouble());
	QCOMPARE(restored.onFalse.toInt(), 0);
	QVERIFY(ChainStep::fromJson(QJsonObject{{QStringLiteral("id"), QStringLiteral("s1")},
		{QStringLiteral("intent"), QStringLiteral("output")}}).onFalse.isUndefined());

	// 非法类型不在读取时丢失，留给整图校验报明确错误。
	ChainStep invalid;
	invalid.id = QStringLiteral("s1");
	invalid.intent = QStringLiteral("output");
	invalid.onFalse = QStringLiteral("1");
	const QJsonObject invalidStored = invalid.toJson();
	QCOMPARE(invalidStored.value(QStringLiteral("onFalse")).toString(), QStringLiteral("1"));
	QCOMPARE(ChainStep::fromJson(invalidStored).onFalse.toString(), QStringLiteral("1"));
}

void TestUlinCoreTypes::chainShapeErrorsReported()
{
	// 链形状非法不能被静默丢成“无链”；保留诊断给图校验报错。
	const IntentChain badBranch = IntentChain::fromJson(QJsonArray{
		QJsonObject{{QStringLiteral("intent"), QStringLiteral("output")}}
	});
	QVERIFY(!badBranch.shapeError.isEmpty());
	QVERIFY(badBranch.branches.isEmpty());

	const IntentChain badStep = IntentChain::fromJson(
		QJsonDocument::fromJson(R"json([["not-an-object"]])json").array());
	QVERIFY(!badStep.shapeError.isEmpty());
	QVERIFY2(badStep.shapeError.contains(QStringLiteral("chain[0][0]")), qPrintable(badStep.shapeError));

	const IntentChain badLegacy = IntentChain::fromJson(QJsonObject{
		{QStringLiteral("steps"), QStringLiteral("not-an-array")}
	});
	QVERIFY(!badLegacy.shapeError.isEmpty());
	QVERIFY(badLegacy.shapeError.contains(QStringLiteral("chain.steps")));

	// 旧空链与旧单链仍然合法。
	QVERIFY(IntentChain::fromJson(QJsonObject{{QStringLiteral("steps"), QJsonArray{}}}).shapeError.isEmpty());
	QVERIFY(IntentChain::fromJson(QJsonValue::Undefined).shapeError.isEmpty());
}

void TestUlinCoreTypes::isTemplateEmptyCoversShapes()
{
	QVERIFY(isTemplateEmpty(QJsonValue(QJsonValue::Undefined)));
	QVERIFY(isTemplateEmpty(QJsonValue(QJsonValue::Null)));
	QVERIFY(isTemplateEmpty(QJsonValue(QString())));
	QVERIFY(isTemplateEmpty(QJsonValue(QStringLiteral("   "))));
	QVERIFY(isTemplateEmpty(QJsonValue(QJsonArray{})));
	QVERIFY(isTemplateEmpty(QJsonValue(QJsonObject{})));

	QVERIFY(!isTemplateEmpty(QJsonValue(QStringLiteral("x"))));
	QVERIFY(!isTemplateEmpty(QJsonValue(QJsonArray{ 1 })));
}
