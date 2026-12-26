#include "TestSessionCommands.h"

#include "network/SessionCommands.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

void TestSessionCommands::emptyArgsHasNoKeys()
{
	QVERIFY(SessionCommands::emptyArgs().isEmpty());
}

void TestSessionCommands::sessionListUsesUnderscoreRequest()
{
	// session/list 的参数名就是 `_request`（描述符如此），不是 request。
	const QJsonObject args = SessionCommands::sessionList();
	QCOMPARE(args.keys(), QStringList{ QStringLiteral("_request") });
}

void TestSessionCommands::sessionAddressSessionKind()
{
	const QJsonObject address = SessionCommands::sessionAddress(QStringLiteral("s1"));
	QCOMPARE(address.value(QStringLiteral("kind")).toString(), QStringLiteral("session"));
	QCOMPARE(address.value(QStringLiteral("sessionId")).toString(), QStringLiteral("s1"));
}

void TestSessionCommands::sessionAddressSubagentKind()
{
	const QJsonObject address = SessionCommands::sessionAddress(QStringLiteral("child"),
		QStringLiteral("parent"), QStringLiteral("explore"));

	QCOMPARE(address.value(QStringLiteral("kind")).toString(), QStringLiteral("subagent"));
	QCOMPARE(address.value(QStringLiteral("parentSessionId")).toString(), QStringLiteral("parent"));
	QCOMPARE(address.value(QStringLiteral("childSessionId")).toString(), QStringLiteral("child"));
	QCOMPARE(address.value(QStringLiteral("mode")).toString(), QStringLiteral("explore"));
}

void TestSessionCommands::sessionFollowDefaults()
{
	const QJsonObject request = SessionCommands::sessionFollow(QStringLiteral("s1"))
		.value(QStringLiteral("request")).toObject();

	QCOMPARE(request.value(QStringLiteral("address")).toObject()
		.value(QStringLiteral("sessionId")).toString(), QStringLiteral("s1"));
	QCOMPARE(request.value(QStringLiteral("assistantStream")).toBool(), true);
	QCOMPARE(request.value(QStringLiteral("maxMessages")).toInt(), SessionCommands::kHistoryMaxMessages);

	const QJsonObject window = request.value(QStringLiteral("turnWindow")).toObject();
	QCOMPARE(window.value(QStringLiteral("minMessages")).toInt(), SessionCommands::kHistoryMinMessages);
	QCOMPARE(window.value(QStringLiteral("minTurns")).toInt(), SessionCommands::kHistoryMinTurns);
}

void TestSessionCommands::sessionFollowCanDisableAssistantStream()
{
	const QJsonObject request = SessionCommands::sessionFollow(QStringLiteral("s1"), QString(),
		QString(), false).value(QStringLiteral("request")).toObject();

	// false 时整键省略：带了 assistantStream:false 语义相同，但服务端严格 codec 只认 true/缺省。
	QVERIFY(!request.contains(QStringLiteral("assistantStream")));
}

void TestSessionCommands::sessionPageOmitsOptionalArgs()
{
	const QJsonObject request = SessionCommands::sessionPage(QStringLiteral("s1"), 42)
		.value(QStringLiteral("request")).toObject();

	QCOMPARE(request.value(QStringLiteral("throughSeq")).toInt(), 42);
	QVERIFY(!request.contains(QStringLiteral("maxMessages")));
	QVERIFY(!request.contains(QStringLiteral("beforeSeq")));
	QVERIFY(!request.contains(QStringLiteral("turnWindow")));
}

void TestSessionCommands::sessionPageIncludesWindow()
{
	const QJsonObject request = SessionCommands::sessionPage(QStringLiteral("s1"), 42, 100, 8,
		QString(), QString(), 50, 2).value(QStringLiteral("request")).toObject();

	QCOMPARE(request.value(QStringLiteral("maxMessages")).toInt(), 100);
	QCOMPARE(request.value(QStringLiteral("beforeSeq")).toInt(), 8);
	const QJsonObject window = request.value(QStringLiteral("turnWindow")).toObject();
	QCOMPARE(window.value(QStringLiteral("minMessages")).toInt(), 50);
	QCOMPARE(window.value(QStringLiteral("minTurns")).toInt(), 2);
}

void TestSessionCommands::sessionPromptPlacesImagesFirst()
{
	const QJsonObject image{
		{ QStringLiteral("type"), QStringLiteral("image") },
		{ QStringLiteral("mediaType"), QStringLiteral("image/png") },
		{ QStringLiteral("data"), QStringLiteral("AAAA") }
	};
	const QJsonObject request = SessionCommands::sessionPrompt(QStringLiteral("s1"),
		QStringLiteral("看图"), QJsonArray{ image })
		.value(QStringLiteral("request")).toObject();

	QCOMPARE(request.value(QStringLiteral("sessionId")).toString(), QStringLiteral("s1"));
	QCOMPARE(request.value(QStringLiteral("mode")).toString(), QStringLiteral("queue"));
	// requestId 必须由客户端铸：服务端会把它落到那条用户消息上。
	QVERIFY(!request.value(QStringLiteral("requestId")).toString().isEmpty());

	const QJsonArray content = request.value(QStringLiteral("content")).toArray();
	QCOMPARE(content.size(), 2);
	QCOMPARE(content.at(0).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("image"));
	QCOMPARE(content.at(1).toObject().value(QStringLiteral("type")).toString(), QStringLiteral("text"));
	QCOMPARE(content.at(1).toObject().value(QStringLiteral("text")).toString(), QStringLiteral("看图"));
}

void TestSessionCommands::sessionPromptWithoutTextHasEmptyContent()
{
	const QJsonObject request = SessionCommands::sessionPrompt(QStringLiteral("s1"), QString())
		.value(QStringLiteral("request")).toObject();

	QVERIFY(request.value(QStringLiteral("content")).toArray().isEmpty());
}

void TestSessionCommands::sessionSelectModelOmitsEmptyEffort()
{
	const QJsonObject without = SessionCommands::sessionSelectModel(QStringLiteral("s1"),
		QStringLiteral("deepseek"), QStringLiteral("chat"))
		.value(QStringLiteral("request")).toObject();
	QVERIFY(!without.contains(QStringLiteral("reasoningEffort")));

	const QJsonObject with = SessionCommands::sessionSelectModel(QStringLiteral("s1"),
		QStringLiteral("deepseek"), QStringLiteral("chat"), QStringLiteral("high"))
		.value(QStringLiteral("request")).toObject();
	QCOMPARE(with.value(QStringLiteral("reasoningEffort")).toString(), QStringLiteral("high"));
}

void TestSessionCommands::sessionAttachmentUsesReferenceObject()
{
	// 0.3.0：request 里是完整的 ImageAttachmentRef，不再有扁平的 attachmentId。
	const QJsonObject attachment{
		{ QStringLiteral("attachmentId"), QStringLiteral("att1") },
		{ QStringLiteral("mediaType"), QStringLiteral("image/png") },
		{ QStringLiteral("bytes"), 123 },
		{ QStringLiteral("width"), 10 },
		{ QStringLiteral("height"), 20 }
	};
	const QJsonObject request = SessionCommands::sessionAttachment(QStringLiteral("s1"), attachment)
		.value(QStringLiteral("request")).toObject();

	QCOMPARE(request.value(QStringLiteral("sessionId")).toString(), QStringLiteral("s1"));
	QVERIFY(!request.contains(QStringLiteral("attachmentId")));
	QCOMPARE(request.value(QStringLiteral("attachment")).toObject(), attachment);
}

void TestSessionCommands::agentPresetSelectIsFlat()
{
	// agentPresets/select 是平铺的 agentId + agentPreset，不包 request。
	const QJsonObject args = SessionCommands::agentPresetSelect(QStringLiteral("a1"),
		QStringLiteral("preset-1"));

	QCOMPARE(args.keys(), QStringList({ QStringLiteral("agentId"), QStringLiteral("agentPreset") }));
	QCOMPARE(args.value(QStringLiteral("agentId")).toString(), QStringLiteral("a1"));
	QCOMPARE(args.value(QStringLiteral("agentPreset")).toString(), QStringLiteral("preset-1"));
}

void TestSessionCommands::settingsUpdateKeepsPatchOnly()
{
	const QJsonObject patch{ { QStringLiteral("selectedDefault"), QStringLiteral("ptc") } };
	const QJsonObject args = SessionCommands::settingsUpdate(QStringLiteral("ns"), patch);

	QCOMPARE(args.keys(), QStringList({ QStringLiteral("ns"), QStringLiteral("patch") }));
	QCOMPARE(args.value(QStringLiteral("patch")).toObject(), patch);
}

void TestSessionCommands::commandsExecuteSendsWholeLine()
{
	const QJsonObject args = SessionCommands::commandsExecute(QStringLiteral("s1"),
		QStringLiteral("/model gpt-5"));

	QCOMPARE(args.value(QStringLiteral("agentId")).toString(), QStringLiteral("s1"));
	QCOMPARE(args.value(QStringLiteral("line")).toString(), QStringLiteral("/model gpt-5"));
	// 该键必填（省略会被严格 codec 拒），本客户端恒为空数组。
	QVERIFY(args.contains(QStringLiteral("submittedAttachments")));
	QVERIFY(args.value(QStringLiteral("submittedAttachments")).toArray().isEmpty());
}

void TestSessionCommands::terminalCreateOmitsDefaultShell()
{
	const QJsonObject args = SessionCommands::terminalCreate(QStringLiteral("s1"),
		QStringLiteral("t1"), 120, 30);
	const QJsonObject request = args.value(QStringLiteral("request")).toObject();

	QCOMPARE(args.value(QStringLiteral("agentId")).toString(), QStringLiteral("s1"));
	QCOMPARE(request.value(QStringLiteral("id")).toString(), QStringLiteral("t1"));
	QCOMPARE(request.value(QStringLiteral("cols")).toInt(), 120);
	QCOMPARE(request.value(QStringLiteral("rows")).toInt(), 30);
	// 省略 = 用执行环境的默认 shell。
	QVERIFY(!request.contains(QStringLiteral("shellPath")));
}

void TestSessionCommands::terminalWriteKeepsCarriageReturn()
{
	// 回车必须是 CR：`\n` 只回显不执行，这条约定曾导致“输入了但没反应”。
	const QJsonObject args = SessionCommands::terminalWrite(QStringLiteral("s1"),
		QStringLiteral("t1"), QStringLiteral("att1"), QStringLiteral("ls\r"));

	QCOMPARE(args.value(QStringLiteral("data")).toString(), QStringLiteral("ls\r"));
	QCOMPARE(args.value(QStringLiteral("attachmentId")).toString(), QStringLiteral("att1"));
}

void TestSessionCommands::credentialsSetHasRefAndValue()
{
	const QJsonObject args = SessionCommands::credentialsSet(QStringLiteral("llm.x.apiKey"),
		QStringLiteral("sk-1"));
	QCOMPARE(args.keys(), QStringList({ QStringLiteral("ref"), QStringLiteral("value") }));
	QCOMPARE(args.value(QStringLiteral("value")).toString(), QStringLiteral("sk-1"));
}

void TestSessionCommands::eventsFromRecordsUnwrapsEvents()
{
	const QJsonArray records{
		QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("event") },
			{ QStringLiteral("event"), QJsonObject{
				{ QStringLiteral("seq"), 1 },
				{ QStringLiteral("type"), QStringLiteral("user/message") }
			} }
		}
	};

	const QJsonArray events = SessionCommands::eventsFromRecords(records);
	QCOMPARE(events.size(), 1);
	QCOMPARE(events.at(0).toObject().value(QStringLiteral("seq")).toInt(), 1);
	QCOMPARE(events.at(0).toObject().value(QStringLiteral("type")).toString(),
		QStringLiteral("user/message"));
}

void TestSessionCommands::eventsFromRecordsDropsSuperseded()
{
	const QJsonArray records{
		QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("event") },
			{ QStringLiteral("event"), QJsonObject{
				{ QStringLiteral("seq"), 1 },
				{ QStringLiteral("type"), QStringLiteral("assistant/message") }
			} }
		},
		QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("event") },
			{ QStringLiteral("event"), QJsonObject{
				{ QStringLiteral("seq"), 3 },
				{ QStringLiteral("type"), QStringLiteral("surface/replace") },
				{ QStringLiteral("surfaceOp"), QJsonObject{
					{ QStringLiteral("op"), QStringLiteral("replace") },
					{ QStringLiteral("startSeq"), 1 },
					{ QStringLiteral("endSeq"), 1 }
				} }
			} }
		}
	};

	const QJsonArray events = SessionCommands::eventsFromRecords(records);

	// 被替换的 seq 1 不再出现；替换事件本身保留，但内部记账字段要剥掉。
	for (const QJsonValue& value : events)
		QVERIFY(value.toObject().value(QStringLiteral("seq")).toInt() != 1);

	QCOMPARE(events.size(), 1);
	QVERIFY(!events.at(0).toObject().contains(QStringLiteral("surfaceOp")));
}

void TestSessionCommands::legacyRecordsWrapsBack()
{
	// 入参是记录（{type,event}），不是裸事件：归一化再包回去应当逐字段不变。
	const QJsonArray records{
		QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("event") },
			{ QStringLiteral("event"), QJsonObject{
				{ QStringLiteral("seq"), 1 },
				{ QStringLiteral("type"), QStringLiteral("user/message") }
			} }
		}
	};

	const QJsonArray roundTrip = SessionCommands::legacyRecords(records);
	QCOMPARE(roundTrip, records);
}
