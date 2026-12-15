#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

namespace UlinCore
{
namespace
{
using namespace PromptContract;

QString catalogBlock(const QString& catalog)
{
	if (catalog.trimmed().isEmpty())
		return QString();
	return QStringLiteral("\n\nSaved intents:\n%1\n"
		"Inside a saved Intent/chain, refer to parameters with {\"$ref\":\"inputs.name\"} instead of hard-coding the current value. "
		"Do not put $ref in ordinary Chat tool calls; pass literal values there.\n")
		.arg(catalog);
}

QString agentCallRules()
{
	return QStringLiteral(
		"\nAgent IntentCall rules: withSkill must be combined with asPrompt; "
		"asSkill reads only the built-in skill and needs no external prompt; "
		"external prompt/skill metadata is rejected; "
		"Intent + save may define/persist, but save is forbidden on execution.\n"
		"Unified intent tool: /it is exposed as `intent` with {name, arguments}; "
		"Intent authoring metadata (Intent, defConst, defVar) belongs to the `intent` tool; " 
		"Use optional stepId at the top level of tool arguments, alongside __ulincore_meta. "
		"Prefer a dedicated tool when one exists; use `intent` for dynamic Intents and authoring. "
		"During execution, tags:[\"getDef\"] returns an existing Intent definition; it must be the only tag; caller may be present but is ignored, and no other metadata is allowed. "
		"metadata.Intent.name must equal the unified name. A definition without save is not persisted; "
		"do not mix save with execution tags.");
}

QString authoringPrompt()
{
	return QStringLiteral(
		"You author exactly one complete ULinCore Intent as JSON. No markdown.\n"
		"A reusable task: current inputs are one sample; constants stay fixed, variables are reproduced on every call.\n"
		"Return ONLY the JSON object.\n"
		"Fields: name, description, parameters, prompt, skill, chain, executor. Omit caller, tags, generationMode, generation rules.\n"
		"parameters may use default only for fixed reusable literals (e.g. a JS script); never bake current input values. "
		"prompt/skill are strings or arrays of strings or $ref objects.\n"
		"Use only $ref; never $param, [name], or {{name}}. Namespaces: inputs, constants, variables, steps.\n"
		"chain is an object with steps array. Each step: {id,intent,arguments,metadata}; metadata.caller must be chain. "
		"Do not use chain.constants or chain.variables.\n"
		"Use defConst for fixed literals and defVar for changing values. Every non-input literal requires defConst when allowBareLiterals is false. "
		"Do not bake task-derived prose into constants. output is a template for future runs and must reference steps/variables.\n"
		"If a prerequisite determines whether a step may run, put metadata.constraints on that step. "
		"Omit constraints for unconditional steps. Use $ref alone when only the argument value changes. "
		"Example: \"constraints\":[{\"when\":{\"left\":{\"$ref\":\"steps.readIndex.content\"},\"op\":\"contains\",\"right\":{\"$ref\":\"inputs.marker\"}}}]. "
		"Each item requires one when object. Add a sibling because string only if the reason needs explanation. "
		"Use inputs, available constants, earlier variables and earlier step results. "
		"All conditions must pass before the step runs. A false condition stops the chain.\n"
		"prompt-only Intent omits chain; Native Intent uses executor and omits chain; skill cannot execute alone.\n"
		"chain.steps[].intent and executor must be existing IDs.\n"
		"Native executors: builtin.read_file, builtin.list_dir, builtin.write_file, builtin.search_text, builtin.output, builtin.js, builtin.terminal, builtin.web_search, builtin.ask.\n"
		"JS: use executor builtin.js with a script parameter; put a reusable script in parameter default; no builtin js Intent. "
		"builtin.js/terminal require full-access."); 
}

QString generationConditionPrompt()
{
	return QStringLiteral(
		"\nBefore each work call, decide whether different inputs or earlier results could make the action inappropriate. "
		"If only the arguments would change, use $ref and omit constraints. "
		"If the action requires a prerequisite, obtain the evidence first, then put __ulincore_meta.constraints on the dependent call "
		"even when the prerequisite holds now. Keep __ulincore_meta alongside stepId, outside business arguments. "
		"Example: \"__ulincore_meta\":{\"constraints\":[{\"when\":{\"left\":{\"$ref\":\"steps.readIndex.content\"},\"op\":\"contains\",\"right\":{\"$ref\":\"inputs.marker\"}}}]}. "
		"Each item requires one when comparison. Add because beside when only to explain a non-obvious reason. "
		"Use values available before execution. Never reference this call's result, its defVar or future steps. "
		"All conditions must pass. On 'condition not met' the call was neither executed nor recorded. "
		"Reassess the task using the existing evidence and respect the prerequisite. On replay a false condition stops the chain.\n");
}

QString generationRulePrompt(const QJsonObject& rules)
{
	QString prompt = QStringLiteral(
		"You are executing a ULinCore generation turn.\n"
		"You are building a reusable task, not answering this one request. "
		"The current inputs are one example; future calls may provide different inputs. "
		"Constants stay frozen for every future call; variables are the slots that may change and must be reproduced. "
		"Reasoning is only one way to produce a variable, not the definition of a variable.\n"
		"Use $ref to inputs, constants, variables, and steps in tool arguments; the Kernel resolves them before execution.\n"
		"The Goal template keeps $ref markers; Generation inputs maps names to values.\n"
		"A value that equals an input MUST use $ref inputs.<name>; do not copy it as a literal or defConst.\n"
		"If a separate constant intentionally has the same name/value as an input, the first attempt is rejected; "
		"use forceConst:true only when the constant is fixed and must not vary with that parameter.\n"
		"Give each work call a unique top-level stepId alongside __ulincore_meta. "
		"Use $ref steps.<stepId> to reference an earlier step result. "
		"If a tool has a business parameter named stepId, call intent with the step name outside and the business value inside arguments.\n"
		"Do not set metadata.caller; the Kernel injects the Agent caller. If set, it must be \"agent\".\n"
		"Do not use bare literals when rules.allowBareLiterals is false.\n"
		"Use defConst for fixed literals and defVar for values that may vary with inputs or the task. "
		"Read the workflow_skill for the full constant/variable decision procedure, production rules, and examples.\n"
		"Do not bake today's task-derived prose into constants. output is a template for future runs.\n"
		"You must actually call the work tools required by the task; do not answer from memory.\n"
		"An output-only generation is invalid. Call output only after at least one successful work step.\n"
		"Finish by calling the output Intent yourself. Its template may contain literal display text and "
		"$ref values from inputs, constants, variables, and steps. Do not rely on the Kernel to append output.\n");
	prompt += UlinCorePromptBuilder::buildRuleFragments(rules);
	return prompt;
}
} // namespace

QString UlinCorePromptBuilder::defaultSystemPrompt()
{
	return QStringLiteral("You are ULin Core, a concise coding agent. Use tools when they help.");
}

QString UlinCorePromptBuilder::buildRuleFragments(const QJsonObject& rules)
{
	QStringList lines;
	if (rules.contains(QStringLiteral("allowBareLiterals"))
		&& !rules.value(QStringLiteral("allowBareLiterals")).toBool(true)) {
		lines.append(QStringLiteral("Do not use bare literals in step.arguments."));
		lines.append(QStringLiteral("Every literal must be defined by defConst and referenced by $ref constants.name."));
	}
	if (rules.value(QStringLiteral("requireVariableDescription")).toBool(false))
		lines.append(QStringLiteral("Every defVar must have a non-empty description."));
	if (rules.value(QStringLiteral("requireConstantDescription")).toBool(false))
		lines.append(QStringLiteral("Every defConst must have a non-empty description."));
	return lines.isEmpty() ? QString() : QStringLiteral("\n") + lines.join(QLatin1Char('\n')) + QLatin1Char('\n');
}

QString UlinCorePromptBuilder::buildFillPrompt(const QJsonObject& target, const QJsonObject& evidence)
{
	return QStringLiteral(
		"You are filling one runtime variable for a reusable ULinCore Intent.\n"
		"You are not defining a new Intent and you are not saving anything.\n"
		"Fill ONLY the current target. Use one null Intent call with metadata.caller=\"filler\".\n"
		"Put metadata.defVar = [{\"name\":\"<target name>\",\"value\":<value>}].\n"
		"Do not return a tool call or an Intent definition.\n"
		"Use the inputs, constants, tool/step results, and already-filled variables below as evidence.\n\n"
		"Current target:\n%1\n\n"
		"Context (inputs, constants, steps, prior variables):\n%2\n")
		.arg(QString::fromUtf8(QJsonDocument(target).toJson(QJsonDocument::Indented)),
			QString::fromUtf8(QJsonDocument(evidence).toJson(QJsonDocument::Indented)));
}

QString UlinCorePromptBuilder::buildRepairHint(const QString& validationError)
{
	if (validationError.trimmed().isEmpty())
		return QString();
	return QStringLiteral("Your generated Intent violated a rule:\n%1\n"
		"Fix the Intent before returning it again. Do not guess; use the schema and definitions.").arg(validationError);
}

QString UlinCorePromptBuilder::buildSystemPrompt(const PromptContext& context)
{
	const QString base = context.baseSystemPrompt.trimmed().isEmpty()
		? defaultSystemPrompt()
		: context.baseSystemPrompt.trimmed();
	const QString skill = context.workflowSkill.trimmed().isEmpty()
		? QString()
		: QStringLiteral("\n\n<workflow_skill>\n%1\n</workflow_skill>\n").arg(context.workflowSkill.trimmed());

	switch (context.phase) {
	case PromptContract::Phase::Authoring:
		return authoringPrompt() + skill + catalogBlock(context.intentCatalog);
	case PromptContract::Phase::SkillAuthoring:
		return QStringLiteral("You author reusable Intent skills. Return only the skill text, no markdown.");
	case PromptContract::Phase::Generation:
		if (context.generationMode == QLatin1String(kSnapshot)) {
			return base + QStringLiteral(
				"\n\nThis is a snapshot generation turn. Execute the task with tools. "
				"Do not author an Intent or define reusable definitions; the tool calls will be captured as-is.")
				+ generationConditionPrompt() + catalogBlock(context.intentCatalog);
		}
		if (context.generationMode == QLatin1String(kAgentDependent))
			return authoringPrompt() + generationConditionPrompt() + skill + catalogBlock(context.intentCatalog);
		return base + QStringLiteral("\n\nThis is a rule-dependent generation turn. The result will be captured as a chain.\n")
			+ generationRulePrompt(context.rules)
			+ generationConditionPrompt()
			+ skill
			+ agentCallRules()
			+ catalogBlock(context.intentCatalog);
	case PromptContract::Phase::Chat:
	default:

		// Chat 也能通过统一 intent 工具做 authoring，工作流 skill 不能丢。
		return base + skill + agentCallRules()
			+ QStringLiteral("\nIn Chat, use conditions only inside an Intent definition: "
				"__ulincore_meta.Intent.chain.steps[].metadata.constraints. "
				"Each item has one when object {left,op,right} and an optional because string. "
				"Omit direct __ulincore_meta.constraints on Chat calls.")
			+ catalogBlock(context.intentCatalog);
	}
}
} // namespace UlinCore
