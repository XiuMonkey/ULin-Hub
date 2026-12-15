#include "TestUlinCoreTypes.h"

#include "common/agent/ulincore/types/Types.h"
#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace UlinCore;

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
	intent.chain.steps.append(step);

	const Intent restored = Intent::fromJson(intent.toJson());

	QCOMPARE(restored.name, intent.name);
	QCOMPARE(restored.description, intent.description);
	QCOMPARE(restored.prompt, intent.prompt);
	QCOMPARE(restored.skill.toString(), QStringLiteral("方法说明"));
	QCOMPARE(restored.executor, QStringLiteral("native.echo"));
	QCOMPARE(restored.parameters.size(), 1);
	QCOMPARE(restored.parameters.at(0).name, QStringLiteral("q"));
	QCOMPARE(restored.chain.steps.size(), 1);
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

	QCOMPARE(chain.steps.size(), 2);
	QCOMPARE(chain.steps.at(0).id, QStringLiteral("step_1"));
	QCOMPARE(chain.steps.at(1).id, QStringLiteral("step_2"));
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
