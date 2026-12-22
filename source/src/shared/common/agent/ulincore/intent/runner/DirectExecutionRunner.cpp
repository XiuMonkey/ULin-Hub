#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"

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
	const int generation = k->m_turnFulfiller->m_generation;
	const QString callId = QStringLiteral("intent-%1-%2").arg(k->m_turnFulfiller->m_turnId).arg(generation);
	emit k->intentFulfilmentStarted(k->m_turnFulfiller->m_turnId, callId, intent.name, args);
	k->journal(QStringLiteral("tool/call"), QJsonObject{
		{ QStringLiteral("turnId"), k->m_turnFulfiller->m_turnId },
		{ QStringLiteral("callId"), callId },
		{ QStringLiteral("name"), intent.name },
		{ QStringLiteral("arguments"), args }
	});

	if (generation != k->m_turnFulfiller->m_generation || !k->running())
		return;
	ExecutorContext context = k->m_options.intentContext;
	context.variables = bindings;
	context.kernel = k;
	QPointer<UlinCoreKernel> self(k);
	k->m_shapeRunner->execute(intent, args, context, FulfilmentSource::UserText,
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
	if (generation != k->m_turnFulfiller->m_generation || !k->m_turnFulfiller->m_running || k->m_turnFulfiller->m_cancelled)
		return;

	QString content = truncatedResultText(k->m_options, result, QStringLiteral("intent failed"));

	IntentResult stored = result;
	stored.content = content;
	k->journal(QStringLiteral("tool/result"), QJsonObject{
		{ QStringLiteral("turnId"), k->m_turnFulfiller->m_turnId },
		{ QStringLiteral("callId"), callId },
		{ QStringLiteral("name"), intent.name },
		{ QStringLiteral("ok"), result.ok },
		{ QStringLiteral("content"), content }
	});
	emit k->intentFulfilmentFinished(k->m_turnFulfiller->m_turnId, callId, intent.name, stored);

	if (!result.ok) {
		k->m_turnFulfiller->finishTurn(generation, false, result.error, QString(), false);
		return;
	}

	if (!content.isEmpty() && content != QStringLiteral("ok")) {
		Message assistant = Message::assistant(content);
		k->m_session->append(assistant);
		emit k->assistantMessage(assistant);
		k->journal(QStringLiteral("assistant/message"), QJsonObject{
			{ QStringLiteral("turnId"), k->m_turnFulfiller->m_turnId },
			{ QStringLiteral("text"), content }
		});
	}
	k->m_turnFulfiller->finishTurn(generation, true, QString(), content, false);
}

} // namespace UlinCore
