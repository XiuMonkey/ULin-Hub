#include "TestIntuition.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/core/Session.h"
#include "common/agent/ulincore/intuition/ContextInjector.h"
#include "common/agent/ulincore/model/Model.h"

#include <QTest>

#include <memory>

using namespace UlinCore;

namespace
{
QStringList messageTexts(const QList<Message>& messages)
{
	QStringList result;
	for (const Message& message : messages)
		result.append(message.text);
	return result;
}

Message systemMessage(const QString& text)
{
	Message message;
	message.role = Role::System;
	message.text = text;
	return message;
}

class RecordingModel final : public UlinCoreModel
{
public:
	QList<ModelRequest> requests;

	QString name() const override { return QStringLiteral("intuition-injection-capture"); }
	void start(const ModelRequest& request, const ModelCallbacks&) override
	{
		requests.append(request);
	}
	void cancel() override {}
};
}

void TestIntuition::beforeNextOutputEntersNextRequestAtTail()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("question"));
	Intuition::UlinCoreContextInjector injector(&session);
	const auto id = injector.injectBeforeNextModelOutput(
		systemMessage(QStringLiteral("<intuition>consider checking receipts</intuition>")),
		QStringLiteral("unit-test"));
	QVERIFY(id != Intuition::InvalidContextInjectionId);
	QCOMPARE(injector.pendingCount(), 1);

	const QList<Message> first = injector.apply(session.messages());
	QCOMPARE(messageTexts(first),
		QStringList({ QStringLiteral("question"), QStringLiteral("<intuition>consider checking receipts</intuition>") }));
	QCOMPARE(first.at(1).role, Role::System);

	// 第一次模型请求后锚点已经固定：后续追加的 assistant 消息应排在注入内容之后。
	session.append(Message::assistant(QStringLiteral("answer")));
	const QList<Message> second = injector.apply(session.messages());
	QCOMPARE(messageTexts(second),
		QStringList({ QStringLiteral("question"), QStringLiteral("<intuition>consider checking receipts</intuition>"),
			QStringLiteral("answer") }));

	QVERIFY(injector.remove(id));
	QCOMPARE(injector.pendingCount(), 0);
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("question"), QStringLiteral("answer") }));
}

void TestIntuition::afterCurrentOutputStaysAfterToolResponses()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("run the check"));
	session.append(Message::assistant(QStringLiteral("calling a tool")));
	Intuition::UlinCoreContextInjector injector(&session);
	QVERIFY(injector.injectAfterCurrentOutput(systemMessage(QStringLiteral("observation hint")),
		QStringLiteral("unit-test")) != Intuition::InvalidContextInjectionId);

	// 当前输出带 tool call 时，注入不能插入 assistant 和其 tool result 之间。
	session.append(Message::intentResult(QStringLiteral("call-1"), QStringLiteral("read_file"),
		QStringLiteral("tool result"), false));
	const QList<Message> applied = injector.apply(session.messages());
	QCOMPARE(messageTexts(applied),
		QStringList({ QStringLiteral("run the check"), QStringLiteral("calling a tool"),
			QStringLiteral("tool result"), QStringLiteral("observation hint") }));
	QCOMPARE(applied.at(1).role, Role::Assistant);
	QCOMPARE(applied.at(2).role, Role::IntentResponse);
	QCOMPARE(applied.at(3).role, Role::System);
}

void TestIntuition::afterCurrentOutputBeforeNextUserText()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("first question"));
	session.append(Message::assistant(QStringLiteral("first answer")));
	Intuition::UlinCoreContextInjector injector(&session);
	QVERIFY(injector.injectAfterCurrentOutput(systemMessage(QStringLiteral("post-answer note"))) !=
		Intuition::InvalidContextInjectionId);

	session.appendUserText(QStringLiteral("next question"));
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("first question"), QStringLiteral("first answer"),
			QStringLiteral("post-answer note"), QStringLiteral("next question") }));
}

void TestIntuition::insertAtExplicitPositionAndRemove()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("one"));
	session.append(Message::assistant(QStringLiteral("two")));
	Intuition::UlinCoreContextInjector injector(&session);
	const auto id = injector.injectAfterContextMessage(0, Message::user(QStringLiteral("between")),
		QStringLiteral("unit-test"));
	QVERIFY(id != Intuition::InvalidContextInjectionId);
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("one"), QStringLiteral("between"), QStringLiteral("two") }));
	QVERIFY(injector.remove(id));
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("one"), QStringLiteral("two") }));

	QVERIFY(injector.injectAfterContextMessage(1, systemMessage(QStringLiteral("after end"))) !=
		Intuition::InvalidContextInjectionId);
	injector.clear();
	QCOMPARE(injector.pendingCount(), 0);
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("one"), QStringLiteral("two") }));
}

void TestIntuition::invalidAfterCurrentOutputDoesNotQueue()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("no assistant output yet"));
	Intuition::UlinCoreContextInjector injector(&session);
	QCOMPARE(injector.injectAfterCurrentOutput(systemMessage(QStringLiteral("must not queue"))),
		Intuition::InvalidContextInjectionId);
	QCOMPARE(injector.injectAfterContextMessage(99, systemMessage(QStringLiteral("out of range"))),
		Intuition::InvalidContextInjectionId);
	QCOMPARE(injector.pendingCount(), 0);
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("no assistant output yet") }));
}

void TestIntuition::sessionResetDropsPendingInjections()
{
	UlinCoreSession session;
	session.appendUserText(QStringLiteral("old context"));
	Intuition::UlinCoreContextInjector injector(&session);
	QVERIFY(injector.injectBeforeNextModelOutput(systemMessage(QStringLiteral("old hint"))) !=
		Intuition::InvalidContextInjectionId);
	QCOMPARE(injector.apply(session.messages()).size(), 2);

	session.clear();
	session.appendUserText(QStringLiteral("new context"));
	QCOMPARE(injector.pendingCount(), 0);
	QCOMPARE(messageTexts(injector.apply(session.messages())),
		QStringList({ QStringLiteral("new context") }));
}

void TestIntuition::kernelRequestShowsOverlayWithoutMutatingSession()
{
	auto model = std::make_shared<RecordingModel>();
	UlinCoreKernel kernel;
	kernel.setModel(model);
	QVERIFY(kernel.contextInjector().injectBeforeNextModelOutput(
		systemMessage(QStringLiteral("<intuition>probe</intuition>")), QStringLiteral("unit-test")) !=
		Intuition::InvalidContextInjectionId);

	kernel.run(QStringLiteral("hello"));
	QTRY_COMPARE(model->requests.size(), 1);
	const ModelRequest request = model->requests.first();
	QCOMPARE(messageTexts(request.messages),
		QStringList({ QStringLiteral("hello"), QStringLiteral("<intuition>probe</intuition>") }));
	QCOMPARE(request.messages.last().role, Role::System);
	QCOMPARE(kernel.session()->messages().size(), 1);
	QCOMPARE(kernel.session()->messages().first().role, Role::User);
	kernel.cancel();
}
