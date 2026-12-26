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
	for (const ChainBranch& branch : intent.chain.branches) {
		for (const ChainStep& step : branch.steps) {
			if (!step.intent.isEmpty())
				dependencies.append(step.intent);
		}
	}
	definition.insert(QStringLiteral("dependencies"), dependencies);
	definition.insert(QStringLiteral("editable"), true);
	return definition;
}
} // namespace

UlinCoreIntentPlanner::UlinCoreIntentPlanner(const UlinCoreIntentStore* store,
	const QSet<QString>& hidden, bool allowJs)
	: m_store(store)
	, m_hidden(hidden)
	, m_allowJs(allowJs)
{
}

bool UlinCoreIntentPlanner::canInvestigate(const Intent& intent) const
{
	QSet<QString> path, verified;
	return intent.name != QStringLiteral("null") && intent.executor != QStringLiteral("builtin.output")
		&& canInvestigate(intent, path, verified);
}

bool UlinCoreIntentPlanner::canInvestigate(const Intent& intent, QSet<QString>& path,
	QSet<QString>& verified) const
{
	if (intent.name.isEmpty() || m_hidden.contains(intent.name) || path.contains(intent.name) || path.size() >= 32)
		return false;
	if (verified.contains(intent.name))
		return true;
	if (intent.hasNative()) {
		// 按实际执行器授权，兼顾别名和链内的输出步骤。
		static const QSet<QString> readOnly{
			QStringLiteral("builtin.read_file"), QStringLiteral("builtin.list_dir"), QStringLiteral("builtin.search_text"),
			QStringLiteral("builtin.web_search"), QStringLiteral("builtin.output")
		};
		const auto& id = intent.executor;
		return !m_hidden.contains(id.mid(QStringLiteral("builtin.").size()))
			&& (readOnly.contains(id) || (m_allowJs && id == QStringLiteral("builtin.js")));
	}
	if (!intent.hasChain())
		return intent.hasPrompt() || intent.hasSkill();
	if (!m_store)
		return false;
	path.insert(intent.name);
	for (const ChainBranch& branch : intent.chain.branches) {
		for (const ChainStep& step : branch.steps) {
			// 调查链不能再次请求模型填充。
			for (const auto& def : step.metadata.value(QStringLiteral("defVar")).toArray()) {
				const auto source = def.toObject().value(QStringLiteral("source")).toObject();
				if (source.value(QStringLiteral("kind")) == QStringLiteral("reasoning"))
					return false;
			}
			const auto target = m_store->find(step.intent);
			if (!isReviewStep(step.intent, step.metadata, &target) && !canInvestigate(target, path, verified))
				return false;
		}
	}
	path.remove(intent.name);
	verified.insert(intent.name);
	return true;
}

void UlinCoreIntentPlanner::dispatch(const IntentFulfilmentRequest& fulfilment,
	const UlinCoreRunnerSet& runners)
{
	const FulfilmentPlan plan = this->plan(fulfilment);

	if (plan.route == DispatchRoute::Error) {
		runners.model->fail(plan.error.isEmpty()
			? QStringLiteral("invalid intent syntax")
			: plan.error);
		return;
	}
	if (plan.route == DispatchRoute::Prompt) {
		QString prompt = fulfilment.promptText;
		if (prompt.trimmed().isEmpty())
			prompt = fulfilment.rawText;
		runners.model->prompt(prompt);
		return;
	}
	if (plan.route == DispatchRoute::DefinitionQuery) {
		runners.model->definition(fulfilment.rawText, plan.definition);
		return;
	}
	if (plan.route == DispatchRoute::Generation) {
		runners.generation->run(fulfilment);
		return;
	}
	if (plan.route == DispatchRoute::DefinitionOnly || plan.route == DispatchRoute::DefinitionAndExecute) {
		if (!runners.definition->add(plan.intent, fulfilment) || plan.route == DispatchRoute::DefinitionOnly)
			return;
	}
	runners.shape->run(plan.execution, plan.intent, fulfilment);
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

bool UlinCoreIntentPlanner::validateFulfilment(const IntentFulfilmentRequest& fulfilment, QString* error)
{
	const QStringList& tags = fulfilment.tags;

	if (!fulfilment.getDef() && fulfilment.hasCaller
		&& fulfilment.caller != QStringLiteral("user")
		&& fulfilment.caller != QStringLiteral("agent")) {
		*error = fulfilment.caller == QStringLiteral("chain")
			? QStringLiteral("caller=chain only applies to chain steps")
			: QStringLiteral("unknown caller: %1").arg(fulfilment.caller);
		return false;
	}

	if (fulfilment.hasGenerationMode) {
		const QString& mode = fulfilment.generationMode;
		if (mode != QStringLiteral("snapshot")
			&& mode != QStringLiteral("ruleDependent")
			&& mode != QStringLiteral("agentDependent")) {
			*error = QStringLiteral("unknown generationMode: %1").arg(mode);
			return false;
		}
	}

	if (fulfilment.defineOnly() && !fulfilment.hasDefinition) {
		*error = QStringLiteral("definition payload required for defineOnly");
		return false;
	}

	if (!validateTags(tags, error))
		return false;

	// onFalse 是完整 Intent 定义里步骤顶层的字段，不是工作调用元数据。
	// 工作调用不能携带跳转；定义里的步骤 onFalse 由 validateIntentReferences 校验。
	for (auto it = fulfilment.rawMetadata.constBegin(); it != fulfilment.rawMetadata.constEnd(); ++it) {
		if (it.key().compare(QStringLiteral("onFalse"), Qt::CaseInsensitive) == 0) {
			*error = QStringLiteral("onFalse is only allowed as a top-level step field in a full Intent definition; working calls cannot carry jump targets");
			return false;
		}
	}

	const bool tagAsPrompt = tags.contains(QStringLiteral("asPrompt"));
	const bool tagAsSkill = tags.contains(QStringLiteral("asSkill"));
	const bool tagWithSkill = tags.contains(QStringLiteral("withSkill"));
	const bool tagGenerateOnly = tags.contains(QStringLiteral("generateOnly"));
	const bool tagGenSkill = tags.contains(QStringLiteral("genSkill"));
	const bool tagDefineOnly = tags.contains(QStringLiteral("defineOnly"));
	const bool tagRawGen = tags.contains(QStringLiteral("rawGen"));
	const bool executionTag = tagAsPrompt || tagAsSkill || tagWithSkill;

	if (fulfilment.hasGenerationMode
		&& (executionTag || tagDefineOnly || fulfilment.hasDefinition)) {
		*error = QStringLiteral("generationMode only applies to generation requests");
		return false;
	}
	if (tagGenerateOnly && fulfilment.hasGenerationMode
		&& fulfilment.generationMode != QStringLiteral("agentDependent")) {
		*error = QStringLiteral("generateOnly requires generationMode=agentDependent when generationMode is explicit");
		return false;
	}
	if (tagGenSkill && !fulfilment.agentDependent()) {
		*error = QStringLiteral("genSkill requires generationMode=agentDependent");
		return false;
	}
	if (tagRawGen && !fulfilment.agentDependent()) {
		*error = QStringLiteral("rawGen requires generationMode=agentDependent");
		return false;
	}
	if (tagRawGen && executionTag) {
		*error = QStringLiteral("rawGen cannot be combined with execution tags");
		return false;
	}
	if (tagRawGen && (fulfilment.hasDefinition || tagDefineOnly)) {
		*error = QStringLiteral("rawGen cannot be combined with definition tags");
		return false;
	}
	if (fulfilment.agentDependent() && !fulfilment.hasPromptOverride) {
		*error = QStringLiteral("generationMode=agentDependent requires prompt");
		return false;
	}
	if (tagAsPrompt && fulfilment.hasPromptOverride) {
		*error = QStringLiteral("asPrompt rejects external prompt");
		return false;
	}
	if (tagAsPrompt && fulfilment.hasSkillOverride && !tagWithSkill) {
		*error = QStringLiteral("asPrompt rejects external skill unless withSkill is set");
		return false;
	}
	if (tagAsSkill && !fulfilment.hasPromptOverride) {
		*error = QStringLiteral("asSkill requires an external prompt");
		return false;
	}
	if (tagWithSkill && fulfilment.hasPromptOverride) {
		*error = QStringLiteral("withSkill rejects external prompt");
		return false;
	}
	if (tagGenSkill && !fulfilment.hasPromptOverride) {
		*error = QStringLiteral("genSkill requires prompt");
		return false;
	}
	if (tagGenSkill && fulfilment.hasSkillOverride) {
		*error = QStringLiteral("genSkill forbids external skill");
		return false;
	}
	if ((fulfilment.agentDependent() || tagGenSkill) && executionTag) {
		*error = QStringLiteral("agentDependent generation cannot be combined with execution tags");
		return false;
	}
	if (tagGenerateOnly && !fulfilment.hasPromptOverride) {
		*error = QStringLiteral("generateOnly requires prompt");
		return false;
	}
	if (tagGenerateOnly && fulfilment.hasDefinition) {
		*error = QStringLiteral("generateOnly cannot be combined with definition/execution");
		return false;
	}
	if (fulfilment.hasDefinition
		&& (fulfilment.hasPromptOverride || fulfilment.hasSkillOverride)) {
		*error = QStringLiteral("Intent definition rejects external prompt/skill");
		return false;
	}
	if (tagDefineOnly && fulfilment.agentDependent()) {
		*error = QStringLiteral("defineOnly cannot be combined with execution/agent/generation tags");
		return false;
	}
	if (fulfilment.hasDefinition
		&& (executionTag || fulfilment.agentDependent() || tagGenSkill || tagGenerateOnly)) {
		*error = QStringLiteral("Intent definition cannot be combined with execution/agent/generation tags");
		return false;
	}
	if (fulfilment.getDef()) {
		if (fulfilment.tags.size() != 1) {
			*error = QStringLiteral("getDef cannot be combined with other tags");
			return false;
		}
		bool metadataOk = false;
		bool hasTags = false;
		for (auto it = fulfilment.rawMetadata.constBegin(); it != fulfilment.rawMetadata.constEnd(); ++it) {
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
		if (fulfilment.hasDefinition || fulfilment.hasGenerationMode
			|| fulfilment.hasPromptOverride || fulfilment.hasSkillOverride
			|| fulfilment.save() || fulfilment.defineOnly()) {
			*error = QStringLiteral("getDef is only valid for an execution-phase intent fulfilment request");
			return false;
		}
	}
	return true;
}

FulfilmentPlan UlinCoreIntentPlanner::plan(const IntentFulfilmentRequest& fulfilment) const
{
	FulfilmentPlan plan;

	if (fulfilment.kind == FulfilmentKind::Error) {
		plan.error = fulfilment.error.isEmpty()
			? QStringLiteral("invalid intent syntax")
			: fulfilment.error;
		return plan;
	}

	if (fulfilment.kind == FulfilmentKind::Prompt || fulfilment.kind == FulfilmentKind::Empty) {
		plan.route = DispatchRoute::Prompt;
		return plan;
	}

	const QString name = fulfilment.intentName;
	if (!validateFulfilment(fulfilment, &plan.error))
		return plan;

	if (fulfilment.getDef()) {
		if (!m_store || !m_store->contains(name)) {
			plan.error = QStringLiteral("unknown intent: %1").arg(name);
			return plan;
		}
		plan.intent = m_store->find(name);
		plan.definition = definitionJson(plan.intent);
		plan.route = DispatchRoute::DefinitionQuery;
		return plan;
	}

	if (fulfilment.hasDefinition) {
		if (name.trimmed().isEmpty()) {
			plan.error = QStringLiteral("intent definition requires a name");
			return plan;
		}
		Intent definition = fulfilment.definition;
		definition.name = name;
		if (!definition.hasPrompt() && !definition.hasSkill()
			&& !definition.hasChain() && !definition.hasNative()) {
			plan.error = QStringLiteral("intent %1 definition is empty").arg(name);
			return plan;
		}
		QString error;
		if (!validateIntentReferences(definition, &error)
			|| !validateRuleDependent(definition, fulfilment.generationRules, &error)) {
			plan.error = error;
			return plan;
		}
		plan.intent = definition;
		if (fulfilment.defineOnly()) {
			plan.route = DispatchRoute::DefinitionOnly;
			return plan;
		}
		// Prompt-only 是合法可执行形态；只有 skill、没有 prompt/chain/native 时
		// 必须先 defineOnly，避免定义后无法执行却已经写入 store。
		if (!definition.hasPrompt() && !definition.hasChain() && !definition.hasNative()) {
			plan.error = QStringLiteral("intent %1 has no executable form; use defineOnly").arg(name);
			return plan;
		}
		plan.execution = planExecution(definition, fulfilment);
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

	if (fulfilment.save()) {
		plan.error = QStringLiteral("intent %1 already exists; save requires definition/generation mode").arg(name);
		return plan;
	}

	plan.intent = m_store->find(name);
	plan.execution = planExecution(plan.intent, fulfilment);
	if (!plan.execution.error.isEmpty()) {
		plan.error = plan.execution.error;
		return plan;
	}
	plan.route = DispatchRoute::Execution;
	return plan;
}

ExecutionPlan UlinCoreIntentPlanner::planFulfilment(const IntentFulfilmentRequest& fulfilment, const Intent& target,
	FulfilmentSource source) const
{
	ExecutionPlan plan;
	QString error;

	if (source == FulfilmentSource::UserText && fulfilment.hasCaller && fulfilment.caller == QStringLiteral("filler")) {
		plan.error = QStringLiteral("caller=filler requires an active fill request");
		return plan;
	}
	if (source == FulfilmentSource::Filler) {
		const bool submitting = target.name == QStringLiteral("null");
		if ((fulfilment.hasCaller && fulfilment.caller != QStringLiteral("filler"))
			|| (submitting && !fulfilment.hasCaller)) {
			plan.error = QStringLiteral("filler calls require caller=filler");
			return plan;
		}
		if (!fulfilment.tags.isEmpty() || fulfilment.hasDefinition || fulfilment.hasGenerationMode
			|| fulfilment.hasPromptOverride || fulfilment.hasSkillOverride) {
			plan.error = QStringLiteral("filler cannot define, save or generate intents or use tags");
			return plan;
		}
		for (auto it = fulfilment.rawMetadata.begin(); it != fulfilment.rawMetadata.end(); ++it) {
			if (it.key() != QStringLiteral("caller") && !(submitting && it.key() == QStringLiteral("defVar"))) {
				plan.error = QStringLiteral("unsupported filler metadata: %1").arg(it.key());
				return plan;
			}
		}
		if (submitting) {
			plan.shape = ExecutionShape::Empty; // 值由 FillRunner 提交，不执行 null。
			return plan;
		}
		if (!canInvestigate(target)) {
			plan.error = QStringLiteral("intent unavailable for filler investigation: %1").arg(fulfilment.intentName);
			return plan;
		}
	} else if (source == FulfilmentSource::Agent) {
		if (fulfilment.hasCaller && fulfilment.caller != QStringLiteral("agent")) {
			plan.error = QStringLiteral("agent intent fulfilment requires caller=agent");
			return plan;
		}
		if (fulfilment.hasGenerationMode || fulfilment.genSkill() || fulfilment.generateOnly() || fulfilment.rawGen()) {
			plan.error = QStringLiteral("agent cannot request generation metadata/tags");
			return plan;
		}
		if (fulfilment.hasPromptOverride || fulfilment.hasSkillOverride) {
			plan.error = QStringLiteral("agent intent fulfilment rejects external prompt/skill");
			return plan;
		}
	} else if (source == FulfilmentSource::Chain) {
		if (fulfilment.hasCaller && fulfilment.caller != QStringLiteral("chain")) {
			plan.error = QStringLiteral("chain step caller must be chain");
			return plan;
		}
		if (fulfilment.hasGenerationMode || fulfilment.genSkill() || fulfilment.generateOnly() || fulfilment.rawGen()) {
			plan.error = QStringLiteral("chain step cannot request generation metadata/tags");
			return plan;
		}
		// 链步骤携带的 Intent 定义来自生成期捕获：普通内联调用按原定义执行但不保存；
		// defineOnly 定义步骤由 IntentRunner 只在本次链内登记、不执行。此处绝不保存。
		if (!fulfilment.hasDefinition && (fulfilment.defineOnly() || fulfilment.save())) {
			plan.error = QStringLiteral("chain step cannot define or save an Intent");
			return plan;
		}
		if (fulfilment.hasPromptOverride || fulfilment.hasSkillOverride) {
			plan.error = QStringLiteral("chain step rejects external prompt/skill");
			return plan;
		}
	}

	if (!validateTags(fulfilment.tags, &error)) {
		plan.error = error;
		return plan;
	}

	return planExecution(target, fulfilment);
}

ExecutionPlan UlinCoreIntentPlanner::planExecution(const Intent& intent, const IntentFulfilmentRequest& fulfilment) const
{
	ExecutionPlan plan;

	// Agent 只能“读内容”，不能带外部 prompt/skill；内容模式优先于执行。
	if (fulfilment.caller == QStringLiteral("agent") || fulfilment.caller == QStringLiteral("filler")) {
		if (fulfilment.hasPromptOverride || fulfilment.hasSkillOverride) {
			plan.error = QStringLiteral("agent intent fulfilment rejects external prompt/skill");
			return plan;
		}
		const bool contentMode = fulfilment.asPrompt() || fulfilment.asSkill() || fulfilment.withSkill()
			|| (!intent.hasChain() && !intent.hasNative() && (intent.hasPrompt() || intent.hasSkill()));
		if (contentMode) {
			plan.shape = ExecutionShape::Content;
			if (fulfilment.asSkill())
				plan.content = ContentPick::Skill;
			else if (fulfilment.withSkill())
				plan.content = ContentPick::PromptAndSkill;
			else if (fulfilment.asPrompt())
				plan.content = ContentPick::Prompt;
			else
				plan.content = defaultContentPick(intent);
			return plan;
		}
	}

	// 用户 /it 的 asSkill：外部 prompt + skill，最终起一轮模型回合。
	if (fulfilment.asSkill()) {
		if (!fulfilment.hasPromptOverride) {
			plan.error = QStringLiteral("intent %1 asSkill requires an external prompt").arg(intent.name);
			return plan;
		}
		plan.shape = ExecutionShape::PromptTurn;
		plan.content = ContentPick::ExternalPromptAndSkill;
		return plan;
	}

	// 用户 /it 的 withSkill：内置 prompt + 内置/外部 skill，必须叠加 asPrompt。
	if (fulfilment.withSkill()) {
		if (fulfilment.hasPromptOverride) {
			plan.error = QStringLiteral("intent %1 withSkill rejects external prompt").arg(intent.name);
			return plan;
		}
		if (!fulfilment.asPrompt()) {
			plan.error = QStringLiteral("intent %1 withSkill requires asPrompt").arg(intent.name);
			return plan;
		}
		plan.shape = ExecutionShape::PromptTurn;
		plan.content = ContentPick::PromptAndSkill;
		return plan;
	}

	if (fulfilment.asPrompt() || intent.defaultPromptMode()) {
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
