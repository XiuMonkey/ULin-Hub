#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/prompt/WorkflowSkill.h"
#include "common/agent/ulincore/intent/runner/FillerRunner.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include <QJsonObject>
#include <QJsonDocument>
#include <QPointer>
#include <QSet>
#include <QTimer>
#include <QUuid>
#include <utility>

#include <algorithm>
#include <utility>

namespace UlinCore
{
using namespace RunnerSupport;

namespace
{
// 全局熟悉度只按可见上下文的近似 token 距离衰减；这里不需要精确分词。
int contextTokenEstimate(const UlinCoreSession* session)
{
	qsizetype chars = 0;
	for (const Message& message : session->messages())
		chars += message.text.size() + message.thinking.size();
	return int(chars / 4);
}

QString duplicateGeneratedDefVar(const IntentCall& call, const UlinCoreScope& scope)
{
	QSet<QString> declared;
	for (const QJsonValue& value : call.metadata.value(QStringLiteral("defVar")).toArray()) {
		const QString name = value.toObject().value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty())
			continue;
		if (scope.constants.contains(name) || scope.variables.contains(name) || declared.contains(name))
			return name;
		declared.insert(name);
	}
	return {};
}
}

bool UlinCoreTurnFulfiller::beginTurn(const QString& rawText)
{
	m_running = true;
	m_cancelled = false;
	m_steps = 0;
	m_turnUsage = Usage();
	m_toolErrorTotal = 0;
	m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	const int generation = ++m_generation;
	m_kernel->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), rawText }
	});
	emit m_kernel->turnStarted(m_turnId);
	return generation == m_generation && m_running;
}

void UlinCoreTurnFulfiller::fail(const QString& error)
{
	finishTurn(m_generation, false, error, {}, false);
}

void UlinCoreTurnFulfiller::runPromptText(const QString& promptText)
{
	const int generation = m_generation;
	m_kernel->m_session->appendUserText(promptText);
	startStep(generation);
}

ModelCallbacks UlinCoreTurnFulfiller::makeCallbacks(int generation)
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

void UlinCoreTurnFulfiller::startStep(int generation)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running || m_cancelled)
		return;
	if (k->m_options.maxSteps > 0 && m_steps >= k->m_options.maxSteps) {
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
	promptContext.workflowSkill = selectWorkflowSkill(k->m_options.workflowSkill,
		k->m_options.workflowSkillCore, k->m_generationRunner->m_generationPending);
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);

	QSet<QString> callIds;
	const QList<Message> history = k->contextInjector().apply(k->m_session->messages());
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
	QString intuitionError;
	if (!k->schemaIntuition().refresh(request.tools, k->m_options.schemaIntuition,
		contextTokenEstimate(k->m_session), &intuitionError))
		qWarning().noquote() << "[UlinCore] schema intuition marks save failed:" << intuitionError;
	request.schemaIntuition = k->schemaIntuition().marks();
	request.simplifiedSchemaShape = k->m_options.schemaIntuition.simplifiedShape;

	const ModelCallbacks callbacks = makeCallbacks(generation);
	const std::shared_ptr<UlinCoreModel> model = k->m_model;
	QTimer::singleShot(0, k, [this, k, generation, request, callbacks, model] {
		if (generation != m_generation || !m_running || m_cancelled)
			return;
		model->start(request, callbacks);
	});
}

bool UlinCoreTurnFulfiller::recordUsage(int generation, const Usage& usage)
{
	m_turnUsage.add(usage);
	m_kernel->m_session->addUsage(usage);
	emit m_kernel->usageChanged(m_turnUsage);
	return m_running && generation == m_generation;
}

void UlinCoreTurnFulfiller::handleComplete(int generation, const QList<IntentCall>& calls,
	const QString& text, const QString& thinking, const Usage& usage, const QString& finishReason)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running)
		return;

	++m_steps;
	if (!recordUsage(generation, usage))
		return;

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
			const QString reason = finishReason.isEmpty() ? QStringLiteral("<empty>") : finishReason;
			finishTurn(generation, false,
				QStringLiteral("model returned an empty response (finish_reason=%1, thinking_chars=%2, prompt_tokens=%3, completion_tokens=%4)")
					.arg(reason).arg(fullThinking.size()).arg(usage.promptTokens).arg(usage.completionTokens),
				QString(), false);
			return;
		}
		finishTurn(generation, true, QString(), fullText, false);
		return;
	}

	// 生成期工具调用可能立即触发变量 filler（filler 会再次请求同一模型）。
	// 先让当前模型 onComplete 回调返回，再开始处理调用，避免在旧回调栈内重入
	// OpenAI model 的流式状态。
	if (k->m_generationRunner->m_generationPending) {
		QTimer::singleShot(0, k, [this, generation, calls]() {
			if (generation == m_generation && m_running && !m_cancelled)
				fulfilIntent(generation, calls, 0);
		});
		return;
	}
	fulfilIntent(generation, calls, 0);
}

void UlinCoreTurnFulfiller::finishTurn(int generation, bool ok, const QString& error,
	const QString& finalText, bool cancelled)
{
	UlinCoreKernel* k = m_kernel;
	if (generation != m_generation || !m_running)
		return;
	// rawGen 的纠错仍属于原回合，不能先发送 turnFinished 再重试。
	auto retry = std::exchange(m_retryRaw, nullptr);
	if (retry && !ok && !cancelled) {
		retry(error.isEmpty() ? finalText : error);
		return;
	}
	const QString rejection = k->m_generationRunner->finishPendingGeneration(ok && error.isEmpty() && !cancelled);
	++m_generation;
	if (!rejection.isEmpty()) {
		emitTurnFinished(false, rejection, {}, false);
		return;
	}
	emitTurnFinished(ok, error, finalText, cancelled);
}

void UlinCoreTurnFulfiller::runEmpty(const QString& rawText)
{
	const int generation = m_generation;
	m_kernel->m_session->appendUserText(rawText);
	finishTurn(generation, true, {}, {}, false);
}

void UlinCoreTurnFulfiller::respond(const QString& rawText, const QString& text, bool definition)
{
	const int generation = m_generation;
	m_kernel->m_session->appendUserText(rawText);
	const Message assistant = Message::assistant(text);
	m_kernel->m_session->append(assistant);
	emit m_kernel->assistantMessage(assistant);
	m_kernel->journal(QStringLiteral("assistant/message"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("text"), text },
		{ QStringLiteral("definition"), definition }
	});
	finishTurn(generation, true, {}, text, false);
}

void UlinCoreTurnFulfiller::cancelTurn(const QString& reason)
{
	finishTurn(m_generation, false, reason, {}, true);
}

void UlinCoreTurnFulfiller::emitTurnFinished(bool ok, const QString& error,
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
		{ QStringLiteral("steps"), m_steps },
		{ QStringLiteral("usage"), m_turnUsage.toJson() }
	});
	if (!error.isEmpty() && !cancelled)
		emit k->errorOccurred(error);
	emit k->turnFinished(result);
}
void UlinCoreTurnFulfiller::fulfilIntent(int generation, const QList<IntentCall>& calls, int index)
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
	for (auto it = call.metadata.constBegin(); it != call.metadata.constEnd(); ++it) {
		if (it.key().compare(QStringLiteral("onFalse"), Qt::CaseInsensitive) == 0) {
			completeIntentFulfilment(generation, calls, index, call,
				IntentResult::failure(QStringLiteral("onFalse is only allowed as a top-level step field in a full Intent definition; working calls cannot carry jump targets")));
			return;
		}
	}
	if (call.name == QStringLiteral("intent")) {
		QString placementError;
		if (!validateConstraintArguments({}, call.arguments, &placementError)) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(placementError));
			return;
		}
	}

	// 统一 intent 工具等价于 /it：{name, arguments} + metadata。
	// 独立工具仍保留；这里只把统一入口展开成实际的 Intent 履行请求。
	if (call.name == QStringLiteral("intent")) {
		const QString target = call.arguments.value(QStringLiteral("name")).toString().trimmed();
		const QJsonValue bridgeArguments = call.arguments.value(QStringLiteral("arguments"));
		if (target.isEmpty() || !bridgeArguments.isObject()) {
			completeIntentFulfilment(generation, calls, index, call,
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
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef is only valid for an execution-phase intent fulfilment request")));
				return;
			}
			if (bridgeTags.size() != 1) {
				completeIntentFulfilment(generation, calls, index, call,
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
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef cannot be combined with other metadata")));
				return;
			}
			if (!bridgeArguments.toObject().isEmpty()) {
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("getDef requires empty arguments")));
				return;
			}
			const Intent targetIntent = k->m_intents.find(target);
			if (targetIntent.name.isEmpty() || k->hiddenIntents().contains(target)) {
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral("unknown intent: %1").arg(target)));
				return;
			}
			QJsonObject definition = targetIntent.toJson();
			QJsonArray dependencies;
			for (const ChainBranch& branch : targetIntent.chain.branches) {
				for (const ChainStep& step : branch.steps) {
					if (!step.intent.isEmpty())
						dependencies.append(step.intent);
				}
			}
			definition.insert(QStringLiteral("dependencies"), dependencies);
			definition.insert(QStringLiteral("editable"), true);
			QJsonObject data{ { QStringLiteral("definition"), definition } };
			completeIntentFulfilment(generation, calls, index, call,
				IntentResult::success(QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Indented)),
					data, QStringLiteral("definition")));
			return;
		}

		const QJsonValue definition = call.metadata.value(QStringLiteral("Intent"));
		if (definition.isObject()) {
			const QString definitionName = definition.toObject().value(QStringLiteral("name")).toString().trimmed();
			if (!definitionName.isEmpty() && definitionName != target) {
				completeIntentFulfilment(generation, calls, index, call,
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
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(tagError));
		return;
	}
	const QString caller = call.metadata.value(QStringLiteral("caller")).toString();
	if (!caller.isEmpty() && caller != QStringLiteral("agent")) {
		completeIntentFulfilment(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("agent intent fulfilment requires caller=agent")));
		return;
	}
	if (call.metadata.contains(QStringLiteral("generationMode"))
		|| tags.contains(QStringLiteral("generateOnly"))
		|| tags.contains(QStringLiteral("genSkill"))
		|| tags.contains(QStringLiteral("rawGen"))) {
		completeIntentFulfilment(generation, calls, index, call,
			IntentResult::failure(QStringLiteral("agent cannot request generation metadata/tags")));
		return;
	}

	if (!k->m_generationRunner->m_generationPending
		&& (call.metadata.contains(QStringLiteral("constraints")) || call.metadata.contains(QStringLiteral("when"))
			|| call.metadata.contains(QStringLiteral("because")))) {
		completeIntentFulfilment(generation, calls, index, call,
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
				completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(message));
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
			completeIntentFulfilment(generation, calls, index, call,
				IntentResult::failure(QStringLiteral("stepId %1 already used by a step or value; choose a unique stepId").arg(call.stepId)));
			return;
		}
		if (call.name == QStringLiteral("output") && k->m_generationRunner->m_generationMode != QStringLiteral("snapshot")) {
			if (k->m_generationRunner->m_generationWorkSteps == 0) {
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral(
						"output requires at least one successful work step; do not answer from memory")));
				return;
			}
			if (!referencesDynamicValue(call.arguments.value(QStringLiteral("template")))) {
				completeIntentFulfilment(generation, calls, index, call,
					IntentResult::failure(QStringLiteral(
						"output must reference steps.* or variables.*, not only constants/inputs")));
				return;
			}
		}
		UlinCoreScope scope = k->m_generationRunner->m_generationScope;
		if (!applyLiveConstants(call.metadata, &scope, &liveError)
			|| !evaluateConstraints(call.metadata, scope, &liveError)) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(liveError));
			return;
		}
		// 同名 defVar 在生成期就是调用错误：在执行工具前返回给模型，避免业务已经
		// 执行、直到最终固化才因重复定义丢掉整条 Intent。
		const QString duplicateVariable = duplicateGeneratedDefVar(call, scope);
		if (!duplicateVariable.isEmpty()) {
			completeIntentFulfilment(generation, calls, index, call,
				IntentResult::failure(QStringLiteral("同名变量不允许重定义：%1").arg(duplicateVariable)));
			return;
		}
		k->m_generationRunner->m_pendingConstants = scope.constants;
		executionArguments = resolveArguments(executionArguments, scope, &liveError);
		if (!liveError.isEmpty()) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(liveError));
			return;
		}
	}
	// 统一入口在内部已展开成目标 Intent，但 UI/审计应看到模型实际调用的工具名（intent）。
	const IntentCall& eventCall = originalCall.name == QStringLiteral("intent") ? originalCall : call;
	emit k->intentFulfilmentStarted(m_turnId, eventCall.id, eventCall.name, eventCall.arguments);
	k->journal(QStringLiteral("tool/call"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("callId"), eventCall.id },
		{ QStringLiteral("name"), eventCall.name },
		{ QStringLiteral("arguments"), eventCall.arguments },
		{ QStringLiteral("targetName"), call.name },
		{ QStringLiteral("stepId"), call.stepId },
		{ QStringLiteral("metadata"), call.metadata }
	});

	// metadata.tags 决定履行语义：执行标签、保存标签与 agent 生成标签互斥。
	const bool defineOnly = tags.contains(QStringLiteral("defineOnly"));
	const bool asPrompt = tags.contains(QStringLiteral("asPrompt"));
	const bool asSkill = tags.contains(QStringLiteral("asSkill"));
	const bool withSkill = tags.contains(QStringLiteral("withSkill"));
	const bool hasSaveTag = tags.contains(QStringLiteral("save"));
	if (call.metadata.contains(QStringLiteral("prompt")) || call.metadata.contains(QStringLiteral("skill"))) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("agent intent fulfilment rejects external prompt/skill")));
		return;
	}

	const QJsonValue definitionValue = call.metadata.value(QStringLiteral("Intent"));
	Intent intent = definitionValue.isObject()
		? Intent::fromJson(definitionValue.toObject()) : k->m_intents.find(call.name);
	QString placementError;
	if (!validateConstraintArguments(intent, call.arguments, &placementError)) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(placementError));
		return;
	}
	if (definitionValue.isObject()) {
		if (asPrompt || asSkill || withSkill) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("Intent definition cannot use execution tags")));
			return;
		}
		intent.name = call.name;
		if (intent.name.trimmed().isEmpty()) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent definition requires a name")));
			return;
		}
		if (!intent.hasPrompt() && !intent.hasSkill() && !intent.hasChain() && !intent.hasNative()) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent %1 definition is empty").arg(call.name)));
			return;
		}
		QString referenceError;
		if (!validateIntentReferences(intent, &referenceError)) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(referenceError));
			return;
		}
		QString saveError;
		// 未带 save 的内联定义只执行本次调用。不要把它放入全局 Store，
		// 否则后续轮次会出现在 Saved intents 目录和工具 Schema 中。
		if (hasSaveTag && !k->addIntent(intent, true, &saveError)) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(saveError));
			return;
		}
		if (defineOnly) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::success(QStringLiteral("intent %1 saved").arg(call.name)));
			return;
		}
		if (!intent.hasChain() && !intent.hasNative()) {
			completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("intent %1 has no executable form; use defineOnly").arg(call.name)));
			return;
		}
	} else if (defineOnly) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("defineOnly requires Intent:{...}")));
		return;
	}
	if (intent.name.isEmpty()) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(QStringLiteral("unknown intent: %1").arg(call.name)));
		return;
	}
	if (intent.name == QStringLiteral("null")) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::success(QString()));
		return;
	}

	// 统一入口：模型调用也构造 IntentFulfilmentRequest，交给 Planner 判定语义。
	IntentFulfilmentRequest fulfilment;
	fulfilment.intentName = intent.name;
	fulfilment.args = executionArguments;
	fulfilment.caller = QStringLiteral("agent");
	fulfilment.hasCaller = true;
	for (const QJsonValue& tag : call.metadata.value(QStringLiteral("tags")).toArray()) {
		if (tag.isString())
			fulfilment.tags.append(tag.toString());
	}
	const ExecutionPlan agentPlan =
		UlinCoreIntentPlanner(&k->m_intents).planFulfilment(fulfilment, intent, FulfilmentSource::Agent);
	if (!agentPlan.error.isEmpty()) {
		completeIntentFulfilment(generation, calls, index, call, IntentResult::failure(agentPlan.error));
		return;
	}

	k->m_shapeRunner->executeTool(agentPlan, intent, executionArguments, FulfilmentSource::Agent,
		[this, generation, calls, index, call](const IntentResult& result) {
			completeIntentFulfilment(generation, calls, index, call, result);
		});
}

void UlinCoreTurnFulfiller::completeIntentFulfilment(int generation, const QList<IntentCall>& calls, int index, const IntentCall& call, const IntentResult& result)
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
		const UlinCoreIntentRunner::VariableFiller liveFiller = [k, generation](const QJsonObject& request,
			const QJsonObject& context, QJsonValue* value, QString* error) {
			return k->m_fillerRunner->fill(generation, request, context, value, error);
		};
		if (!applyLiveVariables(call, result, &k->m_generationRunner->m_generationScope, liveFiller, &liveError))
			qWarning().noquote() << "[UlinCore] live defVar failed:" << liveError;
	}

	// 模型消费结构化 JSON；content 只用于 UI/日志。
	const QString modelContent = resultEnvelopeJson(stored, resultCharLimit(k->m_options, result));
	k->m_session->append(Message::intentResult(call.id, call.name, modelContent, !result.ok));
	if (result.ok) {
		QString intuitionError;
		if (!k->schemaIntuition().observeSuccessfulUse(call.name, call.metadata,
			contextTokenEstimate(k->m_session), &intuitionError))
			qWarning().noquote() << "[UlinCore] schema intuition observation save failed:" << intuitionError;
	}
	k->journal(QStringLiteral("tool/result"), QJsonObject{
		{ QStringLiteral("turnId"), m_turnId },
		{ QStringLiteral("callId"), call.id },
		{ QStringLiteral("name"), call.name },
		{ QStringLiteral("ok"), result.ok },
		{ QStringLiteral("content"), content }
	});
	emit k->intentFulfilmentFinished(m_turnId, call.id, call.name, stored);

	if (result.ok) {
		m_toolErrorTotal = 0;
	} else {
		++m_toolErrorTotal;
		const QString toolError = result.error.isEmpty() ? QStringLiteral("tool failed") : result.error;
		if (k->m_options.maxToolFailures > 0 && m_toolErrorTotal >= k->m_options.maxToolFailures) {
			finishTurn(generation, false,
				QStringLiteral("too many tool failures (last: %1)").arg(toolError), QString(), false);
			return;
		}
	}

	// 生成期成功调用 output 就是业务输出的终点：立即收尾并固化，不再请求
	// 下一轮模型，也不再执行同一批里后续的调用。否则模型有更多输出预算时
	// 会在业务 output 后追加 emitDef 等步骤，最后一个结果反而覆盖业务输出。
	if (result.ok && k->m_generationRunner->m_generationPending
		&& call.name == QStringLiteral("output")) {
		for (int skippedIndex = index + 1; skippedIndex < calls.size(); ++skippedIndex) {
			const IntentCall& skipped = calls.at(skippedIndex);
			const IntentResult notRun = IntentResult::failure(
				QStringLiteral("not executed: generation ended after successful output"));
			k->m_session->append(Message::intentResult(skipped.id, skipped.name,
				resultEnvelopeJson(notRun), true));
		}
		finishTurn(generation, true, QString(), content, false);
		return;
	}

	fulfilIntent(generation, calls, index + 1);
}

} // namespace UlinCore
