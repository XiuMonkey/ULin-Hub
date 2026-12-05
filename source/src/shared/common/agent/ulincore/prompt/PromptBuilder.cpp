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
		"When a saved intent declares parameters, refer to them with "
		"{\"$ref\":\"inputs.name\"} in tool arguments instead of hard-coding the current value.\n")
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
		"dedicated tool calls normally need only caller/stepId/tags. "
		"Prefer a dedicated tool when one exists; use `intent` for dynamic Intents and authoring. "
		"metadata.Intent.name must equal the unified name. A definition without save is not persisted; "
		"do not mix save with execution tags.\n"
		"Native JS: use the built-in `js` tool for direct isolated JavaScript execution (script + args + timeoutMs). "
		"To make a reusable JS Intent, define executor \"builtin.js\" and put the script in a parameter default. "
		"builtin.js requires full-access permission.");
}

QString authoringPrompt()
{
	return QStringLiteral(
		"You author exactly one complete ULinCore Intent as JSON.\n"
		"You are designing a reusable task, not answering this one request. "
		"The current inputs are one example; future calls may provide different inputs. "
		"Constants stay frozen for every future call; variables are the slots that may change and must be reproduced. "
		"Reasoning is only one way to produce a variable, not the definition of a variable.\n"
		"Return ONLY one JSON object. No markdown.\n"
		"Top-level fields: name, description, parameters, prompt, skill, chain, executor.\n"
		"Do not return generationMode, caller, tags, or generation rules.\n"
		"parameters may contain default only for fixed reusable literals (e.g. a JS script); do not bake current input values. prompt/skill are strings or arrays of strings / {\"$ref\":\"...\"}.\n"
		"Use only $ref; never use $param, [name], or {{name}}.\n"
		"Ref namespaces: inputs, constants, variables, steps.\n"
		"chain must be {\"steps\":[...]}. Do not use chain.constants or chain.variables.\n"
		"Each step: {id,intent,arguments,metadata,constraints}.\n"
		"metadata.caller must be \"chain\".\n"
		"Use defConst for fixed literals and defVar for values that may vary with inputs or the task. "
		"Read the workflow_skill for the full constant/variable decision procedure, production rules, and examples.\n"
		"Every non-input literal must be defined by defConst when rules.allowBareLiterals is false.\n"
		"Do not bake today's task-derived prose into constants. output is a template for future runs.\n"
		"Finish by using the output Intent yourself; its template may contain literal display text and "
		"$ref values from inputs, constants, variables, and steps.\n"
		"constraints may contain when (array of {left,op,right}) and because (string).\n"
		"skill cannot execute alone; prompt-only Intent omits chain; Native Intent uses executor and omits chain.\n"
		"chain.steps[].intent must be an existing Intent name. executor must be a full existing ID.\n"
		"Native executor IDs: builtin.read_file, builtin.list_dir, builtin.write_file, builtin.search_text, "
		"builtin.output, builtin.js, builtin.terminal.\n"
		"A builtin `js` Intent is available for direct isolated JavaScript execution. "
		"To make a reusable JS Intent, author a Native Intent with executor \"builtin.js\" and a script parameter; "
		"put the reusable script in the parameter default, then invoke it with empty arguments.\n"
		"builtin.js and builtin.terminal require full-access permission (ExecutorContext.allowShell).");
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
		"Give every tool call a unique metadata.stepId. Use $ref steps.<stepId> to reference an earlier step result.\n"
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
				+ catalogBlock(context.intentCatalog);
		}
		if (context.generationMode == QLatin1String(kAgentDependent))
			return authoringPrompt() + skill + catalogBlock(context.intentCatalog);
		return base + QStringLiteral("\n\nThis is a rule-dependent generation turn. The result will be captured as a chain.\n")
			+ generationRulePrompt(context.rules)
			+ skill
			+ agentCallRules()
			+ catalogBlock(context.intentCatalog);
	case PromptContract::Phase::Chat:
	default:
		// Chat 也能通过统一 intent 工具做 authoring，工作流 skill 不能丢。
		return base + skill + agentCallRules() + catalogBlock(context.intentCatalog);
	}
}
} // namespace UlinCore
