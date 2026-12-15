#include "common/agent/ulincore/intent/runner/TurnInvoker.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include <QJsonObject>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreTurnInvoker::runPromptText(const QString& rawText, const QString& promptText)
{
	UlinCoreKernel* k = m_kernel;
	if (!k->m_model) {
		emit k->errorOccurred(QStringLiteral("no model set"));
		return;
	}

	k->m_session->appendUserText(promptText);
	m_running = true;
	m_cancelled = false;
	m_steps = 0;
	m_turnUsage = Usage();
	m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	++m_generation;

	k->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), rawText },
		{ QStringLiteral("prompt"), promptText }
	});
	emit k->turnStarted(m_turnId);
	startStep(m_generation);
}

ModelCallbacks UlinCoreTurnInvoker::makeCallbacks(int generation)
{
	UlinCoreKernel* k = m_kernel;
	ModelCallbacks callbacks;
	callbacks.onDelta = [this, k, generation](const QString& text, const QString& thinking) {
		if (generation != m_generation || !m_running)
			return;
		m_pendingText += text;
		m_pendingThinking += thinking;
		emit k->assistantDelta(m_turnId, text, thinking);
	};
	callbacks.onComplete = [this, generation](const QList<IntentCall>& calls, const QString& text,
		const QString& thinking, const Usage& usage, const QString& finishReason) {
		handleComplete(generation, calls, text, thinking, usage, finishReason);
	};
	callbacks.onError = [this, k, generation](const QString& error) {
		if (generation != m_generation || !m_running)
			return;
		finishTurn(generation, false, error, QString(), false);
	};
	return callbacks;
}

void UlinCoreTurnInvoker::startStep(int generation)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running || m_cancelled)
		return;
	if (m_steps >= k->m_options.maxSteps) {
		finishTurn(generation, false,
			QStringLiteral("max steps exceeded (%1)").arg(k->m_options.maxSteps), QString(), false);
		return;
	}
	if (!k->m_model) {
		finishTurn(generation, false, QStringLiteral("no model set"), QString(), false);
		return;
	}

	m_pendingText.clear();
	m_pendingThinking.clear();

	ModelRequest request;
	PromptContext promptContext;
	promptContext.phase = k->m_generationRunner->m_generationPending
		? PromptContract::Phase::Generation : PromptContract::Phase::Chat;
	promptContext.baseSystemPrompt = k->m_options.systemPrompt.isEmpty()
		? k->m_session->systemPrompt()
		: k->m_options.systemPrompt;
	promptContext.generationMode = k->m_generationRunner->m_generationMode.isEmpty()
		? QStringLiteral("ruleDependent") : k->m_generationRunner->m_generationMode;
	promptContext.rules = k->m_generationRunner->m_generationRules;
	promptContext.intentCatalog = k->m_intents.catalogText(k->hiddenIntents());
	promptContext.workflowSkill = k->m_generationRunner->m_generationPending
		? k->m_options.workflowSkill
		: (k->m_options.workflowSkillCore.isEmpty()
			? k->m_options.workflowSkill : k->m_options.workflowSkillCore);
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);

	QSet<QString> callIds;
	const QList<Message> history = k->m_session->messages();
	for (const Message& message : history) {
		if (message.role != Role::Assistant)
			continue;
		for (const IntentCall& call : message.intentCalls)
			callIds.insert(call.id);
	}
	for (const Message& message : history) {
		if (message.role == Role::IntentResponse && !callIds.contains(message.intentCallId))
			continue;
		request.messages.append(message);
	}
	request.fullToolMetadata = k->m_generationRunner->m_generationPending;
	request.tools = k->executableIntentSchemas(k->m_generationRunner->m_generationPending, true);

	const ModelCallbacks callbacks = makeCallbacks(generation);
	const std::shared_ptr<UlinCoreModel> model = k->m_model;
	QTimer::singleShot(0, k, [this, k, generation, request, callbacks, model] {
		if (generation != m_generation || !m_running || m_cancelled)
			return;
		model->start(request, callbacks);
	});
}

void UlinCoreTurnInvoker::handleComplete(int generation, const QList<IntentCall>& calls,
	const QString& text, const QString& thinking, const Usage& usage, const QString& finishReason)
{
	Q_UNUSED(finishReason)
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running)
		return;

	++m_steps;
	m_turnUsage.add(usage);
	k->m_session->addUsage(usage);
	emit k->usageChanged(m_turnUsage);

	const QString fullText = text.isEmpty() ? m_pendingText : text;
	const QString fullThinking = thinking.isEmpty() ? m_pendingThinking : thinking;

	Message assistant = Message::assistant(fullText, fullThinking);
	assistant.intentCalls = calls;
	if (!fullText.isEmpty() || !calls.isEmpty()) {
		k->m_session->append(assistant);
		emit k->assistantMessage(assistant);
		k->journal(QStringLiteral("assistant/message"), QJsonObject{
			{ QStringLiteral("turnId"), m_turnId },
			{ QStringLiteral("text"), fullText },
			{ QStringLiteral("thinking"), fullThinking },
			{ QStringLiteral("intentCalls"), static_cast<int>(calls.size()) }
		});
	}

	if (calls.isEmpty()) {
		if (fullText.trimmed().isEmpty()) {
			finishTurn(generation, false,
				QStringLiteral("model returned an empty response"), QString(), false);
			return;
		}
		finishTurn(generation, true, QString(), fullText, false);
		return;
	}

	callIntent(generation, calls, 0);
}

void UlinCoreTurnInvoker::finishTurn(int generation, bool ok, const QString& error,
	const QString& finalText, bool cancelled)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation)
		return;
	const QString rejection = k->m_generationRunner->finishPendingGeneration(ok && error.isEmpty() && !cancelled);
	++m_generation;
	if (!rejection.isEmpty()) {
		emitTurnFinished(false, rejection, {}, false);
		return;
	}
	emitTurnFinished(ok, error, finalText, cancelled);
}

void UlinCoreTurnInvoker::runEmpty(const QString& rawText)
{
	UlinCoreKernel* k = m_kernel;
	k->m_session->appendUserText(rawText);
	m_running = true;
	m_cancelled = false;
	m_steps = 0;
	m_turnUsage = Usage();
	m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	++m_generation;
	k->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), rawText }
	});
	emit k->turnStarted(m_turnId);
	finishTurn(m_generation, true, QString(), QString(), false);
}

void UlinCoreTurnInvoker::runDefinitionResponse(const QString& rawText, const QJsonObject& definition)
{
	UlinCoreKernel* k = m_kernel;
	k->m_session->appendUserText(rawText);
	m_running = true;
	m_cancelled = false;
	m_steps = 0;
	m_turnUsage = Usage();
	m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	++m_generation;
	k->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), rawText }
	});
	emit k->turnStarted(m_turnId);
	const QString text = QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Indented));
	Message assistant = Message::assistant(text);
	k->m_session->append(assistant);
	emit k->assistantMessage(assistant);
	k->journal(QStringLiteral("assistant/message"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), text },
		{ QStringLiteral("definition"), true }
	});
	finishTurn(m_generation, true, QString(), text, false);
}

void UlinCoreTurnInvoker::cancelTurn(const QString& reason)
{
	emitTurnFinished(false, reason, QString(), true);
}

void UlinCoreTurnInvoker::emitTurnFinished(bool ok, const QString& error,
	const QString& finalText, bool cancelled)
{
	UlinCoreKernel* k = m_kernel;
	m_running = false;
	m_cancelled = cancelled;

	TurnResult result;
	result.ok = ok;
	result.cancelled = cancelled;
	result.error = error;
	result.finalText = finalText;
	result.steps = m_steps;
	result.usage = m_turnUsage;

	k->journal(QStringLiteral("turn/end"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("ok"), ok },
		{ QStringLiteral("cancelled"), cancelled },
		{ QStringLiteral("error"), error },
		{ QStringLiteral("steps"), m_steps }
	});
	if (!error.isEmpty() && !cancelled)
		emit k->errorOccurred(error);
	emit k->turnFinished(result);
}
void UlinCoreTurnInvoker::callIntent(int generation, const QList<IntentCall>& calls, int index)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running || m_cancelled)
		return;
	// 逐个执行本步的工具调用，全部完成后进入下一步。
	if (index >= calls.size()) {
		startStep(generation);
		return;
	}

	const IntentCall originalCall = calls.at(index);
	IntentCall call = originalCall;
	if (call.name == QStringLiteral("intent")) {
		QString placementError;
		if (!validateConstraintArguments({}, call.arguments, &placementError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(placementError));
			return;
		}
	}

	// 统一 intent 工具等价于 /it：{name, arguments} + metadata。
	// 独立工具仍保留；这里只把统一入口展开成真实的 Intent 调用。
	if (call.name == QStringLiteral("intent")) {
		const QString target = call.arguments.value(QStringLiteral("name")).toString().trimmed();
		const QJsonValue bridgeArguments = call.arguments.value(QStringLiteral("arguments"));
		if (target.isEmpty() || !bridgeArguments.isObject()) {
			completeIntentCall(generation, calls, index, call,
				IntentResult::failure(QStringLiteral("unified intent tool requires name and an arguments object")));
			return;
		}
		// getDef：执行期的只读定义查询。要求 metadata 只有 tags:["getDef"]，
		// 且不进入生成捕获/工具执行。
		QStringList bridgeTags;
		for (const QJsonValue& tag : call.metadata.value(QStringLiteral("tags")).toArray()) {
			if (tag.isString())
				bridgeTags.append(tag.toString());
		}
		if (bridgeTags.contains(QStringLiteral("getDef"))) {
			if (k->m_generationRunner->m_generationPending) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef is only valid for an execution-phase intent call")));
				return;
			}
			if (bridgeTags.size() != 1) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef cannot be combined with other tags")));
				return;
			}
			bool metadataOk = false;
			for (auto it = call.metadata.constBegin(); it != call.metadata.constEnd(); ++it) {
				if (it.key().compare(QStringLiteral("tags"), Qt::CaseInsensitive) == 0) {
					metadataOk = true;
					continue;
				}
				if (it.key().compare(QStringLiteral("caller"), Qt::CaseInsensitive) == 0)
					continue;
				metadataOk = false;
				break;
			}
			// caller 可以带，但对 getDef 没有语义；其它 metadata 一律拒绝。
			if (!metadataOk) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef cannot be combined with other metadata")));
				return;
			}
			if (!bridgeArguments.toObject().isEmpty()) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef requires empty arguments")));
				return;
			}
			const Intent targetIntent = k->m_intents.find(target);
			if (targetIntent.name.isEmpty() || k->hiddenIntents().contains(target)) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("unknown intent: %1").arg(target)));
				return;
			}
			QJsonObject definition = targetIntent.toJson();
			QJsonArray dependencies;
			for (const ChainStep& step : targetIntent.chain.steps) {
				if (!step.intent.isEmpty())
					dependencies.append(step.intent);
			}
			definition.insert(QStringLiteral("dependencies"), dependencies);
			definition.insert(QStringLiteral("editable"), true);
			QJsonObject data{ { QStringLiteral("definition"), definition } };
			completeIntentCall(generation, calls, index, call,
				IntentResult::success(QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Indented)),
					data, QStringLiteral("definition")));
			return;
		}

		const QJsonValue definition = call.metadata.value(QStringLiteral("Intent"));
		if (definition.isObject()) {
			const QString definitionName = definition.toObject().value(QStringLiteral("name")).toString().trimmed();
			if (!definitionName.isEmpty() && definitionName != target) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("Intent.name %1 must equal unified intent name %2").arg(definitionName, target)));
				return;
			}
		}
		call.name = target;
		call.arguments = bridgeArguments.toObject();
	}
	// 先校验调用身份/标签，再应用 defConst；否则一个失败的调用也会污染生成期作用域。
	QStringList tags;
	for (const QJsonValue& tag : call.metadata.value(QStringLiteral("tags")).toArray()) {
		if (tag.isString())
			tags.append(tag.toString());
	}
	QString tagError;
	if (!UlinCoreIntentPlanner::validateTags(tags, &tagError)) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(tagError));
		return;
	}
	const QString caller = call.metadata.value(QStringLiteral("caller")).toString();
	if (!caller.isEmpty() && caller != QStringLiteral("agent")) {
		completeIntentCall(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("agent intent call caller must be agent")));
		return;
	}
	if (call.metadata.contains(QStringLiteral("generationMode"))
		|| tags.contains(QStringLiteral("generateOnly"))
		|| tags.contains(QStringLiteral("genSkill"))
		|| tags.contains(QStringLiteral("rawGen"))) {
		completeIntentCall(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("agent cannot request generation metadata/tags")));
		return;
	}

	if (!k->m_generationRunner->m_generationPending
		&& (call.metadata.contains(QStringLiteral("constraints")) || call.metadata.contains(QStringLiteral("when"))
			|| call.metadata.contains(QStringLiteral("because")))) {
		completeIntentCall(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("constraints belong to generation calls or saved chain steps")));
		return;
	}

	QJsonObject executionArguments = call.arguments;
	if (k->m_generationRunner->m_generationPending) {
		QString liveError;
		if (call.name != QStringLiteral("output")
			&& !k->m_generationRunner->m_generationRules.value(QStringLiteral("allowBareLiterals")).toBool(true)) {
			QJsonValue bareValue;
			const QString barePath = firstBareLiteralPath(executionArguments, call.name, &bareValue);
			if (!barePath.isEmpty()) {
				QString inputKey;
				for (auto input = k->m_generationRunner->m_generationScope.inputs.constBegin();
					input != k->m_generationRunner->m_generationScope.inputs.constEnd(); ++input) {
					if (input.value() == bareValue) {
						inputKey = input.key();
						break;
					}
				}
				const QString message = inputKey.isEmpty()
					? QStringLiteral("bare literal at %1; use $ref or defConst").arg(barePath)
					: QStringLiteral("bare literal at %1 duplicates inputs.%2; use $ref inputs.%2")
						.arg(barePath, inputKey);
				completeIntentCall(generation, calls, index, call, IntentResult::failure(message));
				return;
			}
		}
		const auto& recorded = k->m_generationRunner->m_generationCalls;
		const auto idTaken = [&recorded, &call] {
			return std::any_of(recorded.cbegin(), recorded.cend(),
				[&call](const IntentCall& prior) { return prior.stepId == call.stepId; });
		};
		const auto& liveScope = k->m_generationRunner->m_generationScope;
		const auto valueNameTaken = [&] {
			return liveScope.inputs.contains(call.stepId)
				|| liveScope.constants.contains(call.stepId) || liveScope.variables.contains(call.stepId);
		};
		if (call.stepId.isEmpty()) {
			do {
				call.stepId = QStringLiteral("step_%1").arg(++k->m_generationRunner->m_generationStepCounter);
			} while (valueNameTaken() || idTaken());
		}
		// 同 ID 的 null 会折叠进生产步骤。带条件的声明必须独立，不能把判断提前或丢掉。
		if (valueNameTaken() || (idTaken() && (call.name != QStringLiteral("null")
			|| !call.metadata.value(QStringLiteral("constraints")).toArray().isEmpty()))) {
			completeIntentCall(generation, calls, index, call,
				IntentResult::failure(QStringLiteral("stepId %1 already used by a step or value; choose a unique stepId").arg(call.stepId)));
			return;
		}
		if (call.name == QStringLiteral("output") && k->m_generationRunner->m_generationMode != QStringLiteral("snapshot")) {
			if (k->m_generationRunner->m_generationWorkSteps == 0) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral(
						"output requires at least one successful work step; do not answer from memory")));
				return;
			}
			if (!referencesDynamicValue(call.arguments.value(QStringLiteral("template")))) {
				completeIntentCall(generation, calls, index, call,
					IntentResult::failure(QStringLiteral(
						"output must reference steps.* or variables.*, not only constants/inputs")));
				return;
			}
		}
		UlinCoreScope scope = k->m_generationRunner->m_generationScope;
		if (!applyLiveConstants(call.metadata, &scope, &liveError)
			|| !evaluateConstraints(call.metadata, scope, &liveError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(liveError));
			return;
		}
		k->m_generationRunner->m_pendingConstants = scope.constants;
		executionArguments = resolveArguments(executionArguments, scope, &liveError);
		if (!liveError.isEmpty()) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(liveError));
			return;
		}
	}
	// 统一入口在内部已展开成目标 Intent，但 UI/审计应看到模型实际调用的工具名（intent）。
	const IntentCall& eventCall = originalCall.name == QStringLiteral("intent") ? originalCall : call;
	emit k->intentCallStarted(m_turnId, eventCall.id, eventCall.name, eventCall.arguments);
	k->journal(QStringLiteral("tool/call"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("callId"), eventCall.id },
		{ QStringLiteral("name"), eventCall.name },
		{ QStringLiteral("arguments"), eventCall.arguments },
		{ QStringLiteral("targetName"), call.name },
		{ QStringLiteral("stepId"), call.stepId },
		{ QStringLiteral("metadata"), call.metadata }
	});

	// metadata.tags 决定调用语义：执行标签、保存标签与 agent 生成标签互斥。
	const bool defineOnly = tags.contains(QStringLiteral("defineOnly"));
	const bool asPrompt = tags.contains(QStringLiteral("asPrompt"));
	const bool asSkill = tags.contains(QStringLiteral("asSkill"));
	const bool withSkill = tags.contains(QStringLiteral("withSkill"));
	const bool hasSaveTag = tags.contains(QStringLiteral("save"));
	if (call.metadata.contains(QStringLiteral("prompt")) || call.metadata.contains(QStringLiteral("skill"))) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("agent intent call rejects external prompt/skill")));
		return;
	}

	const QJsonValue definitionValue = call.metadata.value(QStringLiteral("Intent"));
	Intent intent = definitionValue.isObject()
		? Intent::fromJson(definitionValue.toObject()) : k->m_intents.find(call.name);
	QString placementError;
	if (!validateConstraintArguments(intent, call.arguments, &placementError)) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(placementError));
		return;
	}
	if (definitionValue.isObject()) {
		if (asPrompt || asSkill || withSkill) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("Intent definition cannot use execution tags")));
			return;
		}
		intent.name = call.name;
		if (intent.name.trimmed().isEmpty()) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent definition requires a name")));
			return;
		}
		if (!intent.hasPrompt() && !intent.hasSkill() && !intent.hasChain() && !intent.hasNative()) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent %1 definition is empty").arg(call.name)));
			return;
		}
		QString referenceError;
		if (!validateIntentReferences(intent, &referenceError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(referenceError));
			return;
		}
		k->addIntent(intent, hasSaveTag);
		if (defineOnly) {
			completeIntentCall(generation, calls, index, call, IntentResult::success(QStringLiteral("intent %1 saved").arg(call.name)));
			return;
		}
		if (!intent.hasChain() && !intent.hasNative()) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent %1 has no executable form; use defineOnly").arg(call.name)));
			return;
		}
	} else if (defineOnly) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("defineOnly requires Intent:{...}")));
		return;
	}
	if (intent.name.isEmpty()) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(QStringLiteral("unknown intent: %1").arg(call.name)));
		return;
	}
	if (intent.name == QStringLiteral("null")) {
		completeIntentCall(generation, calls, index, call, IntentResult::success(QString()));
		return;
	}

	// 统一入口：模型调用也构造 IntentInvocation，交给 Planner 判定语义。
	IntentInvocation invocation;
	invocation.intentName = intent.name;
	invocation.args = executionArguments;
	invocation.caller = QStringLiteral("agent");
	invocation.hasCaller = true;
	for (const QJsonValue& tag : call.metadata.value(QStringLiteral("tags")).toArray()) {
		if (tag.isString())
			invocation.tags.append(tag.toString());
	}
	const ExecutionPlan agentPlan =
		UlinCoreIntentPlanner(&k->m_intents).planCall(invocation, intent, CallSource::Agent);
	if (!agentPlan.error.isEmpty()) {
		completeIntentCall(generation, calls, index, call, IntentResult::failure(agentPlan.error));
		return;
	}

	switch (agentPlan.shape) {
	case ExecutionShape::Content: {
		QJsonObject params;
		QString bindError;
		if (!bindParameters(intent, executionArguments, &params, &bindError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(bindError));
			return;
		}
		QString content;
		QString contentError;
		if (!k->m_contentRunner.renderContent(intent, params,
				agentPlan.content == ContentPick::Skill,
				agentPlan.content == ContentPick::PromptAndSkill,
				&content, &contentError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(contentError));
			return;
		}
		completeIntentCall(generation, calls, index, call, IntentResult::success(content));
		return;
	}
	case ExecutionShape::Native:
	case ExecutionShape::Chain: {
		QJsonObject params;
		QString bindError;
		if (!bindParameters(intent, executionArguments, &params, &bindError)) {
			completeIntentCall(generation, calls, index, call, IntentResult::failure(bindError));
			return;
		}
		ExecutorContext context = k->m_options.intentContext;
		context.kernel = k;
		QPointer<UlinCoreKernel> self(k);
		auto resolver = [k](const QString& name) { return k->m_intents.find(name); };
		k->m_shapeRunner->execute(intent, params, context, resolver, {},
			[self, this, generation, calls, index, call](const IntentResult& result) {
				if (!self)
					return;
				QMetaObject::invokeMethod(self.data(),
					[self, this, generation, calls, index, call, result]() {
						if (self)
							completeIntentCall(generation, calls, index, call, result);
					},
					Qt::QueuedConnection);
			});
		return;
	}
	case ExecutionShape::Empty:
		completeIntentCall(generation, calls, index, call, IntentResult::success(QString()));
		return;
	case ExecutionShape::PromptTurn:
		completeIntentCall(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("agent call cannot start a prompt turn")));
		return;
	case ExecutionShape::None:
		completeIntentCall(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("intent %1 has no executable form").arg(call.name)));
		return;
	}
}

void UlinCoreTurnInvoker::completeIntentCall(int generation, const QList<IntentCall>& calls, int index, const IntentCall& call, const IntentResult& result)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running || m_cancelled)
		return;

	// 结果超限截断，避免把整份大文件回灌模型上下文。
	QString content = truncatedResultText(k->m_options, result, QStringLiteral("tool failed"));

	IntentResult stored = result;
	stored.content = content;

	if (k->m_generationRunner->m_generationPending && result.ok) {
		// 记录已展开的目标及原始引用参数，与本次作用域共用同一个步骤名。
		k->m_generationRunner->m_generationScope.constants = std::move(k->m_generationRunner->m_pendingConstants);
		k->m_generationRunner->m_generationCalls.append(call);
		if (call.name != QStringLiteral("output") && call.name != QStringLiteral("null"))
			++k->m_generationRunner->m_generationWorkSteps;
		const QString& stepId = call.stepId;
		const auto target = k->m_intents.find(call.name);
		if (!stepId.isEmpty() && !isReviewStep(call.name, call.metadata, &target)) {
			QJsonObject stepResult = result.toJson();
			stepResult.insert(QStringLiteral("content"), result.content);
			k->m_generationRunner->m_generationScope.steps.insert(stepId, stepResult);
		}
		QString liveError;
		if (!applyLiveVariables(call, result, &k->m_generationRunner->m_generationScope, &liveError))
			qWarning().noquote() << "[UlinCore] live defVar failed:" << liveError;
	}

	// 模型消费结构化 JSON；content 只用于 UI/日志。
	const QString modelContent = resultEnvelopeJson(stored, resultCharLimit(k->m_options, result));
	k->m_session->append(Message::intentResult(call.id, call.name, modelContent, !result.ok));
	k->journal(QStringLiteral("tool/result"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("callId"), call.id },
		{ QStringLiteral("name"), call.name },
		{ QStringLiteral("ok"), result.ok },
		{ QStringLiteral("content"), content }
	});
	emit k->intentCallFinished(m_turnId, call.id, call.name, stored);

	if (result.ok) {
		m_lastToolError.clear();
		m_toolErrorRepeats = 0;
		m_toolErrorTotal = 0;
	} else {
		++m_toolErrorTotal;
		const QString toolError = result.error.isEmpty() ? QStringLiteral("tool failed") : result.error;
		if (toolError == m_lastToolError) {
			++m_toolErrorRepeats;
		} else {
			m_lastToolError = toolError;
			m_toolErrorRepeats = 1;
		}
		if (m_toolErrorRepeats >= 3 || m_toolErrorTotal >= 6) {
			finishTurn(generation, false,
				QStringLiteral("too many tool failures (last: %1)").arg(toolError), QString(), false);
			return;
		}
	}

	callIntent(generation, calls, index + 1);
}

} // namespace UlinCore
