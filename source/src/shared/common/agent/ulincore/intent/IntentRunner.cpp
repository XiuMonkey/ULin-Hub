#include "common/agent/ulincore/intent/IntentRunner.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"

#include <QSet>
#include <QStringList>

#include <utility>

namespace UlinCore
{
namespace
{
thread_local int g_executorDepth = 0;
constexpr int kMaxExecutorDepth = 32;

bool isReviewStep(const Intent& target, const ChainStep& step)
{
	for (const QJsonValue& tag : step.metadata.value(QStringLiteral("tags")).toArray()) {
		const QString name = tag.toString();
		if (name == QStringLiteral("asPrompt") || name == QStringLiteral("asSkill")
			|| name == QStringLiteral("withSkill")) {
			return true;
		}
	}
	return !target.hasNative() && !target.hasChain() && (target.hasPrompt() || target.hasSkill());
}

bool applyStepConstants(const ChainStep& step, UlinCoreScope* scope, QString* error)
{
	for (const QJsonValue& value : step.metadata.value(QStringLiteral("defConst")).toArray()) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defConst name is empty in step %1").arg(step.id);
			return false;
		}
		if (scope->constants.contains(name) || scope->variables.contains(name) || scope->inputs.contains(name)) {
			*error = QStringLiteral("defConst name already exists: %1").arg(name);
			return false;
		}
		if (!item.contains(QStringLiteral("value"))) {
			*error = QStringLiteral("defConst %1 has no value").arg(name);
			return false;
		}
		QJsonObject entry{ { QStringLiteral("value"), item.value(QStringLiteral("value")) } };
		if (item.value(QStringLiteral("description")).isString())
			entry.insert(QStringLiteral("description"), item.value(QStringLiteral("description")));
		scope->constants.insert(name, entry);
	}
	return true;
}

QJsonValue stepResultValue(const UlinCoreScope& scope, const QString& stepId, QString* error)
{
	QString localError;
	QJsonValue value = scope.resolve(QStringLiteral("steps.") + stepId + QStringLiteral(".data.text"), &localError);
	if (localError.isEmpty() && !value.isUndefined())
		return value;
	localError.clear();
	value = scope.resolve(QStringLiteral("steps.") + stepId + QStringLiteral(".content"), &localError);
	if (localError.isEmpty() && !value.isUndefined())
		return value;
	*error = localError.isEmpty() ? QStringLiteral("step result has no text/content: %1").arg(stepId) : localError;
	return QJsonValue(QJsonValue::Undefined);
}

bool applyStepVariables(const ChainStep& step, const QJsonObject& bound,
	const QJsonObject& prefilled, const UlinCoreIntentRunner::VariableFiller& filler,
	UlinCoreScope* scope, QJsonArray* fillRequests, QString* error)
{
	const QJsonArray variables = step.metadata.value(QStringLiteral("defVar")).toArray();
	for (const QJsonValue& value : variables) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defVar name is empty in step %1").arg(step.id);
			return false;
		}
		if (scope->constants.contains(name) || scope->variables.contains(name)) {
			*error = QStringLiteral("defVar name already exists: %1").arg(name);
			return false;
		}

		QJsonValue variableValue;
		QString resolveError;
		if (item.contains(QStringLiteral("value"))) {
			variableValue = item.value(QStringLiteral("value"));
		} else {
			const QJsonObject source = item.value(QStringLiteral("source")).toObject();
			const QString stepId = source.value(QStringLiteral("stepId")).toString();
			const bool currentStep = step.intent != QStringLiteral("null")
				&& (stepId.isEmpty() || stepId == step.id)
				&& scope->steps.contains(step.id);
			if (currentStep) {
				variableValue = stepResultValue(*scope, step.id, &resolveError);
				if (!resolveError.isEmpty()) {
					*error = QStringLiteral("unresolved variable %1: %2").arg(name, resolveError);
					return false;
				}
			} else if (!stepId.isEmpty() && scope->steps.contains(stepId)) {
				variableValue = stepResultValue(*scope, stepId, &resolveError);
				if (!resolveError.isEmpty()) {
					*error = QStringLiteral("unresolved variable %1: %2").arg(name, resolveError);
					return false;
				}
			} else if (prefilled.contains(name)) {
				variableValue = prefilled.value(name);
			} else if (bound.contains(name)) {
				variableValue = bound.value(name);
			} else if (source.value(QStringLiteral("kind")).toString() == QStringLiteral("reasoning")) {
				QJsonObject request{
					{ QStringLiteral("name"), name },
					{ QStringLiteral("type"), item.value(QStringLiteral("type")) },
					{ QStringLiteral("description"), item.value(QStringLiteral("description")) },
					{ QStringLiteral("step"), step.id }
				};
				if (filler) {
					QJsonObject context{
						{ QStringLiteral("inputs"), scope->inputs },
						{ QStringLiteral("constants"), scope->constants },
						{ QStringLiteral("variables"), scope->variables },
						{ QStringLiteral("steps"), scope->steps }
					};
					QJsonValue filled;
					QString fillError;
					if (!filler(request, context, &filled, &fillError)) {
						*error = fillError.isEmpty()
							? QStringLiteral("could not fill variable %1").arg(name)
							: fillError;
						return false;
					}
					variableValue = filled;
				} else {
					fillRequests->append(request);
					variableValue = QString();
				}
			} else {
				*error = stepId.isEmpty()
					? QStringLiteral("unresolved variable: %1; put source on the producing step or supply it").arg(name)
					: QStringLiteral("unresolved variable: %1; re-execute source step %2 to produce it")
						.arg(name, stepId);
				return false;
			}
		}
		scope->variables.insert(name, variableValue);
	}
	return true;
}

bool referencesStep(const QJsonValue& value, const QSet<QString>& stepIds)
{
	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		if (object.value(QStringLiteral("$ref")).toString().startsWith(QStringLiteral("steps."))) {
			const QString id = object.value(QStringLiteral("$ref")).toString().mid(6).split(QLatin1Char('.')).first();
			if (stepIds.contains(id))
				return true;
		}
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			if (referencesStep(it.value(), stepIds))
				return true;
		}
		return false;
	}
	if (value.isArray()) {
		for (const QJsonValue& item : value.toArray()) {
			if (referencesStep(item, stepIds))
				return true;
		}
	}
	return false;
}
}

UlinCoreIntentRunner::UlinCoreIntentRunner(Intent intent, UlinCoreNativeRegistry* executors, IntentResolver resolver,
	VariableFiller filler)
	: m_intent(std::move(intent))
	, m_executors(executors)
	, m_resolve(std::move(resolver))
	, m_fillVariable(std::move(filler))
{
}

IntentResult UlinCoreIntentRunner::call(const QJsonObject& arguments, const ExecutorContext& context)
{
	// 递归深度上限，防止 chain 自引用无限展开。
	if (g_executorDepth >= kMaxExecutorDepth)
		return IntentResult::failure(QStringLiteral("intent execution recursion limit reached"));
	if (!m_executors)
		return IntentResult::failure(QStringLiteral("intent executor has no executor registry"));

	QJsonObject bound;
	QString error;
	if (!bindParameters(m_intent, arguments, &bound, &error))
		return IntentResult::failure(error);

	if (m_intent.hasNative()) {
		const QString original = m_intent.executor;

		// 只有 executor 原文等于 Intent 名时才视为自执行；
		// builtin.xxx 是独立执行器命名空间。
		if (original == m_intent.name)
			return IntentResult::failure(QStringLiteral("intent %1 cannot execute itself").arg(m_intent.name));

		// 注册表只接受完整 executor ID（内置为 builtin.xxx）。
		const auto executor = m_executors->findShared(original);
		if (!executor)
			return IntentResult::failure(QStringLiteral("unknown executor in intent %1: %2").arg(m_intent.name, m_intent.executor));

		++g_executorDepth;
		const ExecuteResult result = executor->execute(bound, context);
		--g_executorDepth;
		return result.ok
			? IntentResult::success(result.content, result.data, result.kind)
			: IntentResult::failure(result.error);
	}

	if (m_intent.chain.steps.isEmpty())
		return IntentResult::failure(QStringLiteral("intent %1 has no executable form").arg(m_intent.name));

	UlinCoreScope scope;
	scope.inputs = bound;
	QJsonArray fillRequests;

	QSet<QString> reviewStepIds;
	for (const ChainStep& step : m_intent.chain.steps) {
		const Intent target = m_resolve ? m_resolve(step.intent) : Intent();
		if (!target.name.isEmpty() && (target.name == QStringLiteral("null") || isReviewStep(target, step)))
			reviewStepIds.insert(step.id);
	}

	QSet<QString> stepIds;
	IntentResult last;
	bool hasLast = false;
	++g_executorDepth;
	for (const ChainStep& step : m_intent.chain.steps) {
		if (step.id.trimmed().isEmpty() || stepIds.contains(step.id)) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("invalid or duplicate step id in intent %1: %2")
				.arg(m_intent.name, step.id));
		}
		stepIds.insert(step.id);

		const QString caller = step.metadata.value(QStringLiteral("caller")).toString();
		if (!caller.isEmpty() && caller != QStringLiteral("chain")) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("chain step %1 caller must be chain").arg(step.id));
		}

		const Intent target = m_resolve ? m_resolve(step.intent) : Intent();
		if (target.name.isEmpty()) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("unknown intent in chain %1: %2").arg(m_intent.name, step.intent));
		}

		const bool reviewStep = target.name == QStringLiteral("null") || isReviewStep(target, step);
		QString definitionError;
		if (!applyStepConstants(step, &scope, &definitionError)) {
			--g_executorDepth;
			return IntentResult::failure(definitionError);
		}
		if (reviewStep) {
			if (!applyStepVariables(step, bound, context.variables, m_fillVariable, &scope, &fillRequests, &definitionError)) {
				--g_executorDepth;
				return IntentResult::failure(definitionError);
			}
			continue;   // 复核步骤：不执行、不产生 steps.<id>；推理值走 variables。
		}

		IntentInvocation invocation;
		invocation.intentName = step.intent;
		invocation.args = step.arguments;
		invocation.caller = QStringLiteral("chain");
		invocation.hasCaller = true;
		for (const QJsonValue& tag : step.metadata.value(QStringLiteral("tags")).toArray()) {
			if (tag.isString())
				invocation.tags.append(tag.toString());
		}
		const ExecutionPlan plan = UlinCoreIntentPlanner(nullptr).planCall(invocation, target, CallSource::Chain);
		if (!plan.error.isEmpty()) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("step %1: %2").arg(step.id, plan.error));
		}

		if (referencesStep(step.arguments, reviewStepIds) || referencesStep(step.when, reviewStepIds)) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("step %1 references a skipped step").arg(step.id));
		}

		QString conditionError;
		if (!evaluateConditions(step.when, scope, &conditionError)) {
			--g_executorDepth;
			return IntentResult::failure(conditionError.isEmpty()
				? QStringLiteral("step %1 condition not met").arg(step.id)
				: QStringLiteral("step %1 condition error: %2").arg(step.id, conditionError));
		}

		const QJsonObject stepArguments = resolveArguments(step.arguments, scope, &error);
		if (!error.isEmpty()) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("step %1 argument error: %2").arg(step.id, error));
		}

		UlinCoreIntentRunner nested(target, m_executors, m_resolve, m_fillVariable);
		const IntentResult result = nested.call(stepArguments, context);
		if (!result.ok) {
			--g_executorDepth;
			return IntentResult::failure(result.error.isEmpty()
				? QStringLiteral("step %1 failed: %2").arg(step.id, step.intent)
				: result.error);
		}

		QJsonObject stepResult = result.toJson();
		stepResult.insert(QStringLiteral("content"), result.content);
		scope.steps.insert(step.id, stepResult);
		if (!applyStepVariables(step, bound, context.variables, m_fillVariable, &scope, &fillRequests, &definitionError)) {
			--g_executorDepth;
			return IntentResult::failure(definitionError);
		}
		last = result;
		hasLast = true;
	}
	--g_executorDepth;

	if (!hasLast)
		return IntentResult::failure(QStringLiteral("intent %1 has no executable steps").arg(m_intent.name));
	if (!fillRequests.isEmpty()) {
		last.data.insert(QStringLiteral("_fillRequests"), fillRequests);
		last.data.insert(QStringLiteral("_fillEvidence"), scope.steps);
		last.data.insert(QStringLiteral("_fillConstants"), scope.constants);
		last.data.insert(QStringLiteral("_fillVariables"), scope.variables);
	}
	return last;
}
} // namespace UlinCore
