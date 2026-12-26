#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"
#include "common/agent/ulincore/model/protocol/ModelProtocol.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QEventLoop>
#include <QTimer>
#include <QUuid>

#include <cmath>
#include <utility>

namespace UlinCore
{
using namespace RunnerSupport;
namespace
{
QString validateAssignment(const IntentCall& call, const QJsonObject& target, QJsonValue* value)
{
	const QJsonArray items = call.metadata.value("defVar").toArray();
	if (!call.arguments.isEmpty() || items.size() != 1)
		return QStringLiteral("Submit exactly one defVar in __ulincore_meta with no business arguments.");
	const auto item = items.first().toObject();
	const QString name = target.value("name").toString();
	if (item.value("name") != name)
		return QStringLiteral("fill only the current target: %1").arg(name);
	if (!item.contains("value"))
		return QStringLiteral("defVar %1 has no value").arg(name);

	const auto candidate = item.value("value");
	const QString expected = Protocol::fillValueType(target);
	const QString actual = candidate.isDouble()
		? (std::trunc(candidate.toDouble()) == candidate.toDouble() ? QStringLiteral("integer") : QStringLiteral("number"))
		: jsonTypeName(candidate);
	if (!expected.isEmpty() && actual != expected && !(expected == "number" && actual == "integer"))
		return QStringLiteral("%1 requires %2, received %3").arg(name, expected, actual);
	*value = candidate;
	return {};
}
} // namespace

bool UlinCoreFillRunner::runFillBlocking(const QJsonObject& request, const QJsonObject& context,
	QJsonValue* value, QString* error)
{
	auto* turn = m_kernel->m_turnFulfiller.get();
	if (!turn->m_running || turn->m_cancelled || m_fillLoop) {
		if (error)
			*error = QStringLiteral("variable filling requires an active, non-nested turn");
		return false;
	}

	m_generation = turn->m_generation;
	m_target = request;
	m_request = ModelRequest{};
	m_request.systemPrompt = UlinCorePromptBuilder::buildFillPrompt(request, context);
	m_request.messages.append(Message::user(QStringLiteral(
		"Use the evidence and any necessary read-only investigation to fill the current target.")));
	m_request.fullToolMetadata = false;

	const UlinCoreIntentPlanner planner(&m_kernel->m_intents, m_kernel->hiddenIntents(),
		m_kernel->m_options.intentContext.allowShell);
	QJsonArray tools;
	for (const auto& tool : m_kernel->executableIntentSchemas(false, true)) {
		const auto name = tool.toObject().value("function").toObject().value("name").toString();
		if (name == "intent" ? !m_kernel->hiddenIntents().contains(name)
			: planner.canInvestigate(m_kernel->m_intents.find(name)))
			tools.append(tool);
	}
	m_request.tools = Protocol::fillerToolSchemas(tools, request);
	m_request.schemaIntuition = m_kernel->schemaIntuition().marks();

	QEventLoop loop;
	m_fillLoop = &loop;
	startFillStep();
	if (m_fillLoop)
		loop.exec();
	if (m_fillLoop)
		cancel();
	m_request = ModelRequest{};
	m_target = {};
	if (!m_fillBlockingError.isEmpty()) {
		if (error)
			*error = m_fillBlockingError;
		return false;
	}
	if (value)
		*value = m_fillBlockingValue;
	return true;
}

bool UlinCoreFillRunner::active(quint64 round) const
{
	const auto* turn = m_kernel->m_turnFulfiller.get();
	return m_fillLoop && m_round == round && m_generation == turn->m_generation
		&& turn->m_running && !turn->m_cancelled;
}

void UlinCoreFillRunner::startFillStep()
{
	auto* k = m_kernel;
	if (!k->m_model) {
		finish(QStringLiteral("no model set for variable filling"));
		return;
	}
	if (k->m_options.maxSteps > 0 && k->m_turnFulfiller->m_steps >= k->m_options.maxSteps) {
		finish(QStringLiteral("variable filling exceeded the step limit: %1").arg(m_target.value("name").toString()));
		return;
	}

	// 一个模型请求对应一个序号，迟到的回包不能覆盖后续变量。
	const quint64 round = ++m_round;
	ModelCallbacks callbacks;
	callbacks.onDelta = [this, k, round](const QString& text, const QString& thinking) {
		if (active(round))
			emit k->assistantDelta(k->m_turnFulfiller->m_turnId, text, thinking);
	};
	callbacks.onComplete = [this, k, round](const QList<IntentCall>& calls, const QString& text,
		const QString&, const Usage& usage, const QString&) {
		if (!active(round))
			return;
		++m_round;
		++k->m_turnFulfiller->m_steps;
		if (k->m_turnFulfiller->recordUsage(m_generation, usage) && active(round + 1))
			handleFillComplete(calls, text);
	};
	callbacks.onError = [this, round](const QString& error) {
		if (active(round))
			finish(error.isEmpty() ? QStringLiteral("variable filling failed") : error);
	};
	QTimer::singleShot(0, k, [this, round, callbacks, model = k->m_model] {
		if (active(round)) {
			const ModelRequest request = m_request;
			model->start(request, callbacks);
		}
	});
}

void UlinCoreFillRunner::handleFillComplete(const QList<IntentCall>& calls, const QString& text)
{
	if (calls.isEmpty()) {
		m_request.messages.append(Message::user(QStringLiteral(
			"Text cannot assign a value. Call null alone with caller=filler and defVar for %1.")
			.arg(m_target.value("name").toString())));
		startFillStep();
		return;
	}

	Message assistant = Message::assistant(text);
	assistant.intentCalls = calls;
	for (auto& call : assistant.intentCalls) {
		if (call.id.isEmpty())
			call.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	}
	m_request.messages.append(assistant);
	if (calls.size() > 1) {
		for (const auto& call : calls) {
			if (call.name != "null")
				continue;
			for (const auto& rejected : assistant.intentCalls)
				m_request.messages.append(Message::intentResult(rejected.id, rejected.name,
					QStringLiteral("Submit null alone after investigation. No calls in this batch ran."), true));
			startFillStep();
			return;
		}
	}
	investigate(assistant.intentCalls, 0);
}

void UlinCoreFillRunner::investigate(const QList<IntentCall>& calls, int index)
{
	if (index == calls.size()) {
		startFillStep();
		return;
	}
	auto* k = m_kernel;
	const auto call = calls.at(index);
	const auto round = m_round;
	if (call.name != "null") {
		emit k->intentFulfilmentStarted(k->m_turnFulfiller->m_turnId, call.id, call.name, call.arguments);
		if (!active(round))
			return;
	}
	auto complete = [this, k, round, calls, index, call](IntentResult result) {
		if (!active(round))
			return;
		const auto content = resultEnvelopeJson(result, resultCharLimit(k->m_options, result));
		m_request.messages.append(Message::intentResult(call.id, call.name, content, !result.ok));
		if (call.name != "null") {
			result.content = truncatedResultText(k->m_options, result, QStringLiteral("tool failed"));
			emit k->intentFulfilmentFinished(k->m_turnFulfiller->m_turnId, call.id, call.name, result);
		}
		QTimer::singleShot(0, k, [this, round, calls, index] {
			if (active(round))
				investigate(calls, index + 1);
		});
	};

	IntentFulfilmentRequest fulfilment;
	fulfilment.intentName = call.name;
	fulfilment.args = call.arguments;
	fulfilment.rawMetadata = call.metadata;
	fulfilment.hasCaller = call.metadata.contains("caller");
	fulfilment.caller = fulfilment.hasCaller ? call.metadata.value("caller").toString() : QStringLiteral("filler");
	if (!call.stepId.isEmpty()) {
		complete(IntentResult::failure(QStringLiteral("filler does not record steps")));
		return;
	}
	if (call.name == "intent") {
		fulfilment.intentName = call.arguments.value("name").toString().trimmed();
		const auto args = call.arguments.value("arguments");
		if (k->hiddenIntents().contains("intent") || !args.isObject() || call.arguments.size() != 2
			|| fulfilment.intentName == "null" || fulfilment.intentName == "intent") {
			complete(IntentResult::failure(QStringLiteral("use intent with a listed investigation name and arguments")));
			return;
		}
		fulfilment.args = args.toObject();
	}

	const Intent target = k->m_intents.find(fulfilment.intentName);
	const UlinCoreIntentPlanner planner(&k->m_intents, k->hiddenIntents(), k->m_options.intentContext.allowShell);
	const auto plan = planner.planFulfilment(fulfilment, target, FulfilmentSource::Filler);
	if (!plan.error.isEmpty()) {
		complete(IntentResult::failure(plan.error));
		return;
	}
	if (call.name == "null") {
		QJsonValue value;
		const auto error = validateAssignment(call, m_target, &value);
		if (error.isEmpty())
			finish({}, value);
		else
			complete(IntentResult::failure(error));
		return;
	}

	k->m_shapeRunner->executeTool(plan, target, fulfilment.args, FulfilmentSource::Filler, std::move(complete));
}

void UlinCoreFillRunner::cancel()
{
	if (m_fillLoop)
		finish(QStringLiteral("variable filling cancelled"));
}

void UlinCoreFillRunner::finish(const QString& error, const QJsonValue& value)
{
	m_fillBlockingError = error;
	m_fillBlockingValue = value;
	m_fillLoop->quit();
	m_fillLoop = nullptr;
}

} // namespace UlinCore
