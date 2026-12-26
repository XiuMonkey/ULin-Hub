#include "TestUlinCoreSession.h"

#include "common/agent/ulincore/core/Session.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTest>

using namespace UlinCore;

void TestUlinCoreSession::defaultIdIsGenerated()
{
	const UlinCoreSession session;
	QVERIFY(!session.id().isEmpty());
}

void TestUlinCoreSession::explicitIdIsKept()
{
	const UlinCoreSession session(QStringLiteral("session-1"));
	QCOMPARE(session.id(), QStringLiteral("session-1"));
}

void TestUlinCoreSession::appendFillsCreatedAtAndEmits()
{
	UlinCoreSession session(QStringLiteral("s"));
	QSignalSpy appended(&session, &UlinCoreSession::messageAppended);
	QSignalSpy changed(&session, &UlinCoreSession::changed);

	Message message;
	message.role = Role::Assistant;
	message.text = QStringLiteral("hi");
	session.append(message);

	QCOMPARE(session.messages().size(), 1);
	// createdAt 为 0 时必须由账本补齐，否则 UI 的时间线排序会全落到 1970。
	QVERIFY(session.messages().at(0).createdAt > 0);
	QCOMPARE(appended.count(), 1);
	QCOMPARE(changed.count(), 1);
}

void TestUlinCoreSession::lastUserTextSkipsAssistant()
{
	UlinCoreSession session(QStringLiteral("s"));
	QVERIFY(session.lastUserText().isEmpty());

	session.appendUserText(QStringLiteral("q1"));
	session.append(Message::assistant(QStringLiteral("a1")));
	session.append(Message::intentResult(QStringLiteral("c1"), QStringLiteral("echo"),
		QStringLiteral("r1"), false));
	session.appendUserText(QStringLiteral("q2"));

	QCOMPARE(session.lastUserText(), QStringLiteral("q2"));
}

void TestUlinCoreSession::usageAccumulatesAndClearResets()
{
	UlinCoreSession session(QStringLiteral("s"));
	session.addUsage(Usage{ 3, 4 });
	session.addUsage(Usage{ 1, 1 });
	QCOMPARE(session.usage().totalTokens(), 9);

	session.appendUserText(QStringLiteral("q"));
	session.clear();

	QVERIFY(session.messages().isEmpty());
	QCOMPARE(session.usage().totalTokens(), 0);
}

void TestUlinCoreSession::snapshotRestoreRoundTrip()
{
	UlinCoreSession session(QStringLiteral("s1"));
	session.setSystemPrompt(QStringLiteral("系统提示"));
	session.appendUserText(QStringLiteral("问题"));
	session.append(Message::assistant(QStringLiteral("回答")));
	session.addUsage(Usage{ 3, 4 });

	const QJsonObject snapshot = session.snapshot();

	UlinCoreSession restored(QStringLiteral("other"));
	QSignalSpy changed(&restored, &UlinCoreSession::changed);
	QVERIFY(restored.restore(snapshot));

	QCOMPARE(restored.id(), QStringLiteral("s1"));
	QCOMPARE(restored.systemPrompt(), QStringLiteral("系统提示"));
	QCOMPARE(restored.messages().size(), 2);
	QCOMPARE(restored.messages().at(0).text, QStringLiteral("问题"));
	QVERIFY(restored.messages().at(1).role == Role::Assistant);
	QCOMPARE(restored.usage().totalTokens(), 7);
	QCOMPARE(changed.count(), 1);
}

void TestUlinCoreSession::restoreWithoutIdKeepsCurrent()
{
	// 快照里没有 id 时沿用当前会话：恢复一份历史不能把会话身份也换掉。
	UlinCoreSession session(QStringLiteral("keep"));

	QVERIFY(session.restore(QJsonObject{
		{ QStringLiteral("messages"), QJsonArray{
			QJsonObject{ { QStringLiteral("role"), QStringLiteral("user") },
				{ QStringLiteral("text"), QStringLiteral("x") } }
		} }
	}));

	QCOMPARE(session.id(), QStringLiteral("keep"));
	QCOMPARE(session.messages().size(), 1);
	QVERIFY(session.systemPrompt().isEmpty());
}
