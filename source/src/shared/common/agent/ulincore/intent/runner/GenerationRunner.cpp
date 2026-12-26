#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/prompt/WorkflowSkill.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"

#include <QEventLoop>
#include <QHash>
#include <QSet>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreGenerationRunner::run(const IntentFulfilmentRequest& fulfilment)
{
	runGeneration(fulfilment);
}

void UlinCoreGenerationRunner::runGeneration(const IntentFulfilmentRequest& fulfilment)
{
	if (isTemplateEmpty(fulfilment.promptOverride)) {
		m_kernel->m_turnFulfiller->fail(QStringLiteral("generation requires prompt"));
		return;
	}
	if (fulfilment.asPrompt() || fulfilment.asSkill() || fulfilment.withSkill()) {
		m_kernel->m_turnFulfiller->fail(QStringLiteral("generation mode cannot use execution tags"));
		return;
	}
	// 生成结果按标签分流：只生成、生成后继续对话，或边跑边收集来固化 steps。
	Intent generated;
	generated.name = fulfilment.intentName;
	generated.description = QStringLiteral("Generated intent");
	generated.prompt = fulfilment.promptOverride;
	generated.skill = fulfilment.hasSkillOverride ? QJsonValue(fulfilment.skillOverride) : QJsonValue(QString());
	generated.parameters = inferParameters(fulfilment.args);

	if (fulfilment.agentDependent() && fulfilment.rawGen()) {
		// rawGen: pure authoring. generateOnly only authors; otherwise author+execute.
		runAgentAuthoring(fulfilment);
		return;
	}

	if (fulfilment.genSkill() && isTemplateEmpty(generated.skill)) {
		runSkillAuthoring(fulfilment);
		return;
	}

	if (!fulfilment.agentDependent() && fulfilment.generateOnly()) {
		if (!storeGenerated(generated, fulfilment.save()))
			return;
		m_kernel->m_turnFulfiller->respond(fulfilment.rawText, QStringLiteral("intent %1 generated").arg(generated.name));
		return;
	}

	// 默认生成：先执行生成回合，行为链在 finishTurn 时固化成 chain[0] 的步骤。
	m_generationPending = true;
	m_generationSave = fulfilment.save();
	m_generationName = generated.name;
	m_generationPrompt = generated.prompt;
	m_generationSkill = generated.skill;
	m_generationRules = fulfilment.generationRules;
	m_generationMode = fulfilment.generationMode;
	m_generationParameters = generated.parameters;
	m_generationInputs = fulfilment.args;
	m_generationScope = UlinCoreScope();
	m_pendingConstants = QJsonObject();
	m_generationScope.inputs = fulfilment.args;
	m_generationWorkSteps = 0;
	m_generationStepCounter = 0;
	m_generationCalls.clear();
	QString prompt;
	if (generated.prompt.isString()) {
		prompt = generated.prompt.toString();
	} else {
		prompt = QString::fromUtf8(QJsonDocument(generated.prompt.toArray()).toJson(QJsonDocument::Compact));
	}
	const QString inputHint = QStringLiteral("\n\nGoal template:\n%1\n\nGeneration inputs:\n%2\n%3")
		.arg(prompt, QString::fromUtf8(QJsonDocument(fulfilment.args).toJson(QJsonDocument::Compact)),
			fulfilment.generationMode == QLatin1String(PromptContract::kSnapshot)
				? QStringLiteral("Use {\"$ref\":\"inputs.<name>\"} for arguments that should follow an input on replay.")
				: QStringLiteral("Use {\"$ref\":\"inputs.<name>\"} in tool arguments. "
					"Never replace an input value with a bare literal or a defConst."));
	m_kernel->m_turnFulfiller->runPromptText(inputHint);
}

void UlinCoreGenerationRunner::startAuthoring(int generation, const ModelRequest& request,
	const ModelCallbacks& callbacks)
{
	// 等上一请求清理完回调再开始下一次尝试。
	QTimer::singleShot(0, m_kernel, [this, generation, request, callbacks, model = m_kernel->m_model] {
		if (m_kernel->running() && generation == m_kernel->m_turnFulfiller->m_generation)
			model->start(request, callbacks);
	});
}

void UlinCoreGenerationRunner::runAgentAuthoring(const IntentFulfilmentRequest& fulfilment)
{
	runRawAuthoring(fulfilment, QString(), 0);
}

void UlinCoreGenerationRunner::runRawAuthoring(const IntentFulfilmentRequest& fulfilment,
	const QString& feedback, int attempt)
{
	if (!m_kernel->m_model) {
		m_kernel->m_turnFulfiller->fail(QStringLiteral("generationMode=agentDependent needs a model"));
		return;
	}

	UlinCoreScope scope;
	scope.inputs = fulfilment.args;
	QString renderError;
	const QString goal = renderTemplate(fulfilment.promptOverride, scope, &renderError);
	if (!renderError.isEmpty()) {
		m_kernel->m_turnFulfiller->fail(renderError);
		return;
	}

	const int generation = ++m_kernel->m_turnFulfiller->m_generation;

	ModelRequest request;
	PromptContext promptContext;
	promptContext.phase = PromptContract::Phase::Authoring;
	promptContext.baseSystemPrompt = m_kernel->m_options.systemPrompt;
	promptContext.generationMode = QStringLiteral("agentDependent");
	promptContext.rules = fulfilment.generationRules;
	promptContext.intentCatalog = m_kernel->m_intents.catalogText();
	promptContext.workflowSkill = selectWorkflowSkill(m_kernel->m_options.workflowSkill,
		m_kernel->m_options.workflowSkillCore, true);
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);
	request.temperature = 0.2;
	Message user;
	user.role = Role::User;
	user.text = QStringLiteral("Goal:\n%1\n\nArguments:\n%2\n\n"
		"Available intents and executors are listed in the system prompt.")
		.arg(goal,
			QString::fromUtf8(QJsonDocument(fulfilment.args).toJson(QJsonDocument::Compact)));
	if (!feedback.trimmed().isEmpty()) {
		user.text += QStringLiteral("\n\nPrevious attempt failed:\n%1\n"
			"Return a corrected complete Intent JSON only.").arg(feedback);
	}
	request.messages.append(user);

	ModelCallbacks callbacks;
	callbacks.onDelta = [](const QString&, const QString&) {};
	callbacks.onComplete = [this, generation, fulfilment, attempt](const QList<IntentCall>&, const QString& text,
		const QString&, const Usage& usage, const QString&) {
		if (generation != m_kernel->m_turnFulfiller->m_generation || !m_kernel->m_turnFulfiller->m_running)
			return;
		auto* turn = m_kernel->m_turnFulfiller.get();
		if (!turn->recordUsage(++turn->m_generation, usage))
			return;

		Intent authored;
		QString error;
		if (!parseIntentJson(text, &authored, &error)) {
			if (fulfilment.rawGen() && !fulfilment.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(fulfilment, error, attempt + 1);
				return;
			}
			m_kernel->m_turnFulfiller->fail(error);
			return;
		}
		authored.name = fulfilment.intentName;
		// rawGen 允许把固定脚本等字面量保留为参数默认值；当前输入值仍不应写死。

		if (!authored.hasPrompt() && !authored.hasChain() && !authored.hasNative()) {
			error = QStringLiteral("authored Intent has no executable form");
			if (fulfilment.rawGen() && !fulfilment.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(fulfilment, error, attempt + 1);
				return;
			}
			m_kernel->m_turnFulfiller->fail(error);
			return;
		}
		if (authored.hasNative() && !m_kernel->m_executors.contains(authored.executor)) {
			error = QStringLiteral("authored Intent uses unknown executor: %1").arg(authored.executor);
			if (fulfilment.rawGen() && !fulfilment.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(fulfilment, error, attempt + 1);
				return;
			}
			m_kernel->m_turnFulfiller->fail(error);
			return;
		}
		for (const ChainBranch& branch : authored.chain.branches) {
			for (const ChainStep& step : branch.steps) {
				if (step.intent == authored.name || !m_kernel->m_intents.contains(step.intent)) {
					error = QStringLiteral("authored chain references unknown intent: %1").arg(step.intent);
					if (fulfilment.rawGen() && !fulfilment.generateOnly() && attempt + 1 < 3) {
						runRawAuthoring(fulfilment, error, attempt + 1);
						return;
					}
					m_kernel->m_turnFulfiller->fail(error);
					return;
				}
			}
		}
		if (!validateIntentReferences(authored, &error)
			|| !validateRuleDependent(authored, fulfilment.generationRules, &error)) {
			if (fulfilment.rawGen() && !fulfilment.generateOnly() && attempt + 1 < 3) {
				runRawAuthoring(fulfilment, error, attempt + 1);
				return;
			}
			m_kernel->m_turnFulfiller->fail(error);
			return;
		}

		if (!storeGenerated(authored, fulfilment.save()))
			return;
		if (fulfilment.generateOnly()) {
			m_kernel->m_turnFulfiller->respond(fulfilment.rawText, QStringLiteral("intent %1 authored").arg(authored.name));
			return;
		}
		beginRawExecution(fulfilment, authored, fulfilment.args, fulfilment.rawText, attempt);
	};
	callbacks.onError = [this, generation](const QString& error) {
		if (generation != m_kernel->m_turnFulfiller->m_generation)
			return;
		m_kernel->m_turnFulfiller->fail(error);
	};
	startAuthoring(generation, request, callbacks);
}

void UlinCoreGenerationRunner::beginRawExecution(const IntentFulfilmentRequest& fulfilment,
	const Intent& intent, const QJsonObject& args, const QString& rawText, int attempt)
{
	if (attempt + 1 < 3) {
		m_kernel->m_turnFulfiller->m_retryRaw = [this, fulfilment, attempt](const QString& feedback) {
			runRawAuthoring(fulfilment, feedback, attempt + 1);
		};
	}
	executeAuthoredIntent(intent, args, rawText);
}

void UlinCoreGenerationRunner::executeAuthoredIntent(const Intent& intent, const QJsonObject& args, const QString& rawText)
{
	QJsonObject bound;
	QString error;
	if (!bindParameters(intent, args, &bound, &error)) {
		m_kernel->m_turnFulfiller->fail(error);
		return;
	}

	if (intent.hasNative() || intent.hasChain()) {
		m_kernel->m_directRunner->run(intent, bound, rawText);
		return;
	}
	if (intent.hasPrompt()) {
		QString renderError;
		QString text = m_kernel->m_contentRunner.renderValue(intent.prompt, bound, &renderError);
		if (!renderError.isEmpty()) {
			m_kernel->m_turnFulfiller->fail(renderError);
			return;
		}
		if (intent.hasSkill()) {
			const QString skill = m_kernel->m_contentRunner.renderValue(intent.skill, bound, &renderError);
			if (!renderError.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(renderError);
				return;
			}
			if (!skill.trimmed().isEmpty())
				text += QStringLiteral("\n\n[Skill]\n") + skill;
		}
		m_kernel->m_turnFulfiller->runPromptText(text);
		return;
	}

	m_kernel->m_turnFulfiller->fail(QStringLiteral("authored Intent has no executable form"));
}

void UlinCoreGenerationRunner::runSkillAuthoring(const IntentFulfilmentRequest& fulfilment)
{
	if (!m_kernel->m_model) {
		m_kernel->m_turnFulfiller->fail(QStringLiteral("genSkill needs a model"));
		return;
	}

	const int generation = ++m_kernel->m_turnFulfiller->m_generation;

	// genSkill：先让模型写出 skill 文本，再进入生成/执行流程。
	ModelRequest request;
	PromptContext promptContext;
	promptContext.phase = PromptContract::Phase::SkillAuthoring;
	promptContext.baseSystemPrompt = m_kernel->m_options.systemPrompt;
	request.systemPrompt = UlinCorePromptBuilder::buildSystemPrompt(promptContext);
	request.temperature = 0.2;
	UlinCoreScope scope;
	scope.inputs = fulfilment.args;
	QString renderError;
	const QString goal = renderTemplate(fulfilment.promptOverride, scope, &renderError);
	if (!renderError.isEmpty()) {
		m_kernel->m_turnFulfiller->fail(renderError);
		return;
	}

	Message user;
	user.role = Role::User;
	user.text = QStringLiteral("Create a concise reusable skill for this goal:\n") + goal;
	request.messages.append(user);

	ModelCallbacks callbacks;
	callbacks.onDelta = [](const QString&, const QString&) {};
	callbacks.onComplete = [this, generation, fulfilment](const QList<IntentCall>&, const QString& text, const QString&, const Usage& usage, const QString&) {
		if (generation != m_kernel->m_turnFulfiller->m_generation || !m_kernel->m_turnFulfiller->m_running)
			return;
		auto* turn = m_kernel->m_turnFulfiller.get();
		if (!turn->recordUsage(++turn->m_generation, usage))
			return;
		const QString skill = text.trimmed();
		if (skill.isEmpty()) {
			m_kernel->m_turnFulfiller->fail(QStringLiteral("skill generation returned empty"));
			return;
		}
		Intent generated;
		generated.name = fulfilment.intentName;
		generated.description = QStringLiteral("Generated intent");
		generated.prompt = fulfilment.promptOverride;
		generated.skill = QJsonValue(skill);
		generated.parameters = inferParameters(fulfilment.args);
		if (!storeGenerated(generated, fulfilment.save()))
			return;

		if (fulfilment.generateOnly()) {
			m_kernel->m_turnFulfiller->respond(fulfilment.rawText, QStringLiteral("intent %1 generated").arg(generated.name));
			return;
		}
		QString renderError;
		const QString prompt = m_kernel->m_contentRunner.renderValue(generated.prompt, fulfilment.args, &renderError);
		if (!renderError.isEmpty()) {
			m_kernel->m_turnFulfiller->fail(renderError);
			return;
		}
		m_kernel->m_turnFulfiller->runPromptText(prompt);
	};
	callbacks.onError = [this, generation](const QString& error) {
		if (generation != m_kernel->m_turnFulfiller->m_generation)
			return;
		m_kernel->m_turnFulfiller->fail(error);
	};
	startAuthoring(generation, request, callbacks);
}

bool UlinCoreGenerationRunner::storeGenerated(const Intent& intent, bool persist)
{
	QString error;
	if (m_kernel->addIntent(intent, persist, &error))
		return true;
	m_kernel->m_turnFulfiller->fail(error);
	return false;
}

QString UlinCoreGenerationRunner::finishPendingGeneration(bool ok)
{
	if (!m_generationPending)
		return {};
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
	m_pendingConstants = QJsonObject();
	m_generationWorkSteps = 0;
	m_generationCalls.clear();

	// 只有整轮成功才把命中的工具调用固化成入口分支 chain[0] 的步骤。
	if (!ok || name.trimmed().isEmpty())
		return {};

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
	generated.chain.branches.clear();
	generated.chain.branches.append(ChainBranch{});
	QVector<ChainStep>& generatedSteps = generated.chain.branches.first().steps;
	for (const IntentCall& call : calls) {
		if (call.name.trimmed().isEmpty())
			continue;
		ChainStep step;
		step.id = call.stepId;

		// 允许 null 定义步骤复用生产步骤的 stepId：折叠进生产步骤，而不是产生重复 id。
		if (call.name == QStringLiteral("null") && stepIndexById.contains(step.id)) {
			ChainStep& target = generatedSteps[stepIndexById.value(step.id)];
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
		generatedSteps.append(step);
		if (!stepIndexById.contains(step.id))
			stepIndexById.insert(step.id, generatedSteps.size() - 1);
	}
	bool hasOutput = false;
	bool dynamicOutput = false;
	for (const ChainStep& step : generatedSteps) {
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
		return QStringLiteral("generated intent rejected: %1").arg(message);
	}
	QString referenceError;
	if (!validateIntentReferences(generated, &referenceError)
		|| !validateRuleDependent(generated, generationRules, &referenceError))
		return QStringLiteral("generated intent rejected: %1").arg(referenceError);
	QString saveError;
	if (!m_kernel->addIntent(generated, save, &saveError))
		return saveError;
	return {};
}

} // namespace UlinCore
