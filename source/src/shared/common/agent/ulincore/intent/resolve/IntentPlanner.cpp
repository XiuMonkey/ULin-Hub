#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/IntentStore.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"

namespace UlinCore
{
namespace
{
ContentPick defaultContentPick(const Intent& intent)
{
	if (!intent.hasPrompt() && intent.hasSkill())
		return ContentPick::Skill;
	if (intent.hasPrompt() && intent.hasSkill())
		return ContentPick::PromptAndSkill;
	return ContentPick::Prompt;
}
} // namespace

namespace {
QJsonObject definitionJson(const Intent& intent)
{
	QJsonObject definition = intent.toJson();
	QJsonArray dependencies;
	for (const ChainStep& step : intent.chain.steps) {
		if (!step.intent.isEmpty())
			dependencies.append(step.intent);
	}
	definition.insert(QStringLiteral("dependencies"), dependencies);
	definition.insert(QStringLiteral("editable"), true);
	return definition;
}
} // namespace

UlinCoreIntentPlanner::UlinCoreIntentPlanner(const UlinCoreIntentStore* store)
	: m_store(store)
{
}

void UlinCoreIntentPlanner::dispatch(const IntentInvocation& invocation,
	const UlinCoreRunnerSet& runners)
{
	const InvocationPlan plan = this->plan(invocation);

	if (plan.route == DispatchRoute::Error) {
		runners.model->fail(plan.error.isEmpty()
			? QStringLiteral("invalid intent syntax")
			: plan.error);
		return;
	}
	if (plan.route == DispatchRoute::Prompt) {
		QString prompt = invocation.promptText;
		if (prompt.trimmed().isEmpty())
			prompt = invocation.rawText;
		runners.model->prompt(invocation.rawText, prompt);
		return;
	}
	if (plan.route == DispatchRoute::DefinitionQuery) {
		runners.model->definition(invocation.rawText, plan.definition);
		return;
	}
	if (plan.route == DispatchRoute::Generation) {
		runners.generation->run(invocation);
		return;
	}
	if (plan.route == DispatchRoute::DefinitionOnly) {
		runners.definition->add(plan.intent, invocation.save());
		return;
	}
	if (plan.route == DispatchRoute::DefinitionAndExecute) {
		runners.definition->add(plan.intent, invocation.save());
		runners.shape->run(plan.execution, plan.intent, invocation);
		return;
	}
	runners.shape->run(plan.execution, plan.intent, invocation);
}

bool UlinCoreIntentPlanner::validateTags(const QStringList& tags, QString* error)
{
	static const QStringList knownTags{
		QStringLiteral("asPrompt"), QStringLiteral("asSkill"),
		QStringLiteral("withSkill"), QStringLiteral("generateOnly"),
		QStringLiteral("save"), QStringLiteral("genSkill"),
		QStringLiteral("defineOnly"), QStringLiteral("rawGen"), QStringLiteral("getDef")
	};
	QStringList seen;
	for (const QString& tag : tags) {
		if (!knownTags.contains(tag)) {
			if (error)
				*error = QStringLiteral("unknown tag: %1").arg(tag);
			return false;
		}
		if (seen.contains(tag)) {
			if (error)
				*error = QStringLiteral("duplicate tag: %1").arg(tag);
			return false;
		}
		seen.append(tag);
	}

	const bool asPrompt = tags.contains(QStringLiteral("asPrompt"));
	const bool asSkill = tags.contains(QStringLiteral("asSkill"));
	const bool withSkill = tags.contains(QStringLiteral("withSkill"));
	const bool save = tags.contains(QStringLiteral("save"));
	const bool defineOnly = tags.contains(QStringLiteral("defineOnly"));
	const bool generateOnly = tags.contains(QStringLiteral("generateOnly"));
	const bool genSkill = tags.contains(QStringLiteral("genSkill"));
	const bool executionTag = asPrompt || asSkill || withSkill;

	if (asPrompt && asSkill) {
		if (error)
			*error = QStringLiteral("asPrompt and asSkill cannot both be set");
		return false;
	}
	if (asSkill && withSkill) {
		if (error)
			*error = QStringLiteral("asSkill and withSkill cannot both be set");
		return false;
	}
	if (withSkill && !asPrompt) {
		if (error)
			*error = QStringLiteral("withSkill requires asPrompt");
		return false;
	}
	if (save && executionTag) {
		if (error)
			*error = QStringLiteral("save cannot be combined with execution tags");
		return false;
	}
	if (defineOnly && !save) {
		if (error)
			*error = QStringLiteral("defineOnly requires save");
		return false;
	}
	if (generateOnly && !save) {
		if (error)
			*error = QStringLiteral("generateOnly requires save");
		return false;
	}
	if (defineOnly && (executionTag || generateOnly || genSkill)) {
		if (error)
			*error = QStringLiteral("defineOnly cannot be combined with execution/generation tags");
		return false;
	}
	if (generateOnly && executionTag) {
		if (error)
			*error = QStringLiteral("generateOnly cannot be combined with execution tags");
		return false;
	}
	if (genSkill && executionTag) {
		if (error)
			*error = QStringLiteral("genSkill cannot be combined with execution tags");
		return false;
	}
	return true;
}

bool UlinCoreIntentPlanner::validateInvocation(const IntentInvocation& invocation, QString* error)
{
	const QStringList& tags = invocation.tags;

	if (!invocation.getDef() && invocation.hasCaller
		&& invocation.caller != QStringLiteral("user")
		&& invocation.caller != QStringLiteral("agent")) {
		*error = invocation.caller == QStringLiteral("chain")
			? QStringLiteral("caller=chain only applies to chain steps")
			: QStringLiteral("unknown caller: %1").arg(invocation.caller);
		return false;
	}

	if (invocation.hasGenerationMode) {
		const QString& mode = invocation.generationMode;
		if (mode != QStringLiteral("snapshot")
			&& mode != QStringLiteral("ruleDependent")
			&& mode != QStringLiteral("agentDependent")) {
			*error = QStringLiteral("unknown generationMode: %1").arg(mode);
			return false;
		}
	}

	if (invocation.defineOnly() && !invocation.hasDefinition) {
		*error = QStringLiteral("definition payload required for defineOnly");
		return false;
	}

	if (!validateTags(tags, error))
		return false;

	const bool tagAsPrompt = tags.contains(QStringLiteral("asPrompt"));
	const bool tagAsSkill = tags.contains(QStringLiteral("asSkill"));
	const bool tagWithSkill = tags.contains(QStringLiteral("withSkill"));
	const bool tagGenerateOnly = tags.contains(QStringLiteral("generateOnly"));
	const bool tagGenSkill = tags.contains(QStringLiteral("genSkill"));
	const bool tagDefineOnly = tags.contains(QStringLiteral("defineOnly"));
	const bool tagRawGen = tags.contains(QStringLiteral("rawGen"));
	const bool executionTag = tagAsPrompt || tagAsSkill || tagWithSkill;

	if (invocation.hasGenerationMode
		&& (executionTag || tagDefineOnly || invocation.hasDefinition)) {
		*error = QStringLiteral("generationMode only applies to generation calls");
		return false;
	}
	if (tagGenerateOnly && invocation.hasGenerationMode
		&& invocation.generationMode != QStringLiteral("agentDependent")) {
		*error = QStringLiteral("generateOnly requires generationMode=agentDependent when generationMode is explicit");
		return false;
	}
	if (tagGenSkill && !invocation.agentDependent()) {
		*error = QStringLiteral("genSkill requires generationMode=agentDependent");
		return false;
	}
	if (tagRawGen && !invocation.agentDependent()) {
		*error = QStringLiteral("rawGen requires generationMode=agentDependent");
		return false;
	}
	if (tagRawGen && executionTag) {
		*error = QStringLiteral("rawGen cannot be combined with execution tags");
		return false;
	}
	if (tagRawGen && (invocation.hasDefinition || tagDefineOnly)) {
		*error = QStringLiteral("rawGen cannot be combined with definition tags");
		return false;
	}
	if (invocation.agentDependent() && !invocation.hasPromptOverride) {
		*error = QStringLiteral("generationMode=agentDependent requires prompt");
		return false;
	}
	if (tagAsPrompt && invocation.hasPromptOverride) {
		*error = QStringLiteral("asPrompt rejects external prompt");
		return false;
	}
	if (tagAsPrompt && invocation.hasSkillOverride && !tagWithSkill) {
		*error = QStringLiteral("asPrompt rejects external skill unless withSkill is set");
		return false;
	}
	if (tagAsSkill && !invocation.hasPromptOverride) {
		*error = QStringLiteral("asSkill requires an external prompt");
		return false;
	}
	if (tagWithSkill && invocation.hasPromptOverride) {
		*error = QStringLiteral("withSkill rejects external prompt");
		return false;
	}
	if (tagGenSkill && !invocation.hasPromptOverride) {
		*error = QStringLiteral("genSkill requires prompt");
		return false;
	}
	if (tagGenSkill && invocation.hasSkillOverride) {
		*error = QStringLiteral("genSkill forbids external skill");
		return false;
	}
	if ((invocation.agentDependent() || tagGenSkill) && executionTag) {
		*error = QStringLiteral("agentDependent generation cannot be combined with execution tags");
		return false;
	}
	if (tagGenerateOnly && !invocation.hasPromptOverride) {
		*error = QStringLiteral("generateOnly requires prompt");
		return false;
	}
	if (tagGenerateOnly && invocation.hasDefinition) {
		*error = QStringLiteral("generateOnly cannot be combined with definition/execution");
		return false;
	}
	if (invocation.hasDefinition
		&& (invocation.hasPromptOverride || invocation.hasSkillOverride)) {
		*error = QStringLiteral("Intent definition rejects external prompt/skill");
		return false;
	}
	if (tagDefineOnly && invocation.agentDependent()) {
		*error = QStringLiteral("defineOnly cannot be combined with execution/agent/generation tags");
		return false;
	}
	if (invocation.hasDefinition
		&& (executionTag || invocation.agentDependent() || tagGenSkill || tagGenerateOnly)) {
		*error = QStringLiteral("Intent definition cannot be combined with execution/agent/generation tags");
		return false;
	}
	if (invocation.getDef()) {
		if (invocation.tags.size() != 1) {
			*error = QStringLiteral("getDef cannot be combined with other tags");
			return false;
		}
		bool metadataOk = false;
		bool hasTags = false;
		for (auto it = invocation.rawMetadata.constBegin(); it != invocation.rawMetadata.constEnd(); ++it) {
			if (it.key().compare(QStringLiteral("tags"), Qt::CaseInsensitive) == 0) {
				hasTags = true;
				metadataOk = true;
				continue;
			}
			if (it.key().compare(QStringLiteral("caller"), Qt::CaseInsensitive) == 0)
				continue;
			metadataOk = false;
			break;
		}
		// tags 必须存在；caller 可以带，但对 getDef 没有语义。
		if (!hasTags || !metadataOk) {
			*error = QStringLiteral("getDef cannot be combined with other metadata");
			return false;
		}
		if (invocation.hasDefinition || invocation.hasGenerationMode
			|| invocation.hasPromptOverride || invocation.hasSkillOverride
			|| invocation.save() || invocation.defineOnly()) {
			*error = QStringLiteral("getDef is only valid for an execution-phase intent call");
			return false;
		}
	}
	return true;
}

InvocationPlan UlinCoreIntentPlanner::plan(const IntentInvocation& invocation) const
{
	InvocationPlan plan;

	if (invocation.kind == InvocationKind::Error) {
		plan.error = invocation.error.isEmpty()
			? QStringLiteral("invalid intent syntax")
			: invocation.error;
		return plan;
	}

	if (invocation.kind == InvocationKind::Prompt || invocation.kind == InvocationKind::Empty) {
		plan.route = DispatchRoute::Prompt;
		return plan;
	}

	const QString name = invocation.intentName;
	if (!validateInvocation(invocation, &plan.error))
		return plan;

	if (invocation.getDef()) {
		if (!m_store || !m_store->contains(name)) {
			plan.error = QStringLiteral("unknown intent: %1").arg(name);
			return plan;
		}
		plan.intent = m_store->find(name);
		plan.definition = definitionJson(plan.intent);
		plan.route = DispatchRoute::DefinitionQuery;
		return plan;
	}

	if (invocation.hasDefinition) {
		if (name.trimmed().isEmpty()) {
			plan.error = QStringLiteral("intent definition requires a name");
			return plan;
		}
		Intent definition = invocation.definition;
		definition.name = name;
		if (!definition.hasPrompt() && !definition.hasSkill()
			&& !definition.hasChain() && !definition.hasNative()) {
			plan.error = QStringLiteral("intent %1 definition is empty").arg(name);
			return plan;
		}
		QString error;
		if (!validateIntentReferences(definition, &error)
			|| !validateRuleDependent(definition, invocation.generationRules, &error)) {
			plan.error = error;
			return plan;
		}
		plan.intent = definition;
		if (invocation.defineOnly()) {
			plan.route = DispatchRoute::DefinitionOnly;
			return plan;
		}
		// Prompt-only 是合法可执行形态；只有 skill、没有 prompt/chain/native 时
		// 必须先 defineOnly，避免定义后无法执行却已经写入 store。
		if (!definition.hasPrompt() && !definition.hasChain() && !definition.hasNative()) {
			plan.error = QStringLiteral("intent %1 has no executable form; use defineOnly").arg(name);
			return plan;
		}
		plan.execution = planExecution(definition, invocation);
		if (!plan.execution.error.isEmpty()) {
			plan.error = plan.execution.error;
			return plan;
		}
		plan.route = DispatchRoute::DefinitionAndExecute;
		return plan;
	}

	const bool known = m_store && m_store->contains(name);
	if (!known) {
		plan.route = DispatchRoute::Generation;
		return plan;
	}

	if (invocation.save()) {
		plan.error = QStringLiteral("intent %1 already exists; save requires definition/generation mode").arg(name);
		return plan;
	}

	plan.intent = m_store->find(name);
	plan.execution = planExecution(plan.intent, invocation);
	if (!plan.execution.error.isEmpty()) {
		plan.error = plan.execution.error;
		return plan;
	}
	plan.route = DispatchRoute::Execution;
	return plan;
}

ExecutionPlan UlinCoreIntentPlanner::planCall(const IntentInvocation& invocation, const Intent& target,
	CallSource source) const
{
	ExecutionPlan plan;
	QString error;

	if (source == CallSource::Agent) {
		if (invocation.hasCaller && invocation.caller != QStringLiteral("agent")) {
			plan.error = QStringLiteral("agent intent call caller must be agent");
			return plan;
		}
		if (invocation.hasGenerationMode || invocation.genSkill() || invocation.generateOnly() || invocation.rawGen()) {
			plan.error = QStringLiteral("agent cannot request generation metadata/tags");
			return plan;
		}
		if (invocation.hasPromptOverride || invocation.hasSkillOverride) {
			plan.error = QStringLiteral("agent intent call rejects external prompt/skill");
			return plan;
		}
	} else if (source == CallSource::Chain) {
		if (invocation.hasCaller && invocation.caller != QStringLiteral("chain")) {
			plan.error = QStringLiteral("chain step caller must be chain");
			return plan;
		}
		if (invocation.hasGenerationMode || invocation.genSkill() || invocation.generateOnly() || invocation.rawGen()) {
			plan.error = QStringLiteral("chain step cannot request generation metadata/tags");
			return plan;
		}
		if (invocation.hasDefinition || invocation.defineOnly() || invocation.save()) {
			plan.error = QStringLiteral("chain step cannot define or save an Intent");
			return plan;
		}
		if (invocation.hasPromptOverride || invocation.hasSkillOverride) {
			plan.error = QStringLiteral("chain step rejects external prompt/skill");
			return plan;
		}
	}

	if (!validateTags(invocation.tags, &error)) {
		plan.error = error;
		return plan;
	}

	return planExecution(target, invocation);
}

ExecutionPlan UlinCoreIntentPlanner::planExecution(const Intent& intent, const IntentInvocation& invocation) const
{
	ExecutionPlan plan;

	// Agent 只能“读内容”，不能带外部 prompt/skill；内容模式优先于执行。
	if (invocation.caller == QStringLiteral("agent")) {
		if (invocation.hasPromptOverride || invocation.hasSkillOverride) {
			plan.error = QStringLiteral("agent intent call rejects external prompt/skill");
			return plan;
		}
		const bool contentMode = invocation.asPrompt() || invocation.asSkill() || invocation.withSkill()
			|| (!intent.hasChain() && !intent.hasNative() && (intent.hasPrompt() || intent.hasSkill()));
		if (contentMode) {
			plan.shape = ExecutionShape::Content;
			if (invocation.asSkill())
				plan.content = ContentPick::Skill;
			else if (invocation.withSkill())
				plan.content = ContentPick::PromptAndSkill;
			else if (invocation.asPrompt())
				plan.content = ContentPick::Prompt;
			else
				plan.content = defaultContentPick(intent);
			return plan;
		}
	}

	// 用户 /it 的 asSkill：外部 prompt + skill，最终起一轮模型回合。
	if (invocation.asSkill()) {
		if (!invocation.hasPromptOverride) {
			plan.error = QStringLiteral("intent %1 asSkill requires an external prompt").arg(intent.name);
			return plan;
		}
		plan.shape = ExecutionShape::PromptTurn;
		plan.content = ContentPick::ExternalPromptAndSkill;
		return plan;
	}

	// 用户 /it 的 withSkill：内置 prompt + 内置/外部 skill，必须叠加 asPrompt。
	if (invocation.withSkill()) {
		if (invocation.hasPromptOverride) {
			plan.error = QStringLiteral("intent %1 withSkill rejects external prompt").arg(intent.name);
			return plan;
		}
		if (!invocation.asPrompt()) {
			plan.error = QStringLiteral("intent %1 withSkill requires asPrompt").arg(intent.name);
			return plan;
		}
		plan.shape = ExecutionShape::PromptTurn;
		plan.content = ContentPick::PromptAndSkill;
		return plan;
	}

	if (invocation.asPrompt() || intent.defaultPromptMode()) {
		plan.shape = ExecutionShape::PromptTurn;
		plan.content = ContentPick::Prompt;
		return plan;
	}

	if (intent.hasNative()) {
		plan.shape = ExecutionShape::Native;
		return plan;
	}
	if (!intent.hasChain()) {
		plan.shape = ExecutionShape::Empty;
		return plan;
	}
	plan.shape = ExecutionShape::Chain;
	return plan;
}
} // namespace UlinCore
