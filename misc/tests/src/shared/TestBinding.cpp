#include "TestBinding.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace UlinCore;

namespace
{
IntentParameter parameter(const QString& name, const QString& type = QStringLiteral("string"),
	const QJsonValue& defaultValue = QJsonValue(QJsonValue::Undefined))
{
	IntentParameter item;
	item.name = name;
	item.type = type;
	item.defaultValue = defaultValue;
	return item;
}

ChainStep step(const QString& id, const QString& intent, const QJsonObject& arguments = QJsonObject())
{
	ChainStep item;
	item.id = id;
	item.intent = intent;
	item.arguments = arguments;
	return item;
}

QVector<ChainStep>& entrySteps(Intent& intent)
{
	if (intent.chain.branches.isEmpty())
		intent.chain.branches.append(ChainBranch{});
	return intent.chain.branches.first().steps;
}
} // namespace

void TestBinding::scopeResolvesNamespaces()
{
	UlinCoreScope scope;
	scope.inputs = QJsonObject{ { QStringLiteral("city"), QStringLiteral("Paris") } };
	scope.constants = QJsonObject{
		{ QStringLiteral("api"), QJsonObject{ { QStringLiteral("value"), QStringLiteral("k") } } }
	};
	scope.variables = QJsonObject{ { QStringLiteral("n"), 2 } };
	scope.steps = QJsonObject{
		{ QStringLiteral("s1"),
			QJsonObject{ { QStringLiteral("data"), QJsonObject{ { QStringLiteral("x"), 7 } } } } }
	};

	QString error;
	QCOMPARE(scope.resolve(QStringLiteral("inputs.city"), &error).toString(), QStringLiteral("Paris"));
	QVERIFY(error.isEmpty());

	QCOMPARE(scope.resolve(QStringLiteral("variables.n"), &error).toInt(), 2);
	QVERIFY(error.isEmpty());

	QCOMPARE(scope.resolve(QStringLiteral("steps.s1.data.x"), &error).toInt(), 7);
	QVERIFY(error.isEmpty());
}

void TestBinding::scopeUnwrapsConstantValue()
{
	// 常量在配置里是 { value, description }，$ref 取出来的是 value 本身。
	UlinCoreScope scope;
	scope.constants = QJsonObject{
		{ QStringLiteral("region"), QJsonObject{
			{ QStringLiteral("value"), QStringLiteral("cn") },
			{ QStringLiteral("description"), QStringLiteral("部署区域") }
		} }
	};

	QString error;
	QCOMPARE(scope.resolve(QStringLiteral("constants.region"), &error).toString(), QStringLiteral("cn"));
	QVERIFY(error.isEmpty());
}

void TestBinding::scopeResolvesArrayIndex()
{
	UlinCoreScope scope;
	scope.inputs = QJsonObject{ { QStringLiteral("list"), QJsonArray{ 10, 20 } } };

	QString error;
	QCOMPARE(scope.resolve(QStringLiteral("inputs.list.1"), &error).toInt(), 20);
	QVERIFY(error.isEmpty());

	QVERIFY(!scope.resolve(QStringLiteral("inputs.list.9"), &error).toInt());
	QVERIFY2(error.contains(QStringLiteral("array index invalid")), qPrintable(error));
}

void TestBinding::scopeUnknownNamespaceReportsError()
{
	UlinCoreScope scope;
	QString error;
	const QJsonValue value = scope.resolve(QStringLiteral("globals.x"), &error);

	QVERIFY(value.isUndefined());
	QVERIFY2(error.contains(QStringLiteral("unknown $ref namespace: globals")), qPrintable(error));
}

void TestBinding::scopeUndefinedVariableReportsHint()
{
	// 变量没定义时不能只说“找不到”：要提示加 defVar，否则模型无从修正。
	UlinCoreScope scope;
	QString error;
	scope.resolve(QStringLiteral("variables.total"), &error);

	QVERIFY2(error.contains(QStringLiteral("variable not defined: variables.total")), qPrintable(error));
	QVERIFY2(error.contains(QStringLiteral("defVar")), qPrintable(error));
}

void TestBinding::resolveValueExpandsNestedRefs()
{
	UlinCoreScope scope;
	scope.inputs = QJsonObject{
		{ QStringLiteral("x"), 1 },
		{ QStringLiteral("y"), QStringLiteral("two") }
	};

	const QJsonValue raw = QJsonObject{
		{ QStringLiteral("a"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.x") } } },
		{ QStringLiteral("b"), QJsonArray{ QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.y") } } } },
		{ QStringLiteral("c"), 3 }
	};

	QString error;
	const QJsonValue resolved = resolveValue(raw, scope, &error);
	QVERIFY(error.isEmpty());

	const QJsonObject object = resolved.toObject();
	QCOMPARE(object.value(QStringLiteral("a")).toInt(), 1);
	QCOMPARE(object.value(QStringLiteral("b")).toArray().at(0).toString(), QStringLiteral("two"));
	QCOMPARE(object.value(QStringLiteral("c")).toInt(), 3);
}

void TestBinding::renderTemplateJoinsArrayParts()
{
	UlinCoreScope scope;
	scope.inputs = QJsonObject{ { QStringLiteral("name"), QStringLiteral("ULin") } };

	const QJsonValue templ = QJsonArray{
		QStringLiteral("Hello, "),
		QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.name") } },
		QStringLiteral("!")
	};

	QString error;
	QCOMPARE(renderTemplate(templ, scope, &error), QStringLiteral("Hello, ULin!"));
	QVERIFY(error.isEmpty());
}

void TestBinding::renderTemplateRejectsNonStringPart()
{
	UlinCoreScope scope;
	QString error;
	const QString text = renderTemplate(QJsonArray{ 1 }, scope, &error);

	QVERIFY(text.isEmpty());
	QVERIFY2(error.contains(QStringLiteral("must be string or $ref")), qPrintable(error));
}

static QJsonObject withConditions(const QJsonArray& conditions)
{
	QJsonArray items;
	for (const auto& when : conditions)
		items.append(QJsonObject{{"when", when}});
	return {{"constraints", items}};
}

void TestBinding::evaluateConditionsOperators()
{
	UlinCoreScope scope;
	scope.inputs = QJsonObject{
		{ QStringLiteral("n"), 3 },
		{ QStringLiteral("text"), QStringLiteral("hello world") },
		{ QStringLiteral("list"), QJsonArray{ 1, 2, 3 } }
	};

	const auto ref = [](const QString& path) {
		return QJsonObject{ { QStringLiteral("$ref"), path } };
	};

	const QJsonArray conditions{
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("==") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.n")) },
			{ QStringLiteral("right"), 3 } },
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("!=") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.n")) },
			{ QStringLiteral("right"), 4 } },
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("contains") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.text")) },
			{ QStringLiteral("right"), QStringLiteral("world") } },
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("contains") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.list")) },
			{ QStringLiteral("right"), 2 } },
		QJsonObject{ { QStringLiteral("op"), QStringLiteral(">") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.n")) },
			{ QStringLiteral("right"), 2 } },
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("<=") },
			{ QStringLiteral("left"), ref(QStringLiteral("inputs.n")) },
			{ QStringLiteral("right"), 3 } }
	};

	QString error;
	QVERIFY(evaluateConstraints(withConditions(conditions), scope, &error));
	QVERIFY(error.isEmpty());
}

void TestBinding::evaluateConditionsRejectsUnknownOperator()
{
	UlinCoreScope scope;
	QString error;
	const QJsonArray conditions{
		QJsonObject{ { QStringLiteral("op"), QStringLiteral("~=") },
			{ QStringLiteral("left"), 1 }, { QStringLiteral("right"), 1 } }
	};
	const bool ok = evaluateConstraints(withConditions(conditions), scope, &error);

	QVERIFY(!ok);
	QVERIFY2(error.contains(QStringLiteral("unknown when operator: ~=")), qPrintable(error));
}

void TestBinding::evaluateConditionsRequiresNumbers()
{
	// 字符串比大小是常见的模型笔误，必须挡在求值阶段。
	UlinCoreScope scope;
	QString error;
	const QJsonArray conditions{
		QJsonObject{ { QStringLiteral("op"), QStringLiteral(">") },
			{ QStringLiteral("left"), QStringLiteral("a") },
			{ QStringLiteral("right"), QStringLiteral("b") } }
	};
	const bool ok = evaluateConstraints(withConditions(conditions), scope, &error);

	QVERIFY(!ok);
	QVERIFY2(error.contains(QStringLiteral("requires numbers")), qPrintable(error));
}

void TestBinding::evaluateConditionsRejectsMalformedCondition()
{
	UlinCoreScope scope;
	QString error;
	const bool ok = evaluateConstraints(withConditions({ 1 }), scope, &error);

	QVERIFY(!ok);
	QVERIFY2(error.contains(QStringLiteral("constraints[0]")), qPrintable(error));
}

void TestBinding::constraintsPairReasonsAndShortCircuit()
{
	UlinCoreScope scope;
	QString error;
	QVERIFY(evaluateConstraints({}, scope, &error));
	QVERIFY(evaluateConstraints(withConditions({}), scope, &error));
	const auto metadata = QJsonDocument::fromJson(R"({"constraints":[
		{"when":{"left":{"$ref":"inputs.n"},"op":">","right":0}},
		{"when":{"left":{"$ref":"inputs.n"},"op":"<","right":10},"because":"limit"}
	]})").object();
	scope.inputs["n"] = 5;
	QVERIFY(evaluateConstraints(metadata, scope, &error));
	scope.inputs["n"] = 0;
	QVERIFY(!evaluateConstraints(metadata, scope, &error));
	QVERIFY(error.contains("constraints[0]") && !error.contains("limit"));
	scope.inputs["n"] = 12;
	QVERIFY(!evaluateConstraints(metadata, scope, &error));
	QVERIFY(error.contains("constraints[1]") && error.contains("limit"));
	scope.inputs = {};
	QVERIFY(!evaluateConstraints(metadata, scope, &error));
	QVERIFY(error.contains("inputs.n") && !error.contains("condition not met"));
}

void TestBinding::constraintsValidateBeforeEvaluation()
{
	const auto bad = QJsonDocument::fromJson(R"([null,{},1,[],{"because":"alone"},{"when":[]},
		{"when":{"left":1,"op":"=="}},{"when":{"left":1,"op":"==","right":1},"because":false},
		{"when":{"left":{"$ref":2},"op":"==","right":1}},
		{"when":{"left":1,"op":"?","right":1}}])").array();
	QVERIFY(!validateConstraints({{"constraints", QJsonObject{}}}));
	QVERIFY(!validateConstraints({{"constraints", QJsonValue::Null}}));
	QVERIFY(!validateConstraints({{"when", QJsonArray{}}}));
	for (const auto& item : bad) {
		QString error;
		const auto first = QJsonDocument::fromJson(R"({"when":{"left":1,"op":"==","right":2}})").object();
		QVERIFY(!evaluateConstraints({{"constraints", QJsonArray{first, item}}}, {}, &error));
		QVERIFY2(error.contains("constraints[1]"), qPrintable(error));
	}
	QString error;
	QVERIFY(!evaluateConstraints(withConditions({QJsonObject{{"left","abc"},{"op","contains"},{"right",1}}}), {}, &error));
	QVERIFY(error.contains("requires"));
}

void TestBinding::constraintsCheckReferenceOrder()
{
	Intent intent;
	entrySteps(intent) = {step("read", "read_file"), step("save", "write_file")};
	auto& meta = entrySteps(intent).last().metadata;
	meta = QJsonDocument::fromJson(R"({"defConst":[{"name":"mark","value":"ERROR"}],
		"constraints":[{"when":{"left":{"$ref":"steps.read.content"},"op":"contains","right":{"$ref":"constants.mark"}}}]})").object();
	QString error;
	QVERIFY2(validateIntentReferences(intent, &error), qPrintable(error));
	entrySteps(intent).first().intent = "null";
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY(error.contains("skipped"));
	entrySteps(intent).first().intent = "read_file";
	entrySteps(intent).first().id = "other";
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY(error.contains("steps.read"));
	entrySteps(intent).first().id = "read";
	meta.remove("defConst");
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY(error.contains("constants.mark"));
}

void TestBinding::constraintsMigrateLegacy()
{
	auto json = QJsonDocument::fromJson(R"({"id":"read","constraints":{
		"when":[{"left":1,"op":"==","right":1}],"because":"reason"}})").object();
	const auto migrated = ChainStep::fromJson(json);
	QVERIFY(!migrated.toJson().contains("constraints"));
	QCOMPARE(migrated.metadata["constraints"].toArray().first().toObject()["because"].toString(), QString("reason"));
	QCOMPARE(ChainStep::fromJson(migrated.toJson()).metadata, migrated.metadata);
	json["metadata"] = migrated.metadata;
	const auto conflict = ChainStep::fromJson(json);
	QVERIFY(!evaluateConstraints(conflict.metadata, {}));
	QVERIFY(!validateConstraints(ChainStep::fromJson(conflict.toJson()).metadata));
	json.remove("metadata");
	json["constraints"] = QJsonObject{{"when", false}};
	QVERIFY(!validateConstraints(ChainStep::fromJson(json).metadata));
	const auto when = QJsonObject{{"left",1},{"op","=="},{"right",1}};
	for (const auto& conditions : { QJsonArray{}, QJsonArray{when,when} }) {
		json["constraints"] = QJsonObject{{"when",conditions},{"because","shared"}};
		const auto meta = ChainStep::fromJson(json).metadata;
		QCOMPARE(meta["legacyBecause"].toString(), QString("shared"));
		QCOMPARE(meta["constraints"].toArray().size(), conditions.size());
		QVERIFY(validateConstraints(meta));
	}
}

void TestBinding::constraintsRejectMisplacedArguments()
{
	for (const auto& key : { QStringLiteral("constraints"), QStringLiteral("when"), QStringLiteral("because") }) {
		Intent target;
		const QJsonObject arguments{{key, QJsonArray{}}};
		QString error;
		QJsonObject bound;
		QVERIFY(!bindParameters(target, arguments, &bound, &error));
		QVERIFY(error.contains("metadata.constraints"));
		target.parameters.append(parameter(key, "array"));
		QVERIFY(bindParameters(target, arguments, &bound, &error));
		QCOMPARE(bound, arguments);
	}
}

void TestBinding::bindParametersAppliesDefaults()
{
	Intent intent;
	intent.name = QStringLiteral("demo");
	intent.parameters = { parameter(QStringLiteral("a")),
		parameter(QStringLiteral("b"), QStringLiteral("integer"), 5) };

	QJsonObject bound;
	QString error;
	QVERIFY(bindParameters(intent, QJsonObject{ { QStringLiteral("a"), QStringLiteral("x") } },
		&bound, &error));
	QVERIFY(error.isEmpty());
	QCOMPARE(bound.value(QStringLiteral("a")).toString(), QStringLiteral("x"));
	QCOMPARE(bound.value(QStringLiteral("b")).toInt(), 5);
}

void TestBinding::bindParametersReportsMissing()
{
	Intent intent;
	intent.name = QStringLiteral("demo");
	intent.parameters = { parameter(QStringLiteral("a")), parameter(QStringLiteral("b")) };

	QJsonObject bound;
	QString error;
	QVERIFY(!bindParameters(intent, QJsonObject(), &bound, &error));
	QVERIFY2(error.contains(QStringLiteral("missing required parameter(s): a, b")), qPrintable(error));
}

void TestBinding::parametersSchemaMarksRequired()
{
	Intent intent;
	intent.parameters = { parameter(QStringLiteral("a")),
		parameter(QStringLiteral("b"), QStringLiteral("integer"), 5) };

	const QJsonObject schema = parametersSchema(intent.parameters, false);

	QCOMPARE(schema.value(QStringLiteral("type")).toString(), QStringLiteral("object"));
	const QJsonArray required = schema.value(QStringLiteral("required")).toArray();
	QCOMPARE(required.size(), 1);
	QCOMPARE(required.at(0).toString(), QStringLiteral("a"));

	const QJsonObject properties = schema.value(QStringLiteral("properties")).toObject();
	QCOMPARE(properties.value(QStringLiteral("b")).toObject().value(QStringLiteral("default")).toInt(), 5);
}

void TestBinding::parametersSchemaAllowsRefs()
{
	Intent intent;
	intent.parameters = { parameter(QStringLiteral("a")) };

	const QJsonObject property = parametersSchema(intent.parameters, true)
		.value(QStringLiteral("properties")).toObject()
		.value(QStringLiteral("a")).toObject();

	// 允许引用时属性是 anyOf[字面量, {"$ref": ...}]，不能再是单层 type。
	const QJsonArray anyOf = property.value(QStringLiteral("anyOf")).toArray();
	QCOMPARE(anyOf.size(), 2);
	QCOMPARE(anyOf.at(1).toObject().value(QStringLiteral("required")).toArray().at(0).toString(),
		QStringLiteral("$ref"));
}

void TestBinding::inferParametersTypes()
{
	const QVector<IntentParameter> parameters = inferParameters(QJsonObject{
		{ QStringLiteral("s"), QStringLiteral("x") },
		{ QStringLiteral("i"), 2 },
		{ QStringLiteral("f"), 2.5 },
		{ QStringLiteral("b"), true },
		{ QStringLiteral("o"), QJsonObject{} },
		{ QStringLiteral("a"), QJsonArray{} },
		{ QStringLiteral("n"), QJsonValue(QJsonValue::Null) }
	});

	QHash<QString, QString> types;
	for (const IntentParameter& item : parameters)
		types.insert(item.name, item.type);

	QCOMPARE(types.value(QStringLiteral("s")), QStringLiteral("string"));
	QCOMPARE(types.value(QStringLiteral("i")), QStringLiteral("integer"));
	QCOMPARE(types.value(QStringLiteral("f")), QStringLiteral("number"));
	QCOMPARE(types.value(QStringLiteral("b")), QStringLiteral("boolean"));
	QCOMPARE(types.value(QStringLiteral("o")), QStringLiteral("object"));
	QCOMPARE(types.value(QStringLiteral("a")), QStringLiteral("array"));
	QCOMPARE(types.value(QStringLiteral("n")), QStringLiteral("null"));

	// 生成参数不保留默认值：调用方必须写齐。
	for (const IntentParameter& item : parameters)
		QVERIFY(item.defaultValue.isUndefined());
}

void TestBinding::jsonTypeNameCoversScalars()
{
	QCOMPARE(jsonTypeName(QJsonValue(1)), QStringLiteral("integer"));
	QCOMPARE(jsonTypeName(QJsonValue(1.5)), QStringLiteral("number"));
	QCOMPARE(jsonTypeName(QJsonValue(true)), QStringLiteral("boolean"));
	QCOMPARE(jsonTypeName(QJsonValue(QStringLiteral("x"))), QStringLiteral("string"));
	QCOMPARE(jsonTypeName(QJsonValue(QJsonValue::Null)), QStringLiteral("null"));
	QCOMPARE(jsonTypeName(QJsonValue(QJsonObject{})), QStringLiteral("object"));
	QCOMPARE(jsonTypeName(QJsonValue(QJsonArray{})), QStringLiteral("array"));
}

void TestBinding::validateRuleDependentRejectsBareLiteral()
{
	Intent intent;
	intent.name = QStringLiteral("t");
	entrySteps(intent).append(step(QStringLiteral("s1"), QStringLiteral("echo"),
		QJsonObject{ { QStringLiteral("x"), 1 } }));

	QString error;
	QVERIFY(validateRuleDependent(intent, QJsonObject(), &error));
	QVERIFY(error.isEmpty());

	QString strictError;
	QVERIFY(!validateRuleDependent(intent, QJsonObject{ { QStringLiteral("allowBareLiterals"), false } },
		&strictError));
	QVERIFY2(strictError.contains(QStringLiteral("bare literal in step.arguments: s1.x")),
		qPrintable(strictError));

	Intent branched;
	branched.name = QStringLiteral("t");
	ChainBranch later;
	later.steps.append(step(QStringLiteral("s2"), QStringLiteral("echo"), QJsonObject{ { QStringLiteral("x"), 1 } }));
	branched.chain.branches.append(later);
	QString branchError;
	QVERIFY(!validateRuleDependent(branched, QJsonObject{ { QStringLiteral("allowBareLiterals"), false } },
		&branchError));
	QVERIFY2(branchError.contains(QStringLiteral("s2.x")), qPrintable(branchError));
}

void TestBinding::validateRuleDependentSkipsOutputStep()
{
	// output 的 template 是展示文本，不是要传给 executor 的裸数据。
	Intent intent;
	intent.name = QStringLiteral("t");
	entrySteps(intent).append(step(QStringLiteral("s1"), QStringLiteral("output"),
		QJsonObject{ { QStringLiteral("template"), QStringLiteral("done") } }));

	QString error;
	QVERIFY(validateRuleDependent(intent, QJsonObject{ { QStringLiteral("allowBareLiterals"), false } },
		&error));
	QVERIFY(error.isEmpty());
}

void TestBinding::validateIntentReferencesAcceptsPriorStep()
{
	Intent intent;
	intent.name = QStringLiteral("chain");
	intent.parameters = { parameter(QStringLiteral("q")) };
	intent.prompt = QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.q") } };

	ChainStep first = step(QStringLiteral("s0"), QStringLiteral("echo"));
	first.metadata = QJsonObject{
		{ QStringLiteral("defConst"), QJsonArray{
			QJsonObject{ { QStringLiteral("name"), QStringLiteral("k") }, { QStringLiteral("value"), 1 } }
		} }
	};
	entrySteps(intent).append(first);
	entrySteps(intent).append(step(QStringLiteral("s1"), QStringLiteral("echo"), QJsonObject{
		{ QStringLiteral("fromStep"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("steps.s0.data.x") } } },
		{ QStringLiteral("fromConst"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("constants.k") } } }
	}));

	QString error;
	QVERIFY2(validateIntentReferences(intent, &error), qPrintable(error));
	QVERIFY(error.isEmpty());
}

void TestBinding::validateIntentReferencesRejectsUnknownInput()
{
	Intent intent;
	intent.name = QStringLiteral("t");
	intent.prompt = QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.missing") } };

	QString error;
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY2(error.contains(QStringLiteral("unknown input in $ref: inputs.missing")), qPrintable(error));

	Intent branched;
	branched.name = QStringLiteral("t");
	ChainBranch later;
	later.steps.append(step(QStringLiteral("s0"), QStringLiteral("echo"), QJsonObject{
		{ QStringLiteral("x"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.missing") } } }
	}));
	branched.chain.branches.append(later);
	QString branchError;
	QVERIFY(!validateIntentReferences(branched, &branchError));
	QVERIFY2(branchError.contains(QStringLiteral("inputs.missing")), qPrintable(branchError));
}

void TestBinding::validateIntentReferencesRejectsForwardStepRef()
{
	Intent intent;
	intent.name = QStringLiteral("t");
	entrySteps(intent).append(step(QStringLiteral("s0"), QStringLiteral("echo"), QJsonObject{
		{ QStringLiteral("x"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("steps.s1.data") } } }
	}));
	entrySteps(intent).append(step(QStringLiteral("s1"), QStringLiteral("echo")));

	QString error;
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY2(error.contains(QStringLiteral("not prior")), qPrintable(error));
}

void TestBinding::validateIntentReferencesRejectsDuplicateStepId()
{
	Intent intent;
	intent.name = QStringLiteral("t");
	entrySteps(intent).append(step(QStringLiteral("dup"), QStringLiteral("echo")));
	entrySteps(intent).append(step(QStringLiteral("dup"), QStringLiteral("echo")));

	QString error;
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY2(error.contains(QStringLiteral("duplicate chain step id: dup")), qPrintable(error));
}

void TestBinding::validateIntentReferencesRejectsDefVarWithoutDescription()
{
	// defVar 的 description 是给“填值回合”看的，缺了模型无法知道要填什么。
	Intent intent;
	intent.name = QStringLiteral("t");
	ChainStep producer = step(QStringLiteral("s0"), QStringLiteral("echo"));
	producer.metadata = QJsonObject{
		{ QStringLiteral("defVar"), QJsonArray{
			QJsonObject{ { QStringLiteral("name"), QStringLiteral("v") } }
		} }
	};
	entrySteps(intent).append(producer);

	QString error;
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY2(error.contains(QStringLiteral("defVar v requires a description")), qPrintable(error));
}

void TestBinding::validateIntentReferencesRejectsSkippedStepRef()
{
	// 被 asPrompt/asSkill 标记的步骤只产出内容、不进池，后续不能引用它的结果。
	Intent intent;
	intent.name = QStringLiteral("t");
	ChainStep review = step(QStringLiteral("s0"), QStringLiteral("echo"));
	review.metadata = QJsonObject{
		{ QStringLiteral("tags"), QJsonArray{ QStringLiteral("asPrompt") } }
	};
	entrySteps(intent).append(review);
	entrySteps(intent).append(step(QStringLiteral("s1"), QStringLiteral("echo"), QJsonObject{
		{ QStringLiteral("x"), QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("steps.s0.data") } } }
	}));

	QString error;
	QVERIFY(!validateIntentReferences(intent, &error));
	QVERIFY2(error.contains(QStringLiteral("reference to skipped step")), qPrintable(error));
}
