#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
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
bool UlinCoreFillRunner::runFillBlocking(const QJsonObject& request, const QJsonObject& context,
	QJsonValue* value, QString* error)
{
	UlinCoreKernel* k = m_kernel;
	if (!k->m_turnInvoker->m_running || k->m_turnInvoker->m_cancelled) {
		if (error)
			*error = QStringLiteral("cannot fill variables while the turn is not running");
		return false;
	}
	m_fillPending = true;
	m_fillRequests = QJsonArray{ request };
	m_fillEvidence = context;
	m_fillValues = QJsonObject();
	m_fillReminder.clear();
	m_fillRounds = 0;
	m_fillIdleRounds = 0;
	m_fillBlockingValue = QJsonValue();
	m_fillBlockingError.clear();

	QEventLoop loop;
	m_fillLoop = &loop;
	startFillStep(k->m_turnInvoker->m_generation);
	if (m_fillPending)
		loop.exec();
	m_fillLoop = nullptr;
	m_fillPending = false;

	if (!m_fillBlockingError.isEmpty()) {
		if (error)
			*error = m_fillBlockingError;
		return false;
	}
	if (value)
		*value = m_fillBlockingValue;
	m_fillRequests = QJsonArray();
	m_fillEvidence = QJsonObject();
	m_fillValues = QJsonObject();
	return true;
}

void UlinCoreFillRunner::startFillStep(int generation)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != k->m_turnInvoker->m_generation || !k->m_turnInvoker->m_running || k->m_turnInvoker->m_cancelled || !m_fillPending)
		return;
	if (!k->m_model) {
		finishFillFailure(QStringLiteral("no model set for variable filling"));
		return;
	}
	if (++m_fillRounds > 32) {
		finishFillFailure(QStringLiteral("variable filling exceeded 32 rounds"));
		return;
	}

	QJsonObject target;
	for (const QJsonValue& value : m_fillRequests) {
		const QJsonObject request = value.toObject();
		const QString name = request.value(QStringLiteral("name")).toString();
		if (!m_fillValues.contains(name)) {
			target = request;
			break;
		}
	}
	if (target.isEmpty()) {
		finishFillSuccess();
		return;
	}

	QJsonObject context = m_fillEvidence;
	context.insert(QStringLiteral("_filledVariables"), m_fillValues);
	ModelRequest request;
	request.systemPrompt = UlinCorePromptBuilder::buildFillPrompt(target, context);
	if (!m_fillReminder.isEmpty())
		request.systemPrompt += QStringLiteral("\n\nReminder:\n%1\n").arg(m_fillReminder);
	request.messages.append(Message::user(QStringLiteral(
		"Fill only the current target variable using one null Intent call with caller=filler. "
		"Do not define or save an Intent.")));
	request.tools = k->executableIntentSchemas(false);
	request.temperature = 0.2;
	request.maxTokens = 4096;

	ModelCallbacks callbacks;
	callbacks.onDelta = [this, k](const QString& text, const QString& thinking) {
		if (m_fillPending)
			emit k->assistantDelta(k->m_turnInvoker->m_turnId, text, thinking);
	};
	callbacks.onComplete = [this, k, generation](const QList<IntentCall>& calls, const QString&,
		const QString&, const Usage& usage, const QString&) {
		k->m_session->addUsage(usage);
		emit k->usageChanged(k->m_session->usage());
		handleFillComplete(generation, calls);
	};
	callbacks.onError = [this, k, generation](const QString& error) {
		if (generation == k->m_turnInvoker->m_generation && m_fillPending)
			finishFillFailure(error);
	};

	const std::shared_ptr<UlinCoreModel> model = k->m_model;
	QTimer::singleShot(0, k, [this, k, generation, request, callbacks, model] {
		if (generation != k->m_turnInvoker->m_generation || !k->m_turnInvoker->m_running || k->m_turnInvoker->m_cancelled || !m_fillPending)
			return;
		model->start(request, callbacks);
	});
}

void UlinCoreFillRunner::cancel()
{
	m_fillPending = false;
	if (m_fillLoop)
		m_fillLoop->quit();
}

void UlinCoreFillRunner::handleFillComplete(int generation, const QList<IntentCall>& calls)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != k->m_turnInvoker->m_generation || !k->m_turnInvoker->m_running || k->m_turnInvoker->m_cancelled || !m_fillPending)
		return;
	++k->m_turnInvoker->m_steps;
	if (k->m_turnInvoker->m_steps >= k->m_options.maxSteps) {
		finishFillFailure(QStringLiteral("variable filling exceeded max steps"));
		return;
	}

	QString targetName;
	for (const QJsonValue& value : m_fillRequests) {
		const QJsonObject request = value.toObject();
		const QString name = request.value(QStringLiteral("name")).toString();
		if (!m_fillValues.contains(name)) {
			targetName = name;
			break;
		}
	}
	if (targetName.isEmpty()) {
		finishFillSuccess();
		return;
	}

	QStringList errors;
	bool filledTarget = false;
	for (const IntentCall& call : calls) {
		const QString caller = call.metadata.value(QStringLiteral("caller")).toString();
		if (caller != QStringLiteral("filler")) {
			errors.append(QStringLiteral("%1: caller must be filler").arg(call.name));
			continue;
		}
		if (call.name != QStringLiteral("null")) {
			errors.append(QStringLiteral("%1: only null calls are allowed while filling").arg(call.name));
			continue;
		}
		for (const QJsonValue& value : call.metadata.value(QStringLiteral("defVar")).toArray()) {
			const QJsonObject item = value.toObject();
			const QString name = item.value(QStringLiteral("name")).toString().trimmed();
			if (name != targetName) {
				errors.append(QStringLiteral("fill only the current target: %1").arg(targetName));
				continue;
			}
			if (!item.contains(QStringLiteral("value"))) {
				errors.append(QStringLiteral("defVar %1 has no value").arg(name));
				continue;
			}
			m_fillValues.insert(targetName, item.value(QStringLiteral("value")));
			filledTarget = true;
		}
	}
	if (calls.isEmpty())
		errors.append(QStringLiteral("no null call returned for %1").arg(targetName));

	if (filledTarget) {
		m_fillIdleRounds = 0;
		if (m_fillValues.size() >= m_fillRequests.size())
			finishFillSuccess();
		else
			startFillStep(generation);
		return;
	}

	++m_fillIdleRounds;
	if (m_fillIdleRounds >= 2) {
		m_fillReminder = QStringLiteral(
			"Fill this target now: %1. Use exactly one null call with "
			"metadata.caller=\"filler\" and metadata.defVar "
			"[{\"name\":\"%1\",\"value\":<value>}].")
			.arg(targetName);
	} else if (!errors.isEmpty()) {
		m_fillReminder = errors.join(QLatin1Char('\n'));
	}
	startFillStep(generation);
}

void UlinCoreFillRunner::finishFillSuccess()
{
	UlinCoreKernel* k = m_kernel;
	const QJsonObject request = m_fillRequests.first().toObject();
	m_fillBlockingValue = m_fillValues.value(request.value(QStringLiteral("name")).toString());
	m_fillBlockingError.clear();
	m_fillPending = false;
	if (m_fillLoop)
		m_fillLoop->quit();
}

void UlinCoreFillRunner::finishFillFailure(const QString& error)
{
	UlinCoreKernel* k = m_kernel;
	m_fillBlockingError = error;
	m_fillBlockingValue = QJsonValue();
	m_fillPending = false;
	if (m_fillLoop)
		m_fillLoop->quit();
}

} // namespace UlinCore
