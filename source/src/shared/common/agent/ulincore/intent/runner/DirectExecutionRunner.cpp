#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/FillerRunner.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnInvoker.h"

#include <QEventLoop>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreDirectExecutionRunner::run(const Intent& intent, const QJsonObject& args,
	const QString& rawText, const QJsonObject& bindings)
{
	UlinCoreKernel* k = m_kernel;
	k->m_session->appendUserText(rawText);
	k->m_turnInvoker->m_running = true;
	k->m_turnInvoker->m_cancelled = false;
	k->m_turnInvoker->m_steps = 0;
	k->m_turnInvoker->m_turnUsage = Usage();
	k->m_turnInvoker->m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	++k->m_turnInvoker->m_generation;

	const QString callId = QStringLiteral("intent-") + k->m_turnInvoker->m_turnId;
	k->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), k->m_turnInvoker->m_turnId },
		{ QStringLiteral("text"), rawText },
		{ QStringLiteral("intent"), intent.name },
		{ QStringLiteral("arguments"), args }
	});
	emit k->turnStarted(k->m_turnInvoker->m_turnId);
	emit k->intentCallStarted(k->m_turnInvoker->m_turnId, callId, intent.name, args);
	k->journal(QStringLiteral("tool/call"), QJsonObject{
		{ QStringLiteral("turnId"), k->m_turnInvoker->m_turnId },
		{ QStringLiteral("callId"), callId },
		{ QStringLiteral("name"), intent.name },
		{ QStringLiteral("arguments"), args }
	});

	const int generation = k->m_turnInvoker->m_generation;
	ExecutorContext context = k->m_options.intentContext;
	context.variables = bindings;
	context.kernel = k;
	QPointer<UlinCoreKernel> self(k);
	auto resolver = [k](const QString& name) { return k->m_intents.find(name); };
	auto fillerRunner = k->m_fillerRunner.get();
	auto filler = [fillerRunner](const QJsonObject& request, const QJsonObject& context,
		QJsonValue* value, QString* error) {
		return fillerRunner->fill(request, context, value, error);
	};
	k->m_shapeRunner->execute(intent, args, context, resolver, filler,
		[self, this, generation, callId, intent, args](const IntentResult& result) {
			if (!self)
				return;
			QMetaObject::invokeMethod(self.data(),
				[self, this, generation, callId, intent, args, result]() {
					if (self)
						finish(generation, callId, intent, args, result);
				},
				Qt::QueuedConnection);
		});
}

void UlinCoreDirectExecutionRunner::finish(int generation, const QString& callId,
	const Intent& intent, const QJsonObject& args, const IntentResult& result)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != k->m_turnInvoker->m_generation || !k->m_turnInvoker->m_running || k->m_turnInvoker->m_cancelled)
		return;

	QString content = truncatedResultText(k->m_options, result, QStringLiteral("intent failed"));

	IntentResult stored = result;
	stored.content = content;
	k->journal(QStringLiteral("tool/result"), QJsonObject{
		{ QStringLiteral("turnId"), k->m_turnInvoker->m_turnId },
		{ QStringLiteral("callId"), callId },
		{ QStringLiteral("name"), intent.name },
		{ QStringLiteral("ok"), result.ok },
		{ QStringLiteral("content"), content }
	});
	emit k->intentCallFinished(k->m_turnInvoker->m_turnId, callId, intent.name, stored);

	if (!result.ok) {
		k->m_turnInvoker->finishTurn(generation, false, result.error, QString(), false);
		return;
	}

	if (!content.isEmpty() && content != QStringLiteral("ok")) {
		Message assistant = Message::assistant(content);
		k->m_session->append(assistant);
		emit k->assistantMessage(assistant);
		k->journal(QStringLiteral("assistant/message"), QJsonObject{
			{ QStringLiteral("turnId"), k->m_turnInvoker->m_turnId },
			{ QStringLiteral("text"), content }
		});
	}
	k->m_turnInvoker->finishTurn(generation, true, QString(), content, false);
}

} // namespace UlinCore
