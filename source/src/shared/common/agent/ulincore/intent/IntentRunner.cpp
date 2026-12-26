#include "common/agent/ulincore/intent/IntentRunner.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"

#include <QSet>
#include <QStringList>

#include <cmath>
#include <utility>

namespace UlinCore
{
namespace
{
thread_local int g_executorDepth = 0;
constexpr int kMaxExecutorDepth = 32;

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

QJsonValue stepResultValue(const UlinCoreScope& scope, const QString& stepId,
	const QString& sourcePath, QString* error)
{
	const QString path = sourcePath.trimmed();
	if (!path.isEmpty()) {
		const QString fullPath = path.startsWith(QStringLiteral("steps."))
			? path
			: QStringLiteral("steps.") + stepId + QLatin1Char('.') + path;
		QString localError;
		const QJsonValue value = scope.resolve(fullPath, &localError);
		if (localError.isEmpty() && !value.isUndefined())
			return value;
		*error = localError.isEmpty()
			? QStringLiteral("step result path not found: %1").arg(fullPath)
			: localError;
		return QJsonValue(QJsonValue::Undefined);
	}
	QString localError;
	// 默认值按结果的主值口径：JS/原生结果统一在 data.value；read_file 在
	// data.text；没有主值字段的工具才退回可读的 content。需要对象中的某个
	// 字段时必须写 source.path，不能把整份结果或状态文本当成字段值。
	QJsonValue value = scope.resolve(QStringLiteral("steps.") + stepId + QStringLiteral(".data.value"), &localError);
	if (localError.isEmpty() && !value.isUndefined())
		return value;
	localError.clear();
	value = scope.resolve(QStringLiteral("steps.") + stepId + QStringLiteral(".data.text"), &localError);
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
			const QString sourcePath = source.value(QStringLiteral("path")).toString();
			const bool currentStep = step.intent != QStringLiteral("null")
				&& (stepId.isEmpty() || stepId == step.id)
				&& scope->steps.contains(step.id);
			if (currentStep) {
				variableValue = stepResultValue(*scope, step.id, sourcePath, &resolveError);
				if (!resolveError.isEmpty()) {
					*error = QStringLiteral("unresolved variable %1: %2").arg(name, resolveError);
					return false;
				}
			} else if (!stepId.isEmpty() && scope->steps.contains(stepId)) {
				variableValue = stepResultValue(*scope, stepId, sourcePath, &resolveError);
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

IntentResult UlinCoreIntentRunner::fulfil(const QJsonObject& arguments, const ExecutorContext& context)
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

	// 平级链从入口分支 branches[0] 进入；onFalse 触发的跳转只前进到目标分支首步。
	if (m_intent.chain.branches.isEmpty() || m_intent.chain.branches.first().steps.isEmpty())
		return IntentResult::failure(QStringLiteral("intent %1 has no executable form").arg(m_intent.name));

	// 执行前再校验整张图与引用，防止调用方绕过 Planner 或运行期定义已被改写。
	{
		QString validationError;
		if (!validateIntentReferences(m_intent, &validationError))
			return IntentResult::failure(validationError);
	}

	UlinCoreScope scope;
	scope.inputs = bound;
	QJsonArray fillRequests;
	// defineOnly 定义步骤在重放时只登记到本次链调用的局部表，不保存、不执行；
	// 后续同名步骤优先使用这里的原始内联定义。
	QHash<QString, Intent> localDefinitions;

	// 生成期捕获的 intent 定义调用会把原始定义放在步骤 metadata.Intent 中。
	// 履行时以内联定义为准：同名已保存定义不能覆盖它。
	const auto resolveStepTarget = [this, &localDefinitions](const ChainStep& step, QString* error) -> Intent {
		QJsonValue inlineDefinition(QJsonValue::Undefined);
		for (auto it = step.metadata.constBegin(); it != step.metadata.constEnd(); ++it) {
			if (it.key().compare(QStringLiteral("Intent"), Qt::CaseInsensitive) == 0) {
				inlineDefinition = it.value();
				break;
			}
		}
		if (inlineDefinition.isUndefined()) {
			const auto local = localDefinitions.constFind(step.intent);
			if (local != localDefinitions.constEnd())
				return local.value();
			return m_resolve ? m_resolve(step.intent) : Intent();
		}
		if (!inlineDefinition.isObject()) {
			*error = QStringLiteral("step %1 metadata.Intent must be an object").arg(step.id);
			return {};
		}
		Intent target = Intent::fromJson(inlineDefinition.toObject());
		if (target.name.trimmed().isEmpty())
			target.name = step.intent;
		if (target.name != step.intent) {
			*error = QStringLiteral("step %1 metadata.Intent name %2 must equal its intent %3")
				.arg(step.id, target.name, step.intent);
			return {};
		}
		QString validationError;
		if (!validateIntentReferences(target, &validationError)) {
			*error = QStringLiteral("step %1 inline Intent %2: %3").arg(step.id, target.name, validationError);
			return {};
		}
		return target;
	};

	// 复核步骤不产生结果；跨全部分支收集，避免跳转后在目标分支引用到复核步骤。
	QSet<QString> reviewStepIds;
	for (const ChainBranch& branch : m_intent.chain.branches) {
		for (const ChainStep& step : branch.steps) {
			QString targetError;
			const Intent target = resolveStepTarget(step, &targetError);
			if (!targetError.isEmpty())
				return IntentResult::failure(targetError);
			if (!target.name.isEmpty() && isReviewStep(step.intent, step.metadata, &target))
				reviewStepIds.insert(step.id);
		}
	}

	QSet<QString> stepIds;
	QJsonArray jumpEvidence;
	IntentResult last;
	bool hasLast = false;
	int branchIndex = 0;
	int stepIndex = 0;
	int jumpCount = 0;
	QSet<int> visitedBranches;
	visitedBranches.insert(0);
	constexpr int kMaxChainJumps = 64;

	++g_executorDepth;
	while (branchIndex < m_intent.chain.branches.size()) {
		const QVector<ChainStep>& steps = m_intent.chain.branches.at(branchIndex).steps;
		bool jumped = false;
		for (; stepIndex < steps.size(); ++stepIndex) {
			const ChainStep& step = steps.at(stepIndex);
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

			QString targetError;
			const Intent target = resolveStepTarget(step, &targetError);
			if (!targetError.isEmpty()) {
				--g_executorDepth;
				return IntentResult::failure(targetError);
			}
			if (target.name.isEmpty()) {
				--g_executorDepth;
				return IntentResult::failure(QStringLiteral("unknown intent in chain %1: %2").arg(m_intent.name, step.intent));
			}

			const bool reviewStep = isReviewStep(step.intent, step.metadata, &target);
			// 条件为假跳转时只带进入本步前的作用域；本步 defConst/defVar/结果都不泄漏。
			const UlinCoreScope scopeBefore = scope;
			QString definitionError;
			if (!applyStepConstants(step, &scope, &definitionError)) {
				--g_executorDepth;
				return IntentResult::failure(definitionError);
			}

			ConstraintEvaluation constraintDetail;
			QString conditionError;
			const ConstraintStatus conditionStatus = evaluateConstraintsStatus(step.metadata, scope, &conditionError, &constraintDetail);
			if (conditionStatus == ConstraintStatus::Error) {
				--g_executorDepth;
				return IntentResult::failure(QStringLiteral("step %1: %2").arg(step.id, conditionError));
			}
			if (conditionStatus == ConstraintStatus::NotMet) {
				if (step.onFalse.isUndefined()) {
					--g_executorDepth;
					return IntentResult::failure(QStringLiteral("step %1: %2").arg(step.id, conditionError));
				}
				if (++jumpCount > kMaxChainJumps) {
					--g_executorDepth;
					return IntentResult::failure(QStringLiteral("intent %1 exceeded onFalse jump limit (%2)")
						.arg(m_intent.name).arg(kMaxChainJumps));
				}
				const double rawTarget = step.onFalse.toDouble();
				const bool targetValid = step.onFalse.isDouble() && std::isfinite(rawTarget)
					&& std::floor(rawTarget) == rawTarget && rawTarget >= 0
					&& rawTarget < m_intent.chain.branches.size();
				if (!targetValid) {
					--g_executorDepth;
					return IntentResult::failure(QStringLiteral("chain %1 step %2 has invalid onFalse target")
						.arg(branchIndex).arg(step.id));
				}
				const int targetBranch = static_cast<int>(rawTarget);
				if (visitedBranches.contains(targetBranch)) {
					--g_executorDepth;
					return IntentResult::failure(QStringLiteral("onFalse jump cycle detected: chain %1 step %2 -> chain %3")
						.arg(branchIndex).arg(step.id).arg(targetBranch));
				}
				QJsonObject record{
					{ QStringLiteral("fromChain"), branchIndex },
					{ QStringLiteral("fromStep"), step.id },
					{ QStringLiteral("toChain"), targetBranch },
					{ QStringLiteral("constraint"), constraintDetail.index }
				};
				if (!constraintDetail.because.isEmpty())
					record.insert(QStringLiteral("because"), constraintDetail.because);
				if (!constraintDetail.when.isEmpty())
					record.insert(QStringLiteral("when"), constraintDetail.when);
				if (!constraintDetail.message.isEmpty())
					record.insert(QStringLiteral("reason"), constraintDetail.message);
				jumpEvidence.append(record);

				// 恢复进入触发步前的作用域；不返回原链，从目标分支首步继续。
				scope = scopeBefore;
				branchIndex = targetBranch;
				stepIndex = 0;
				visitedBranches.insert(targetBranch);
				jumped = true;
				break;
			}

			bool inlineDefinition = false;
			for (auto it = step.metadata.constBegin(); it != step.metadata.constEnd(); ++it) {
				if (it.key().compare(QStringLiteral("Intent"), Qt::CaseInsensitive) == 0 && it.value().isObject()) {
					inlineDefinition = true;
					break;
				}
			}
			QStringList stepTags;
			for (const QJsonValue& tag : step.metadata.value(QStringLiteral("tags")).toArray()) {
				if (tag.isString())
					stepTags.append(tag.toString());
			}
			if (inlineDefinition && stepTags.contains(QStringLiteral("defineOnly"))) {
				// 原始定义调用是 save+defineOnly：重放只做本次链的局部登记，
				// 不执行 helper、不写 IntentStore/intents.json。
				localDefinitions.insert(step.intent, target);
				const IntentResult defined = IntentResult::success(
					QStringLiteral("intent %1 defined for this chain (not saved)").arg(target.name),
					QJsonObject{}, QStringLiteral("definition"));
				QJsonObject stepResult = defined.toJson();
				stepResult.insert(QStringLiteral("content"), defined.content);
				scope.steps.insert(step.id, stepResult);
				if (!applyStepVariables(step, bound, context.variables, m_fillVariable, &scope, &fillRequests, &definitionError)) {
					--g_executorDepth;
					return IntentResult::failure(definitionError);
				}
				last = defined;
				hasLast = true;
				continue;
			}

			if (reviewStep) {
				if (!applyStepVariables(step, bound, context.variables, m_fillVariable, &scope, &fillRequests, &definitionError)) {
					--g_executorDepth;
					return IntentResult::failure(definitionError);
				}
				continue;   // 复核步骤：不执行、不产生 steps.<id>；推理值走 variables。
			}

			IntentFulfilmentRequest fulfilment;
			fulfilment.intentName = step.intent;
			fulfilment.args = step.arguments;
			fulfilment.caller = QStringLiteral("chain");
			fulfilment.hasCaller = true;
			if (inlineDefinition) {
				fulfilment.hasDefinition = true;
				fulfilment.definition = target;
			}
			for (const QJsonValue& tag : step.metadata.value(QStringLiteral("tags")).toArray()) {
				if (!tag.isString())
					continue;
				// 重放只沿用内联定义并实际履行；原调用的 save 不再落盘。
				if (inlineDefinition && tag.toString() == QStringLiteral("save"))
					continue;
				fulfilment.tags.append(tag.toString());
			}
			const ExecutionPlan plan = UlinCoreIntentPlanner(nullptr).planFulfilment(fulfilment, target, FulfilmentSource::Chain);
			if (!plan.error.isEmpty()) {
				--g_executorDepth;
				return IntentResult::failure(QStringLiteral("step %1: %2").arg(step.id, plan.error));
			}

			if (referencesStep(step.arguments, reviewStepIds)) {
				--g_executorDepth;
				return IntentResult::failure(QStringLiteral("step %1 references a skipped step").arg(step.id));
			}

			const QJsonObject stepArguments = resolveArguments(step.arguments, scope, &error);
			if (!error.isEmpty()) {
				--g_executorDepth;
				return IntentResult::failure(QStringLiteral("step %1 argument error: %2").arg(step.id, error));
			}

			const auto localResolve = [this, &localDefinitions](const QString& name) -> Intent {
				const auto local = localDefinitions.constFind(name);
				if (local != localDefinitions.constEnd())
					return local.value();
				return m_resolve ? m_resolve(name) : Intent();
			};
			UlinCoreIntentRunner nested(target, m_executors, localResolve, m_fillVariable);
			const IntentResult result = nested.fulfil(stepArguments, context);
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
		if (jumped)
			continue;
		break;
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
	if (!jumpEvidence.isEmpty())
		last.data.insert(QStringLiteral("_onFalseEvidence"), jumpEvidence);
	return last;

}
} // namespace UlinCore
