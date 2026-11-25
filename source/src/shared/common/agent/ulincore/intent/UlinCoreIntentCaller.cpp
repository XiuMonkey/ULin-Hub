#include "common/agent/ulincore/intent/UlinCoreIntentCaller.h"

#include "common/agent/ulincore/intent/UlinCoreBinding.h"

#include <QSet>
#include <QStringList>

#include <utility>

namespace UlinCore
{
namespace
{
thread_local int g_executorDepth = 0;
constexpr int kMaxExecutorDepth = 32;
}

UlinCoreIntentCaller::UlinCoreIntentCaller(Intent intent, UlinCoreNativeRegistry* executors, IntentResolver resolver)
	: m_intent(std::move(intent))
	, m_executors(executors)
	, m_resolve(std::move(resolver))
{
}

IntentResult UlinCoreIntentCaller::call(const QJsonObject& arguments, const ExecutorContext& context)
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
			? IntentResult::success(result.content, result.data)
			: IntentResult::failure(result.error);
	}

	if (m_intent.chain.steps.isEmpty())
		return IntentResult::failure(QStringLiteral("intent %1 has no executable form").arg(m_intent.name));

	UlinCoreScope scope;
	scope.inputs = bound;
	scope.constants = m_intent.chain.constants;

	QStringList unresolved;
	for (const IntentVariable& variable : m_intent.chain.variables) {
		if (variable.name.trimmed().isEmpty())
			continue;
		if (!bound.contains(variable.name)) {
			unresolved.append(variable.name);
			continue;
		}
		scope.variables.insert(variable.name, bound.value(variable.name));
	}
	if (!unresolved.isEmpty())
		return IntentResult::failure(QStringLiteral("unresolved variable(s): %1").arg(unresolved.join(QStringLiteral(", "))));

	QSet<QString> stepIds;
	IntentResult last;
	bool hasLast = false;
	++g_executorDepth;
	for (const IntentStep& step : m_intent.chain.steps) {
		if (step.id.trimmed().isEmpty() || stepIds.contains(step.id)) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("invalid or duplicate step id in intent %1: %2")
				.arg(m_intent.name, step.id));
		}
		stepIds.insert(step.id);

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

		const Intent target = m_resolve ? m_resolve(step.intent) : Intent();
		if (target.name.isEmpty()) {
			--g_executorDepth;
			return IntentResult::failure(QStringLiteral("unknown intent in chain %1: %2").arg(m_intent.name, step.intent));
		}

		UlinCoreIntentCaller nested(target, m_executors, m_resolve);
		const IntentResult result = nested.call(stepArguments, context);
		if (!result.ok) {
			--g_executorDepth;
			return IntentResult::failure(result.error.isEmpty()
				? QStringLiteral("step %1 failed: %2").arg(step.id, step.intent)
				: result.error);
		}

		scope.steps.insert(step.id, result.toJson());
		last = result;
		hasLast = true;
	}
	--g_executorDepth;

	if (!hasLast)
		return IntentResult::failure(QStringLiteral("intent %1 has no executable steps").arg(m_intent.name));
	return last;
}
} // namespace UlinCore
