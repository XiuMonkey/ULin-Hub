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
void UlinCoreGenerationRunner::run(const IntentInvocation& invocation)
{
	runGeneration(invocation);
}

void UlinCoreGenerationRunner::runGeneration(const IntentInvocation& invocation)
{
	if (isTemplateEmpty(invocation.promptOverride)) {
		emit m_kernel->errorOccurred(QStringLiteral("generation requires prompt"));
		return;
	}
	if (invocation.asPrompt() || invocation.asSkill() || invocation.withSkill()) {
		emit m_kernel->errorOccurred(QStringLiteral("generation mode cannot use execution tags"));
		return;
	}
	// 生成结果按标签分流：只生成、生成后继续对话，或边跑边收集来固化 steps。
	Intent generated;
	generated.name = invocation.intentName;
	generated.description = QStringLiteral("Generated intent");
	generated.prompt = invocation.promptOverride;
	generated.skill = invocation.hasSkillOverride ? QJsonValue(invocation.skillOverride) : QJsonValue(QString());
	generated.parameters = inferParameters(invocation.args);

	if (invocation.agentDependent() && invocation.rawGen()) {
		// rawGen: pure authoring. generateOnly only authors; otherwise author+execute.
		runAgentAuthoring(invocation);
		return;
	}

	if (invocation.genSkill() && isTemplateEmpty(generated.skill)) {
		runSkillAuthoring(invocation);
		return;
	}


	if (!invocation.agentDependent() && invocation.generateOnly()) {
		m_kernel->addIntent(generated, invocation.save());
		finishGeneratedTurn(invocation.rawText, QStringLiteral("intent %1 generated").arg(generated.name));
		return;
	}

	// 默认生成：先执行生成回合，行为链在 finishTurn 时固化成 chain.steps。
	m_generationPending = true;
	m_generationSave = invocation.save();
	m_generationName = generated.name;
	m_generationPrompt = generated.prompt;
	m_generationSkill = generated.skill;
	m_generationRules = invocation.generationRules;
	m_generationMode = invocation.generationMode;
	m_generationParameters = generated.parameters;
	m_generationInputs = invocation.args;
	m_generationScope = UlinCoreScope();
	m_generationScope.inputs = invocation.args;
	m_generationWorkSteps = 0;
	m_generationStepIds.clear();
	m_generationUsedStepIds.clear();
	m_generationStepCounter = 0;
	m_generationCalls.clear();
	QString prompt;
	if (generated.prompt.isString()) {
		prompt = generated.prompt.toString();
	} else {
		prompt = QString::fromUtf8(QJsonDocument(generated.prompt.toArray()).toJson(QJsonDocument::Compact));
	}
	const QString inputHint = QStringLiteral(
		"\n\nGoal template:\n%1\n\nGeneration inputs:\n%2\n"
		"Use {\"$ref\":\"inputs.<name>\"} in tool arguments. "
		"Never replace an input value with a bare literal or a defConst.")
		.arg(prompt,
			QString::fromUtf8(QJsonDocument(invocation.args).toJson(QJsonDocument::Compact)));
	m_kernel->m_turnInvoker->runPromptText(invocation.rawText, inputHint);
}

void UlinCoreGenerationRunner::runAgentAuthoring(const IntentInvocation& invocation)
{
	runRawAuthoring(invocation, QString(), 0);
}

void UlinCoreGenerationRunner::runRawAuthoring(const IntentInvocation& invocation,
	const QString& feedback, int attempt)
{
	if (!m_kernel->m_model) {
		emit m_kernel->errorOccurred(QStringLiteral("generationMode=agentDependent needs a model"));
		return;
	}

	UlinCoreScope scope;
	scope.inputs = invocation.args;
	QString renderError;
	const QString goal = renderTemplate(invocation.promptOverride, scope, &renderError);
	if (!renderError.isEmpty()) {
		emit m_kernel->errorOccurred(renderError);
		return;
	}

	m_kernel->m_turnInvoker->m_running = true;
	m_kernel->m_turnInvoker->m_cancelled = false;
	m_kernel->m_turnInvoker->m_steps = 0;
	m_kernel->m_turnInvoker->m_turnUsage = Usage();
	++m_kernel->m_turnInvoker->m_generation;
	const int generation = m_kernel->m_turnInvoker->m_generation;

	ModelRequest request;
	PromptContext promptContext;
	promptContext.phase = PromptContract::Phase::Authoring;
	promptContext.baseSystemPrompt = m_kernel->m_options.systemPrompt;
	promptContext.generationMode = QStringLiteral("agentDependent");
	promptContext.rules = invocation.generationRules;
	promptContext.intentCatalog = m_kernel->m_intents.catalogText();
	promptContext.workflowSkill = m_kernel->m_options.workflowSkill;
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);
	request.temperature = 0.2;
	request.maxTokens = 4096;
	Message user;
	user.role = Role::User;
	user.text = QStringLiteral("Goal:\n%1\n\nArguments:\n%2\n\nBuiltin executors:\n"
		"builtin.read_file, builtin.list_dir, builtin.write_file, builtin.search_text, "
		"builtin.output, builtin.js, builtin.terminal\n"
		"Available intents are listed in the system prompt.")
		.arg(goal,
			QString::fromUtf8(QJsonDocument(invocation.args).toJson(QJsonDocument::Compact)));
	if (!feedback.trimmed().isEmpty()) {
		user.text += QStringLiteral("\n\nPrevious attempt failed:\n%1\n"
			"Return a corrected complete Intent JSON only.").arg(feedback);
	}
	request.messages.append(user);

	ModelCallbacks callbacks;
	callbacks.onDelta = [](const QString&, const QString&) {};
	callbacks.onComplete = [this, generation, invocation, attempt](const QList<IntentCall>&, const QString& text,
		const QString&, const Usage& usage, const QString&) {
		if (generation != m_kernel->m_turnInvoker->m_generation || !m_kernel->m_turnInvoker->m_running)
			return;
		m_kernel->m_turnInvoker->m_turnUsage.add(usage);

		Intent authored;
		QString error;
		if (!parseIntentJson(text, &authored, &error)) {
			if (invocation.rawGen() && !invocation.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(invocation, error, attempt + 1);
				return;
			}
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(error);
			return;
		}
		authored.name = invocation.intentName;
		for (IntentParameter& parameter : authored.parameters)
			parameter.defaultValue = QJsonValue(QJsonValue::Undefined);

		if (!authored.hasPrompt() && !authored.hasChain() && !authored.hasNative()) {
			error = QStringLiteral("authored Intent has no executable form");
			if (invocation.rawGen() && !invocation.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(invocation, error, attempt + 1);
				return;
			}
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(error);
			return;
		}
		if (authored.hasNative() && !m_kernel->m_executors.contains(authored.executor)) {
			error = QStringLiteral("authored Intent uses unknown executor: %1").arg(authored.executor);
			if (invocation.rawGen() && !invocation.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(invocation, error, attempt + 1);
				return;
			}
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(error);
			return;
		}
		for (const ChainStep& step : authored.chain.steps) {
			if (step.intent == authored.name || !m_kernel->m_intents.contains(step.intent)) {
				error = QStringLiteral("authored chain references unknown intent: %1").arg(step.intent);
				if (invocation.rawGen() && !invocation.generateOnly() && attempt + 1 < 3) {
					runRawAuthoring(invocation, error, attempt + 1);
					return;
				}
				m_kernel->m_turnInvoker->m_running = false;
				emit m_kernel->errorOccurred(error);
				return;
			}
		}
		if (!validateIntentReferences(authored, &error)
			|| !validateRuleDependent(authored, invocation.generationRules, &error)) {
			if (invocation.rawGen() && !invocation.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(invocation, error, attempt + 1);
				return;
			}
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(error);
			return;
		}

		m_kernel->addIntent(authored, invocation.save());
		if (invocation.generateOnly()) {
			finishGeneratedTurn(invocation.rawText, QStringLiteral("intent %1 authored").arg(authored.name));
			return;
		}
		beginRawExecution(invocation, authored, invocation.args, invocation.rawText, attempt);
	};
	callbacks.onError = [this, generation](const QString& error) {
		if (generation != m_kernel->m_turnInvoker->m_generation)
			return;
		m_kernel->m_turnInvoker->m_running = false;
		emit m_kernel->errorOccurred(error);
	};
	m_kernel->m_model->start(request, callbacks);
}

void UlinCoreGenerationRunner::beginRawExecution(const IntentInvocation& invocation,
	const Intent& intent, const QJsonObject& args, const QString& rawText, int attempt)
{
	if (m_rawTurnConnection) {
		QObject::disconnect(m_rawTurnConnection);
		m_rawTurnConnection = QMetaObject::Connection();
	}
	m_rawAwaitingResult = true;
	m_rawTurnConnection = QObject::connect(m_kernel, &UlinCoreKernel::turnFinished,
		m_kernel, [this, invocation, attempt](const TurnResult& result) {
			if (!m_rawAwaitingResult)
				return;
			m_rawAwaitingResult = false;
			if (m_rawTurnConnection) {
				QObject::disconnect(m_rawTurnConnection);
				m_rawTurnConnection = QMetaObject::Connection();
			}
			if (result.cancelled || result.ok)
				return;
			const QString feedback = result.error.isEmpty() ? result.finalText : result.error;
			if (attempt + 1 < 3)
				runRawAuthoring(invocation, feedback, attempt + 1);
		});
	executeAuthoredIntent(intent, args, rawText);
}
void UlinCoreGenerationRunner::executeAuthoredIntent(const Intent& intent, const QJsonObject& args, const QString& rawText)
{
	QJsonObject bound;
	QString error;
	if (!bindParameters(intent, args, &bound, &error)) {
		m_kernel->m_turnInvoker->m_running = false;
		emit m_kernel->errorOccurred(error);
		return;
	}

	if (intent.hasNative()) {
		m_kernel->m_directRunner->run(intent, bound, rawText);
		return;
	}
	if (intent.hasChain()) {
		m_kernel->m_directRunner->run(intent, bound, rawText);
		return;
	}
	if (intent.hasPrompt()) {
		QString renderError;
		QString text = m_kernel->m_contentRunner.renderValue(intent.prompt, bound, &renderError);
		if (!renderError.isEmpty()) {
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(renderError);
			return;
		}
		if (intent.hasSkill()) {
			const QString skill = m_kernel->m_contentRunner.renderValue(intent.skill, bound, &renderError);
			if (!renderError.isEmpty()) {
				m_kernel->m_turnInvoker->m_running = false;
				emit m_kernel->errorOccurred(renderError);
				return;
			}
			if (!skill.trimmed().isEmpty())
				text += QStringLiteral("\n\n[Skill]\n") + skill;
		}
		m_kernel->m_turnInvoker->runPromptText(rawText, text);
		return;
	}

	m_kernel->m_turnInvoker->m_running = false;
	emit m_kernel->errorOccurred(QStringLiteral("authored Intent has no executable form"));
}

void UlinCoreGenerationRunner::runSkillAuthoring(const IntentInvocation& invocation)
{
	if (!m_kernel->m_model) {
		emit m_kernel->errorOccurred(QStringLiteral("genSkill needs a model"));
		return;
	}

	m_kernel->m_turnInvoker->m_running = true;
	m_kernel->m_turnInvoker->m_cancelled = false;
	m_kernel->m_turnInvoker->m_steps = 0;
	m_kernel->m_turnInvoker->m_turnUsage = Usage();
	++m_kernel->m_turnInvoker->m_generation;
	const int generation = m_kernel->m_turnInvoker->m_generation;

	// genSkill：先让模型写出 skill 文本，再进入生成/执行流程。
	ModelRequest request;
	PromptContext promptContext;
	promptContext.phase = PromptContract::Phase::SkillAuthoring;
	promptContext.baseSystemPrompt = m_kernel->m_options.systemPrompt;
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);
	request.temperature = 0.2;
	request.maxTokens = 512;
	UlinCoreScope scope;
	scope.inputs = invocation.args;
	QString renderError;
	const QString goal = renderTemplate(invocation.promptOverride, scope, &renderError);
	if (!renderError.isEmpty()) {
		m_kernel->m_turnInvoker->m_running = false;
		emit m_kernel->errorOccurred(renderError);
		return;
	}

	Message user;
	user.role = Role::User;
	user.text = QStringLiteral("Create a concise reusable skill for this goal:\n") + goal;
	request.messages.append(user);

	ModelCallbacks callbacks;
	callbacks.onDelta = [](const QString&, const QString&) {};
	callbacks.onComplete = [this, generation, invocation](const QList<IntentCall>&, const QString& text, const QString&, const Usage& usage, const QString&) {
		if (generation != m_kernel->m_turnInvoker->m_generation || !m_kernel->m_turnInvoker->m_running)
			return;
		m_kernel->m_turnInvoker->m_turnUsage.add(usage);
		const QString skill = text.trimmed();
		if (skill.isEmpty()) {
			m_kernel->m_turnInvoker->m_running = false;
			emit m_kernel->errorOccurred(QStringLiteral("skill generation returned empty"));
			return;
		}
		Intent generated;
		generated.name = invocation.intentName;
		generated.description = QStringLiteral("Generated intent");
		generated.prompt = invocation.promptOverride;
		generated.skill = QJsonValue(skill);
		generated.parameters = inferParameters(invocation.args);
		m_kernel->addIntent(generated, invocation.save());

		if (invocation.generateOnly()) {
			finishGeneratedTurn(invocation.rawText, QStringLiteral("intent %1 generated").arg(generated.name));
			return;
		}
		QString renderError;
		const QString prompt = m_kernel->m_contentRunner.renderValue(generated.prompt, invocation.args, &renderError);
		if (!renderError.isEmpty()) {
			emit m_kernel->errorOccurred(renderError);
			return;
		}
		m_kernel->m_turnInvoker->runPromptText(invocation.rawText, prompt);
	};
	callbacks.onError = [this, generation](const QString& error) {
		if (generation != m_kernel->m_turnInvoker->m_generation)
			return;
		m_kernel->m_turnInvoker->m_running = false;
		emit m_kernel->errorOccurred(error);
	};
	m_kernel->m_model->start(request, callbacks);
}

void UlinCoreGenerationRunner::finishGeneratedTurn(const QString& rawText, const QString& text)
{
	m_kernel->m_session->appendUserText(rawText);
	m_kernel->m_turnInvoker->m_running = true;
	m_kernel->m_turnInvoker->m_cancelled = false;
	m_kernel->m_turnInvoker->m_steps = 0;
	m_kernel->m_turnInvoker->m_turnUsage = Usage();
	m_kernel->m_turnInvoker->m_turnId = QUuid::createUuid().toString(QUuid::WithoutBraces);
	++m_kernel->m_turnInvoker->m_generation;
	m_kernel->journal(QStringLiteral("turn/start"), QJsonObject{
		{ QStringLiteral("turnId"), m_kernel->m_turnInvoker->m_turnId },
		{ QStringLiteral("text"), rawText }
	});
	emit m_kernel->turnStarted(m_kernel->m_turnInvoker->m_turnId);

	Message message;
	message.role = Role::Assistant;
	message.text = text;
	message.createdAt = QDateTime::currentMSecsSinceEpoch();
	m_kernel->m_session->append(message);
	emit m_kernel->assistantMessage(message);
	m_kernel->m_turnInvoker->finishTurn(m_kernel->m_turnInvoker->m_generation, true, QString(), text, false);
}

void UlinCoreGenerationRunner::finishPendingGeneration(bool ok)
{
	if (!m_generationPending)
		return;
	m_generationPending = false;
	const bool save = m_generationSave;
	const QString name = m_generationName;
	const QJsonValue prompt = m_generationPrompt;
	const QJsonValue skill = m_generationSkill;
	const QJsonObject generationRules = m_generationRules;
	const QString mode = m_generationMode;
	const QVector<IntentParameter> parameters = m_generationParameters;
	const QJsonObject inputs = m_generationInputs;
	const QList<IntentCall> calls = m_generationCalls;
	m_generationSave = false;
	m_generationName.clear();
	m_generationPrompt = QJsonValue();
	m_generationSkill = QJsonValue();
	m_generationRules = QJsonObject();
	m_generationMode.clear();
	m_generationParameters.clear();
	m_generationInputs = QJsonObject();
	m_generationScope = UlinCoreScope();
	m_generationWorkSteps = 0;
	m_generationCalls.clear();

	// 只有整轮成功才把命中的工具调用固化成 chain.steps。
	if (!ok || name.trimmed().isEmpty())
		return;

	Intent generated;
	generated.name = name;
	generated.description = QStringLiteral("Generated intent");
	generated.prompt = prompt;
	generated.skill = skill;
	generated.parameters = parameters;
	const QString resolvedMode = mode.isEmpty() ? QStringLiteral("ruleDependent") : mode;

	QJsonObject constants;
	int constantIndex = 0;
	QHash<QString, int> stepIndexById;
	for (int i = 0; i < calls.size(); ++i) {
		const IntentCall& call = calls.at(i);
		if (call.name.trimmed().isEmpty())
			continue;
		ChainStep step;
		const QString requestedStepId = m_generationStepIds.value(QString::number(i),
			call.metadata.value(QStringLiteral("stepId")).toString().trimmed());
		step.id = requestedStepId.isEmpty() ? QStringLiteral("step_%1").arg(i + 1) : requestedStepId;

		// 允许 null 定义步骤复用生产步骤的 stepId：折叠进生产步骤，而不是产生重复 id。
		if (call.name == QStringLiteral("null") && !requestedStepId.isEmpty()
			&& stepIndexById.contains(requestedStepId)) {
			ChainStep& target = generated.chain.steps[stepIndexById.value(requestedStepId)];
			for (const QString& key : { QStringLiteral("defConst"), QStringLiteral("defVar") }) {
				QJsonArray merged = target.metadata.value(key).toArray();
				for (const QJsonValue& value : call.metadata.value(key).toArray())
					merged.append(value);
				if (!merged.isEmpty())
					target.metadata.insert(key, merged);
			}
			continue;
		}
		step.intent = call.name;
		step.metadata = call.metadata;
		step.metadata.remove(QStringLiteral("stepId"));
		step.metadata.insert(QStringLiteral("caller"), QStringLiteral("chain"));
		if (resolvedMode == QStringLiteral("snapshot")) {
			step.arguments = call.arguments;
		} else {
			QSet<QString> before;
			for (auto it = constants.constBegin(); it != constants.constEnd(); ++it)
				before.insert(it.key());
			step.arguments = parameterizeGeneratedValue(call.arguments, inputs, &constants, &constantIndex).toObject();
			QJsonArray defs = step.metadata.value(QStringLiteral("defConst")).toArray();
			for (auto it = constants.constBegin(); it != constants.constEnd(); ++it) {
				if (before.contains(it.key()))
					continue;
				QJsonObject constant = it.value().toObject();
				defs.append(QJsonObject{
					{ QStringLiteral("name"), it.key() },
					{ QStringLiteral("value"), constant.value(QStringLiteral("value")) }
				});
			}
			if (!defs.isEmpty())
				step.metadata.insert(QStringLiteral("defConst"), defs);
		}
		generated.chain.steps.append(step);
		if (!stepIndexById.contains(step.id))
			stepIndexById.insert(step.id, generated.chain.steps.size() - 1);
	}
	bool hasOutput = false;
	bool dynamicOutput = false;
	for (const ChainStep& step : generated.chain.steps) {
		if (step.intent != QStringLiteral("output"))
			continue;
		hasOutput = true;
		if (referencesDynamicValue(step.arguments.value(QStringLiteral("template"))))
			dynamicOutput = true;
	}
	if (resolvedMode == QStringLiteral("ruleDependent") && (!hasOutput || !dynamicOutput)) {
		const QString message = !hasOutput
			? QStringLiteral("generated intent has no output step")
			: QStringLiteral("generated output must reference steps.* or variables.*");
		emit m_kernel->errorOccurred(QStringLiteral("generated intent rejected: %1").arg(message));
		return;
	}
	QString referenceError;
	if (!validateIntentReferences(generated, &referenceError)) {
		qWarning().noquote() << "[UlinCore] generated intent reference error:" << referenceError;
		emit m_kernel->errorOccurred(QStringLiteral("generated intent rejected: %1").arg(referenceError));
		return;
	}
	if (!validateRuleDependent(generated, generationRules, &referenceError)) {
		qWarning().noquote() << "[UlinCore] generated intent classification error:" << referenceError;
		emit m_kernel->errorOccurred(QStringLiteral("generated intent rejected: %1").arg(referenceError));
		return;
	}
	m_kernel->addIntent(generated, save);
}

} // namespace UlinCore
