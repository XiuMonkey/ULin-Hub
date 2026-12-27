#include "common/agent/ulincore/intent/resolve/Binding.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QHash>
#include <QPair>
#include <QQueue>
#include <QSet>
#include <QStringList>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <functional>

namespace UlinCore
{
namespace
{
void setError(QString* error, const QString& text)
{
	if (error)
		*error = text;
}

bool isRefObject(const QJsonValue& value)
{
	if (!value.isObject())
		return false;
	const QJsonObject object = value.toObject();
	return object.size() == 1 && object.contains(QStringLiteral("$ref"))
		&& object.value(QStringLiteral("$ref")).isString();
}

QString compactJson(const QJsonValue& value)
{
	if (value.isString())
		return value.toString();
	if (value.isBool())
		return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
	if (value.isDouble())
		return QString::number(value.toDouble());
	if (value.isNull() || value.isUndefined())
		return QString();
	if (value.isObject())
		return QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
	if (value.isArray())
		return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
	return QString();
}

// 结构升级过渡期：先按分支顺序线性检查全部步骤，后续改为按真实跳转路径校验。
QVector<ChainStep> flattenedSteps(const IntentChain& chain)
{
	QVector<ChainStep> result;
	for (const ChainBranch& branch : chain.branches)
		result += branch.steps;
	return result;
}
} // namespace

QJsonValue UlinCoreScope::resolve(const QString& path, QString* error) const
{
	const QStringList parts = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
	if (parts.isEmpty()) {
		setError(error, QStringLiteral("empty $ref path"));
		return QJsonValue(QJsonValue::Undefined);
	}
	const bool constantsRoot = parts.first() == QStringLiteral("constants");
	QJsonValue current;
	if (parts.first() == QStringLiteral("inputs"))
		current = inputs;
	else if (constantsRoot)
		current = constants;
	else if (parts.first() == QStringLiteral("variables"))
		current = variables;
	else if (parts.first() == QStringLiteral("steps"))
		current = steps;
	else {
		setError(error, QStringLiteral("unknown $ref namespace: %1").arg(parts.first()));
		return QJsonValue(QJsonValue::Undefined);
	}

	for (int i = 1; i < parts.size(); ++i) {
		const QString& part = parts.at(i);
		if (current.isObject()) {
			const QJsonObject object = current.toObject();
			if (!object.contains(part)) {
				const QString parentPath = parts.mid(0, i).join(QLatin1Char('.'));
				const QString available = object.keys().isEmpty()
					? QStringLiteral("(none)") : object.keys().join(QStringLiteral(", "));
				if (parts.first() == QStringLiteral("variables") && i == 1)
					setError(error, QStringLiteral("variable not defined: %1; add defVar on its producing step before use").arg(path));
				else if (parts.first() == QStringLiteral("constants") && i == 1)
					setError(error, QStringLiteral("constant not defined: %1; add defConst before use").arg(path));
				else if (parts.first() == QStringLiteral("steps") && i == 1)
					setError(error, QStringLiteral("step result not found: %1; use an earlier stepId").arg(path));
				else
					setError(error, QStringLiteral("path not found: %1; missing field '%2' under %3; available fields: %4")
						.arg(path, part, parentPath, available));
				return QJsonValue(QJsonValue::Undefined);
			}
			current = object.value(part);
			continue;
		}
		if (current.isArray()) {
			bool ok = false;
			const int index = part.toInt(&ok);
			const QJsonArray array = current.toArray();
			if (!ok || index < 0 || index >= array.size()) {
				setError(error, QStringLiteral("$ref array index invalid: %1").arg(path));
				return QJsonValue(QJsonValue::Undefined);
			}
			current = array.at(index);
			continue;
		}
		setError(error, QStringLiteral("$ref cannot descend into scalar: %1").arg(path));
		return QJsonValue(QJsonValue::Undefined);
	}

	// 常量值内联为 { value, description? }；$ref constants.x 直接取 value。
	if (constantsRoot && current.isObject()) {
		const QJsonObject object = current.toObject();
		if (object.contains(QStringLiteral("value")))
			return object.value(QStringLiteral("value"));
	}
	return current;
}

QJsonValue resolveValue(const QJsonValue& value, const UlinCoreScope& scope, QString* error)
{
	if (isRefObject(value)) {
		const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
		const QJsonValue resolved = scope.resolve(path, error);
		if (error && !error->isEmpty())
			return QJsonValue(QJsonValue::Undefined);
		return resolved;
	}

	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		QJsonObject resolved;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const QJsonValue child = resolveValue(it.value(), scope, error);
			if (error && !error->isEmpty())
				return QJsonValue(QJsonValue::Undefined);
			resolved.insert(it.key(), child);
		}
		return resolved;
	}

	if (value.isArray()) {
		QJsonArray resolved;
		for (const QJsonValue& item : value.toArray()) {
			const QJsonValue child = resolveValue(item, scope, error);
			if (error && !error->isEmpty())
				return QJsonValue(QJsonValue::Undefined);
			resolved.append(child);
		}
		return resolved;
	}

	return value;
}

QJsonObject resolveArguments(const QJsonObject& arguments, const UlinCoreScope& scope, QString* error)
{
	QJsonObject resolved;
	for (auto it = arguments.constBegin(); it != arguments.constEnd(); ++it) {
		const QJsonValue value = resolveValue(it.value(), scope, error);
		if (error && !error->isEmpty())
			return QJsonObject();
		resolved.insert(it.key(), value);
	}
	return resolved;
}

QString renderTemplate(const QJsonValue& value, const UlinCoreScope& scope, QString* error)
{
	if (value.isUndefined() || value.isNull())
		return QString();
	if (value.isString())
		return value.toString();

	if (isRefObject(value)) {
		const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
		const QJsonValue resolved = scope.resolve(path, error);
		if (error && !error->isEmpty())
			return QString();
		return compactJson(resolved);
	}

	if (value.isArray()) {
		QString text;
		for (const QJsonValue& part : value.toArray()) {
			if (part.isString()) {
				text += part.toString();
				continue;
			}
			if (isRefObject(part)) {
				const QString path = part.toObject().value(QStringLiteral("$ref")).toString();
				const QJsonValue resolved = scope.resolve(path, error);
				if (error && !error->isEmpty())
					return QString();
				text += compactJson(resolved);
				continue;
			}
			setError(error, QStringLiteral("template array elements must be string or $ref"));
			return QString();
		}
		return text;
	}

	return compactJson(value);
}

bool validateConstraintArguments(const Intent& target, const QJsonObject& arguments, QString* error)
{
	// 已声明的同名业务参数照常传递。拼错层级的约束不能作为多余参数被忽略。
	for (const auto& key : { QStringLiteral("constraints"), QStringLiteral("when"), QStringLiteral("because") }) {
		if (!arguments.contains(key))
			continue;
		if (std::none_of(target.parameters.cbegin(), target.parameters.cend(),
			[&key](const IntentParameter& p) { return p.name == key; })) {
			setError(error, QStringLiteral("unexpected argument %1; use __ulincore_meta.constraints on tools or metadata.constraints on steps").arg(key));
			return false;
		}
	}
	return true;
}

bool validateConstraints(const QJsonObject& metadata, QString* error)
{
	if (metadata.contains(QStringLiteral("when")) || metadata.contains(QStringLiteral("because"))) {
		setError(error, QStringLiteral("put when and because inside metadata.constraints[]"));
		return false;
	}
	const QJsonValue raw = metadata.value(QStringLiteral("constraints"));
	if (raw.isUndefined())
		return true;
	if (!raw.isArray()) {
		setError(error, raw.toObject().contains(QStringLiteral("step.constraints"))
			? QStringLiteral("invalid or conflicting legacy step.constraints and metadata.constraints")
			: QStringLiteral("metadata.constraints must be an array"));
		return false;
	}
	const QJsonArray items = raw.toArray();
	for (qsizetype i = 0; i < items.size(); ++i) {
		const auto fail = [error, i](const QString& reason) {
			setError(error, QStringLiteral("constraints[%1]: %2").arg(i).arg(reason));
			return false;
		};
		const auto item = items.at(i).toObject();
		const auto because = item.value(QStringLiteral("because"));
		if (!because.isUndefined() && !because.isString())
			return fail(QStringLiteral("because must be a string"));
		const auto when = item.value(QStringLiteral("when")).toObject();
		if (item.size() != (because.isUndefined() ? 1 : 2) || when.size() != 3
			|| !when.contains(QStringLiteral("left")) || !when.contains(QStringLiteral("right"))
			|| !when.value(QStringLiteral("op")).isString())
			return fail(QStringLiteral("expected {when:{left,op,right},because?:string}"));
		const auto op = when.value(QStringLiteral("op"));
		if (!kConstraintOperators.contains(op))
			return fail(QStringLiteral("unknown when operator: %1").arg(op.toString()));
		for (const auto& key : { QStringLiteral("left"), QStringLiteral("right") }) {
			const auto operand = when.value(key);
			if (operand.toObject().contains(QStringLiteral("$ref"))) {
				const auto path = operand.toObject().value(QStringLiteral("$ref")).toString().split(QLatin1Char('.'));
				if (!isRefObject(operand) || path.size() < 2 || path.contains(QString()))
					return fail(QStringLiteral("invalid $ref in when.%1").arg(key));
			}
		}
	}
	return true;
}

static bool compareValues(const QJsonValue& left, const QString& op, const QJsonValue& right, QString* error)
{
	bool result = false;
	if (op == QStringLiteral("==")) {
		result = left == right;
	} else if (op == QStringLiteral("!=")) {
		result = !(left == right);
	} else if (op == QStringLiteral("contains")) {
		if (left.isString() && right.isString())
			result = left.toString().contains(right.toString());
		else if (left.isArray())
			result = left.toArray().contains(right);
		else {
			setError(error, QStringLiteral("contains requires two strings or an array on the left"));
			return false;
		}
	} else if (op == QStringLiteral(">") || op == QStringLiteral("<")
		|| op == QStringLiteral(">=") || op == QStringLiteral("<=")) {
		if (!left.isDouble() || !right.isDouble()) {
			setError(error, QStringLiteral("%1 requires numbers").arg(op));
			return false;
		}
		const double a = left.toDouble();
		const double b = right.toDouble();
		if (op == QStringLiteral(">"))
			result = a > b;
		else if (op == QStringLiteral("<"))
			result = a < b;
		else if (op == QStringLiteral(">="))
			result = a >= b;
		else
			result = a <= b;
	} else {
		setError(error, QStringLiteral("unknown when operator: %1").arg(op));
		return false;
	}
	return result;
}

ConstraintStatus evaluateConstraintsStatus(const QJsonObject& metadata, const UlinCoreScope& scope,
	QString* error, ConstraintEvaluation* detail)
{
	if (error)
		error->clear();
	if (detail)
		*detail = ConstraintEvaluation();
	// 先检查整组结构，避免首个假值掩盖后面的语法错误。
	if (!validateConstraints(metadata, error))
		return ConstraintStatus::Error;
	const auto items = metadata.value(QStringLiteral("constraints")).toArray();
	bool notMet = false;
	ConstraintEvaluation firstFailure;
	for (qsizetype i = 0; i < items.size(); ++i) {
		const auto item = items.at(i).toObject();
		QString problem;
		const auto when = resolveValue(item.value(QStringLiteral("when")), scope, &problem).toObject();
		if (problem.isEmpty() && compareValues(when.value(QStringLiteral("left")),
			when.value(QStringLiteral("op")).toString(), when.value(QStringLiteral("right")), &problem))
			continue;
		if (!problem.isEmpty()) {
			setError(error, QStringLiteral("constraints[%1]: %2").arg(i).arg(problem));
			if (detail) {
				detail->index = static_cast<int>(i);
				detail->message = problem;
			}
			return ConstraintStatus::Error;
		}
		if (notMet)
			continue;   // 已记录首个假值；继续走完，确保后面的引用/类型错误仍被报告。
		notMet = true;
		firstFailure.index = static_cast<int>(i);
		firstFailure.when = when;
		firstFailure.because = item.value(QStringLiteral("because")).toString().trimmed();
		// 记录证据（已解析的左右值）和对应 because，供错误与 onFalse 跳转记录使用。
		firstFailure.message = QStringLiteral("condition not met: %1 %2 %3")
			.arg(compactJson(when.value(QStringLiteral("left"))),
				when.value(QStringLiteral("op")).toString(),
				compactJson(when.value(QStringLiteral("right"))));
		if (!firstFailure.because.isEmpty())
			firstFailure.message += QStringLiteral(": ") + firstFailure.because;
	}
	if (!notMet)
		return ConstraintStatus::Satisfied;
	setError(error, QStringLiteral("constraints[%1]: %2").arg(firstFailure.index).arg(firstFailure.message));
	if (detail)
		*detail = firstFailure;
	return ConstraintStatus::NotMet;
}

bool evaluateConstraints(const QJsonObject& metadata, const UlinCoreScope& scope, QString* error)
{
	const ConstraintStatus status = evaluateConstraintsStatus(metadata, scope, error);
	return status == ConstraintStatus::Satisfied;
}

namespace
{
// 一条执行路径上的可读符号与占用符号。汇合时：可读性按命名空间取交集，
// 重名检查按命名空间取并集（一条路径上声明过，另一条路径再声明就冲突）。
struct RefEnvironment
{
	QSet<QString> constants;
	QSet<QString> variables;
	QSet<QString> steps;        // 真正产生结果的步骤（复核步骤不在此）
	QSet<QString> skipped;      // 复核步骤；引用它要单独报 "skipped"
	QSet<QString> occupiedConstants;
	QSet<QString> occupiedVariables;
	QString route;              // 一条到达当前作用域的路径，用于错误定位
	QHash<QString, QString> missingVia;   // "constants.x" -> 缺少 x 的路径
	QHash<QString, QString> occupiedVia;  // "variables.x" -> 声明 x 的路径
};

RefEnvironment mergeRefEnvironments(const QVector<RefEnvironment>& envs)
{
	if (envs.isEmpty())
		return RefEnvironment();
	if (envs.size() == 1)
		return envs.first();

	RefEnvironment out;
	out.route = envs.first().route;
	out.missingVia = envs.first().missingVia;
	out.occupiedVia = envs.first().occupiedVia;

	auto mergeSet = [&](auto readable, auto occupied, const QString& ns) {
		QSet<QString> readableSet = envs.first().*readable;
		QSet<QString> occupiedSet = envs.first().*occupied;
		for (int i = 1; i < envs.size(); ++i) {
			readableSet &= envs.at(i).*readable;
			occupiedSet |= envs.at(i).*occupied;
		}
		out.*readable = readableSet;
		out.*occupied = occupiedSet;
		for (const QString& name : occupiedSet) {
			const QString key = ns + QLatin1Char('.') + name;
			if (!out.occupiedVia.contains(key)) {
				for (const RefEnvironment& env : envs) {
					if ((env.*occupied).contains(name)) {
						out.occupiedVia.insert(key, env.occupiedVia.value(key, env.route));
						break;
					}
				}
			}
			if (!readableSet.contains(name)) {
				for (const RefEnvironment& env : envs) {
					if (!(env.*readable).contains(name)) {
						out.missingVia.insert(key, env.route);
						break;
					}
				}
				// 重名错误需要报“经哪条路径到达时已重名”，而不是该名字最早声明的位置。
				for (const RefEnvironment& env : envs) {
					if ((env.*occupied).contains(name)) {
						out.occupiedVia.insert(key, env.route);
						break;
					}
				}
			}
		}
	};
	mergeSet(&RefEnvironment::constants, &RefEnvironment::occupiedConstants, QStringLiteral("constants"));
	mergeSet(&RefEnvironment::variables, &RefEnvironment::occupiedVariables, QStringLiteral("variables"));

	QSet<QString> stepsIntersection = envs.first().steps;
	QSet<QString> stepsUnion = envs.first().steps;
	QSet<QString> skippedUnion = envs.first().skipped;
	for (int i = 1; i < envs.size(); ++i) {
		stepsIntersection &= envs.at(i).steps;
		stepsUnion |= envs.at(i).steps;
		skippedUnion |= envs.at(i).skipped;
	}
	out.steps = stepsIntersection;
	out.skipped = skippedUnion;
	for (const QString& name : stepsUnion) {
		if (stepsIntersection.contains(name))
			continue;
		for (const RefEnvironment& env : envs) {
			if (!env.steps.contains(name)) {
				out.missingVia.insert(QStringLiteral("steps.") + name, env.route);
				break;
			}
		}
	}
	return out;
}

QString pathSuffix(const QString& hint)
{
	return hint.isEmpty() ? QString() : QStringLiteral(" (via %1)").arg(hint);
}

QString declareHint(const RefEnvironment& env, const QString& name)
{
	QString hint;
	if (env.occupiedConstants.contains(name))
		hint = env.occupiedVia.value(QStringLiteral("constants.") + name);
	if (hint.isEmpty() && env.occupiedVariables.contains(name))
		hint = env.occupiedVia.value(QStringLiteral("variables.") + name);
	return hint.isEmpty() ? QString() : QStringLiteral(" (via %1)").arg(hint);
}
} // namespace

bool validateIntentGraph(const Intent& intent, QString* error)
{
	const IntentChain& chain = intent.chain;
	if (!chain.shapeError.isEmpty()) {
		setError(error, QStringLiteral("chain: %1").arg(chain.shapeError));
		return false;
	}
	const int branchCount = chain.branches.size();
	if (branchCount == 0)
		return true;

	for (int b = 0; b < branchCount; ++b) {
		if (chain.branches.at(b).steps.isEmpty()) {
			setError(error, b == 0
				? QStringLiteral("chain 0 is empty (entry)")
				: QStringLiteral("chain %1 is empty").arg(b));
			return false;
		}
	}

	QVector<QSet<int>> edges(branchCount);
	for (int b = 0; b < branchCount; ++b) {
		const QVector<ChainStep>& steps = chain.branches.at(b).steps;
		for (const ChainStep& step : steps) {
			if (step.onFalse.isUndefined())
				continue;
			const QString where = QStringLiteral("chain %1 step %2 field onFalse").arg(b).arg(step.id);
			if (!step.onFalse.isDouble() || !std::isfinite(step.onFalse.toDouble())
				|| std::floor(step.onFalse.toDouble()) != step.onFalse.toDouble()) {
				setError(error, where + QStringLiteral(": must be an integer branch index"));
				return false;
			}
			const double rawTarget = step.onFalse.toDouble();
			if (rawTarget < 0 || rawTarget >= branchCount) {
				setError(error, QStringLiteral("%1: branch index %2 out of range (0..%3)")
					.arg(where).arg(rawTarget).arg(branchCount - 1));
				return false;
			}
			QString constraintError;
			if (!validateConstraints(step.metadata, &constraintError)) {
				setError(error, QStringLiteral("chain %1 step %2: %3").arg(b).arg(step.id, constraintError));
				return false;
			}
			const QJsonValue constraints = step.metadata.value(QStringLiteral("constraints"));
			if (!constraints.isArray() || constraints.toArray().isEmpty()) {
				setError(error, where + QStringLiteral(": only conditional steps with non-empty metadata.constraints may jump"));
				return false;
			}
			edges[b].insert(static_cast<int>(rawTarget));
		}
	}
	for (int b = 0; b < branchCount; ++b) {
		for (const ChainStep& step : chain.branches.at(b).steps) {
			if (step.metadata.contains(QStringLiteral("onFalse"))) {
				setError(error, QStringLiteral("chain %1 step %2: onFalse must be a top-level step field, not inside metadata").arg(b).arg(step.id));
				return false;
			}
		}
	}

	// 从入口出发按真实 onFalse 关系遍历：既检查不可达分支，也在遇到回边时报告环。
	QVector<int> color(branchCount, 0);   // 0 未访问，1 在当前栈，2 已完成
	QVector<int> stack;
	QStringList cyclePath;
	std::function<bool(int)> dfs = [&](int b) -> bool {
		color[b] = 1;
		stack.append(b);
		for (int target : edges.at(b)) {
			if (color.at(target) == 0) {
				if (!dfs(target))
					return false;
			} else if (color.at(target) == 1) {
				const int start = stack.indexOf(target);
				for (int k = start; k < stack.size(); ++k)
					cyclePath.append(QStringLiteral("chain %1").arg(stack.at(k)));
				cyclePath.append(QStringLiteral("chain %1").arg(target));
				return false;
			}
		}
		stack.removeLast();
		color[b] = 2;
		return true;
	};
	if (!dfs(0)) {
		setError(error, QStringLiteral("onFalse cycle: %1").arg(cyclePath.join(QStringLiteral(" -> "))));
		return false;
	}
	for (int b = 0; b < branchCount; ++b) {
		if (color.at(b) == 0) {
			setError(error, QStringLiteral("chain %1 is unreachable: no onFalse target from chain 0 reaches it").arg(b));
			return false;
		}
	}
	return true;
}

bool validateIntentReferences(const Intent& intent, QString* error)
{
	if (!validateIntentGraph(intent, error))
		return false;

	QSet<QString> inputs;
	for (const IntentParameter& parameter : intent.parameters)
		inputs.insert(parameter.name);

	// 校验一棵 JSON 引用树，并把字段路径与失败路径带进错误。
	std::function<bool(const QJsonValue&, const QString&, const RefEnvironment&, QString*)> walk =
		[&](const QJsonValue& value, const QString& fieldPath, const RefEnvironment& env,
			QString* outError) -> bool {
		if (isRefObject(value)) {
			const QString path = value.toObject().value(QStringLiteral("$ref")).toString();
			const QStringList parts = path.split(QLatin1Char('.'), Qt::SkipEmptyParts);
			const auto fail = [&](const QString& problem, const QString& hintKey = QString()) {
				QString text = fieldPath.isEmpty() ? problem
					: QStringLiteral("field %1: %2").arg(fieldPath, problem);
				if (!hintKey.isEmpty())
					text += pathSuffix(env.missingVia.value(hintKey, env.route));
				setError(outError, text);
				return false;
			};
			if (parts.size() < 2)
				return fail(QStringLiteral("invalid $ref path: %1").arg(path));
			const QString& ns = parts.first();
			const QString& name = parts.at(1);
			if (ns == QStringLiteral("inputs")) {
				if (!inputs.contains(name))
					return fail(QStringLiteral("unknown input in $ref: %1").arg(path));
			} else if (ns == QStringLiteral("constants")) {
				if (!env.constants.contains(name)) {
					return fail(QStringLiteral("constant not defined: %1; add defConst before use").arg(path),
						QStringLiteral("constants.") + name);
				}
			} else if (ns == QStringLiteral("variables")) {
				if (!env.variables.contains(name)) {
					return fail(QStringLiteral("variable not defined: %1; add defVar on its producing step before use").arg(path),
						QStringLiteral("variables.") + name);
				}
			} else if (ns == QStringLiteral("steps")) {
				if (env.skipped.contains(name)) {
					return fail(QStringLiteral("reference to skipped step in $ref: %1").arg(path),
						QStringLiteral("steps.") + name);
				}
				if (!env.steps.contains(name)) {
					return fail(QStringLiteral("step not found or not prior: %1; check stepId").arg(path),
						QStringLiteral("steps.") + name);
				}
			} else {
				return fail(QStringLiteral("unknown $ref namespace: %1").arg(ns));
			}
			return true;
		}
		if (value.isObject()) {
			const QJsonObject object = value.toObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
				const QString child = fieldPath.isEmpty() ? it.key() : fieldPath + QLatin1Char('.') + it.key();
				if (!walk(it.value(), child, env, outError))
					return false;
			}
			return true;
		}
		if (value.isArray()) {
			const QJsonArray array = value.toArray();
			for (int i = 0; i < array.size(); ++i) {
				const QString child = QStringLiteral("%1[%2]").arg(fieldPath).arg(i);
				if (!walk(array.at(i), child, env, outError))
					return false;
			}
			return true;
		}
		return true;
	};

	RefEnvironment promptEnv;
	QString localError;
	if (!walk(intent.prompt, QStringLiteral("prompt"), promptEnv, &localError)
		|| !walk(intent.skill, QStringLiteral("skill"), promptEnv, &localError)) {
		setError(error, localError);
		return false;
	}
	if (intent.chain.branches.isEmpty())
		return true;

	// 显式步骤 ID 全局唯一：先扫一遍，之后按 DAG 拓扑顺序校验跳转与作用域。
	QSet<QString> stepIds;
	for (int b = 0; b < intent.chain.branches.size(); ++b) {
		for (const ChainStep& step : intent.chain.branches.at(b).steps) {
			const QString where = QStringLiteral("chain %1 step %2").arg(b).arg(step.id);
			if (step.id.trimmed().isEmpty()) {
				setError(error, QStringLiteral("%1: chain step id is empty").arg(where));
				return false;
			}
			if (stepIds.contains(step.id)) {
				setError(error, QStringLiteral("%1: duplicate chain step id: %2").arg(where, step.id));
				return false;
			}
			stepIds.insert(step.id);
		}
	}

	const int branchCount = intent.chain.branches.size();
	QVector<int> indegree(branchCount, 0);
	for (int b = 0; b < branchCount; ++b) {
		for (const ChainStep& step : intent.chain.branches.at(b).steps) {
			if (!step.onFalse.isUndefined())
				++indegree[step.onFalse.toInt()];
		}
	}
	QVector<QVector<RefEnvironment>> incoming(branchCount);
	RefEnvironment base;
	incoming[0].append(base);
	QQueue<int> ready;
	for (int b = 0; b < branchCount; ++b) {
		if (indegree.at(b) == 0)
			ready.enqueue(b);
	}

	int processed = 0;
	while (!ready.isEmpty()) {
		const int b = ready.dequeue();
		if (incoming.at(b).isEmpty()) {
			setError(error, QStringLiteral("chain %1 is unreachable: no onFalse target from chain 0 reaches it").arg(b));
			return false;
		}
		RefEnvironment env = mergeRefEnvironments(incoming.at(b));
		QVector<QPair<int, RefEnvironment>> outgoing;
		++processed;

		for (const ChainStep& step : intent.chain.branches.at(b).steps) {
			const QString stepLabel = QStringLiteral("chain %1 step %2").arg(b).arg(step.id);
			const RefEnvironment preEnv = env;
			const QString stepPath = preEnv.route.isEmpty() ? stepLabel
				: (preEnv.route + QStringLiteral(" -> ") + stepLabel);

			if (inputs.contains(step.id) || env.occupiedConstants.contains(step.id)
				|| env.occupiedVariables.contains(step.id)) {
				const QString poolHint = env.occupiedConstants.contains(step.id)
					? env.occupiedVia.value(QStringLiteral("constants.") + step.id)
					: (env.occupiedVariables.contains(step.id)
						? env.occupiedVia.value(QStringLiteral("variables.") + step.id) : QString());
				setError(error, QStringLiteral("%1: step id collides with pool name: %2%3")
					.arg(stepLabel, step.id, poolHint.isEmpty() ? QString()
						: QStringLiteral(" (declared at %1)").arg(poolHint)));
				return false;
			}

			// defConst 在本步条件与参数中可见；失败跳转时不能带走。
			for (const QJsonValue& value : step.metadata.value(QStringLiteral("defConst")).toArray()) {
				const QJsonObject item = value.toObject();
				const QString name = item.value(QStringLiteral("name")).toString().trimmed();
				if (name.isEmpty()) {
					setError(error, QStringLiteral("%1: defConst name is empty").arg(stepLabel));
					return false;
				}
				if (inputs.contains(name) || env.occupiedConstants.contains(name)
					|| env.occupiedVariables.contains(name)) {
					setError(error, QStringLiteral("%1: defConst name already exists: %2%3")
						.arg(stepLabel, name, declareHint(env, name)));
					return false;
				}
				if (!item.contains(QStringLiteral("value"))) {
					setError(error, QStringLiteral("%1: defConst %2 has no value").arg(stepLabel, name));
					return false;
				}
				env.occupiedConstants.insert(name);
				env.constants.insert(name);
				env.occupiedVia.insert(QStringLiteral("constants.") + name, stepPath);
			}

			QString constraintError;
			if (!validateConstraints(step.metadata, &constraintError)) {
				setError(error, QStringLiteral("%1: %2").arg(stepLabel, constraintError));
				return false;
			}
			QString refError;
			if (!walk(step.metadata.value(QStringLiteral("constraints")),
				QStringLiteral("metadata.constraints"), env, &refError)
				|| !walk(step.arguments, QStringLiteral("arguments"), env, &refError)) {
				setError(error, QStringLiteral("%1: %2").arg(stepLabel, refError));
				return false;
			}

			// defVar 的声明与 source/description 引用默认按进入本步时可见的步骤/常量/变量校验；
			// 当前非 review 步骤的结果会在成功后先进入 steps.*，因此允许 source 和
			// description.needs 引用当前步骤自身。声明成功后变量才进入成功路径的作用域。
			for (const QJsonValue& value : step.metadata.value(QStringLiteral("defVar")).toArray()) {
				const QJsonObject item = value.toObject();
				const QString name = item.value(QStringLiteral("name")).toString().trimmed();
				if (name.isEmpty()) {
					setError(error, QStringLiteral("%1: defVar name is empty").arg(stepLabel));
					return false;
				}
				if (inputs.contains(name) || env.occupiedConstants.contains(name)
					|| env.occupiedVariables.contains(name)) {
					setError(error, QStringLiteral("%1: defVar name already exists: %2%3")
						.arg(stepLabel, name, declareHint(env, name)));
					return false;
				}
				const QJsonObject source = item.value(QStringLiteral("source")).toObject();
				const QString sourceKind = source.value(QStringLiteral("kind")).toString();
				const QString sourceStep = source.value(QStringLiteral("stepId")).toString();
				const QJsonValue sourcePath = source.value(QStringLiteral("path"));
				if (!sourceKind.isEmpty() && sourceKind != QStringLiteral("step")
					&& sourceKind != QStringLiteral("reasoning")) {
					setError(error, QStringLiteral("%1: defVar %2 source.kind must be step or reasoning")
						.arg(stepLabel, name));
					return false;
				}
				if (!sourcePath.isUndefined()
					&& (!sourcePath.isString() || sourcePath.toString().trimmed().isEmpty())) {
					setError(error, QStringLiteral("%1: defVar %2 source.path must be a non-empty string")
						.arg(stepLabel, name));
					return false;
				}
				if (step.intent == QStringLiteral("null") && sourceKind == QStringLiteral("step")
					&& (sourceStep.isEmpty() || !env.steps.contains(sourceStep))) {
					setError(error, QStringLiteral("%1: defVar %2 on null must reference a prior step or use reasoning source")
						.arg(stepLabel, name));
					return false;
				}
				if (!sourceStep.isEmpty() && sourceStep != step.id && !env.steps.contains(sourceStep)) {
					QString hint = env.route;
					if (env.skipped.contains(sourceStep))
						hint = QStringLiteral("reference to skipped step in $ref: steps.%1").arg(sourceStep);
					else if (!hint.isEmpty())
						hint = QStringLiteral("via %1").arg(hint);
					setError(error, QStringLiteral("%1: defVar %2 source step is not prior: %3%4")
						.arg(stepLabel, name, sourceStep,
							hint.isEmpty() ? QString() : QStringLiteral(" (%1)").arg(hint)));
					return false;
				}
				const QJsonValue description = item.value(QStringLiteral("description"));
				if (description.isUndefined() || description.isNull()
					|| (description.isString() && description.toString().trimmed().isEmpty())) {
					setError(error, QStringLiteral("%1: defVar %2 requires a description").arg(stepLabel, name));
					return false;
				}
				if (description.isArray()) {
					if (description.toArray().isEmpty()) {
						setError(error, QStringLiteral("%1: defVar %2 description template is empty").arg(stepLabel, name));
						return false;
					}
					for (const QJsonValue& part : description.toArray()) {
						if (!part.isString() && !isRefObject(part)) {
							setError(error, QStringLiteral("%1: defVar %2 description template must be strings or $ref")
								.arg(stepLabel, name));
							return false;
						}
					}
				} else if (description.isObject()) {
					const QJsonObject object = description.toObject();
					if (!object.value(QStringLiteral("desc")).isString()
						|| object.value(QStringLiteral("desc")).toString().trimmed().isEmpty()) {
						setError(error, QStringLiteral("%1: defVar %2 description.desc is required").arg(stepLabel, name));
						return false;
					}
					if (!object.value(QStringLiteral("needs")).isArray()) {
						setError(error, QStringLiteral("%1: defVar %2 description.needs must be an array").arg(stepLabel, name));
						return false;
					}
					for (const QJsonValue& need : object.value(QStringLiteral("needs")).toArray()) {
						const QString path = need.toString();
						const int dot = path.indexOf(QLatin1Char('.'));
						const QString root = dot > 0 ? path.left(dot) : QString();
						const QString member = dot > 0 ? path.mid(dot + 1) : QString();
						const QString memberRoot = member.section(QLatin1Char('.'), 0, 0);
						bool exists = false;
						if (root == QStringLiteral("inputs"))
							exists = inputs.contains(memberRoot);
						else if (root == QStringLiteral("constants"))
							exists = env.constants.contains(memberRoot);
						else if (root == QStringLiteral("variables"))
							exists = env.variables.contains(memberRoot);
						else if (root == QStringLiteral("steps"))
							exists = (env.steps.contains(memberRoot) && !env.skipped.contains(memberRoot))
								|| (memberRoot == step.id && !isReviewStep(step.intent, step.metadata));
						if (!need.isString() || !exists) {
							setError(error, QStringLiteral("%1: defVar %2 description.needs has invalid path: %3%4")
								.arg(stepLabel, name, path,
									pathSuffix(env.missingVia.value(root + QLatin1Char('.') + memberRoot, env.route))));
							return false;
						}
					}
				} else if (!description.isString()) {
					setError(error, QStringLiteral("%1: defVar %2 description has invalid shape").arg(stepLabel, name));
					return false;
				}
				if (description.isArray() && !walk(description,
					QStringLiteral("metadata.defVar[%1].description").arg(name), env, &refError)) {
					setError(error, QStringLiteral("%1: %2").arg(stepLabel, refError));
					return false;
				}
				env.occupiedVariables.insert(name);
				env.variables.insert(name);
				env.occupiedVia.insert(QStringLiteral("variables.") + name, stepPath);
			}

			// 假条件跳转只继承进入本步前的作用域：不带本步 defConst/defVar/步骤结果。
			if (!step.onFalse.isUndefined()) {
				RefEnvironment edge = preEnv;
				edge.route = stepPath;
				outgoing.append(qMakePair(step.onFalse.toInt(), edge));
			}
			if (isReviewStep(step.intent, step.metadata))
				env.skipped.insert(step.id);
			else
				env.steps.insert(step.id);
			env.route = stepPath;
		}

		for (const auto& edge : outgoing) {
			incoming[edge.first].append(edge.second);
			if (--indegree[edge.first] == 0)
				ready.enqueue(edge.first);
		}
	}
	if (processed != branchCount) {
		setError(error, QStringLiteral("onFalse graph could not be processed as an acyclic graph"));
		return false;
	}
	return true;
}

bool validateRuleDependent(const Intent& intent, const QJsonObject& rules, QString* error)
{
	if (rules.value(QStringLiteral("allowBareLiterals")).toBool(true))
		return true;

	std::function<bool(const QJsonValue&, const QString&)> check =
		[&](const QJsonValue& value, const QString& path) -> bool {
		if (value.isObject()) {
			if (isRefObject(value))
				return true;
			const QJsonObject object = value.toObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
				if (!check(it.value(), path + QLatin1Char('.') + it.key()))
					return false;
			}
			return true;
		}
		if (value.isArray()) {
			const QJsonArray array = value.toArray();
			for (int i = 0; i < array.size(); ++i) {
				if (!check(array.at(i), path + QStringLiteral("[%1]").arg(i)))
					return false;
			}
			return true;
		}
		setError(error, QStringLiteral("bare literal in step.arguments: %1").arg(path));
		return false;
	};

	for (const ChainStep& step : flattenedSteps(intent.chain)) {
		// output 的 template 是展示文本，不是传给 executor 的裸数据。
		if (step.intent == QStringLiteral("output"))
			continue;
		if (!check(step.arguments, step.id))
			return false;
	}
	return true;
}

bool bindParameters(const Intent& intent, const QJsonObject& arguments,
	QJsonObject* out, QString* error)
{
	if (!validateConstraintArguments(intent, arguments, error))
		return false;
	QJsonObject bound = arguments;
	QStringList missing;
	for (const IntentParameter& parameter : intent.parameters) {
		if (parameter.name.trimmed().isEmpty())
			continue;
		if (bound.contains(parameter.name))
			continue;
		if (!parameter.defaultValue.isUndefined()) {
			bound.insert(parameter.name, parameter.defaultValue);
			continue;
		}
		missing.append(parameter.name);
	}
	if (!missing.isEmpty()) {
		setError(error, QStringLiteral("missing required parameter(s): %1").arg(missing.join(QStringLiteral(", "))));
		return false;
	}
	if (out)
		*out = bound;
	return true;
}

QJsonObject parametersSchema(const QVector<IntentParameter>& parameters, bool allowRefs)
{
	QJsonObject properties;
	QJsonArray required;
	for (const IntentParameter& parameter : parameters) {
		if (parameter.name.trimmed().isEmpty())
			continue;
		QJsonObject property{ { QStringLiteral("type"), parameter.type } };
		if (allowRefs) {
			QJsonObject refSchema{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("properties"), QJsonObject{
					{ QStringLiteral("$ref"), QJsonObject{ { QStringLiteral("type"), QStringLiteral("string") } } }
				} },
				{ QStringLiteral("required"), QJsonArray{ QStringLiteral("$ref") } },
				{ QStringLiteral("additionalProperties"), false }
			};
			property = QJsonObject{
				{ QStringLiteral("anyOf"), QJsonArray{
					QJsonObject{ { QStringLiteral("type"), parameter.type } },
					refSchema
				} },
				{ QStringLiteral("description"),
					QStringLiteral("Literal value, or {\"$ref\":\"inputs|constants|variables|steps...\"}.") }
			};
		}
		if (!parameter.defaultValue.isUndefined())
			property.insert(QStringLiteral("default"), parameter.defaultValue);
		properties.insert(parameter.name, property);
		if (parameter.defaultValue.isUndefined())
			required.append(parameter.name);
	}
	return QJsonObject{
		{ QStringLiteral("type"), QStringLiteral("object") },
		{ QStringLiteral("properties"), properties },
		{ QStringLiteral("required"), required }
	};
}

QVector<IntentParameter> inferParameters(const QJsonObject& args)
{
	QVector<IntentParameter> parameters;
	for (auto it = args.constBegin(); it != args.constEnd(); ++it) {
		IntentParameter parameter;
		parameter.name = it.key();
		parameter.type = jsonTypeName(it.value());

		// 生成参数不保留默认值；调用方必须写齐。
		parameter.defaultValue = QJsonValue(QJsonValue::Undefined);
		parameters.append(parameter);
	}
	return parameters;
}

QString jsonTypeName(const QJsonValue& value)
{
	if (value.isBool())
		return QStringLiteral("boolean");
	if (value.isDouble()) {
		const double number = value.toDouble();
		return qFuzzyCompare(number, static_cast<double>(static_cast<qint64>(number)))
			? QStringLiteral("integer")
			: QStringLiteral("number");
	}
	if (value.isObject())
		return QStringLiteral("object");
	if (value.isArray())
		return QStringLiteral("array");
	if (value.isNull())
		return QStringLiteral("null");
	return QStringLiteral("string");
}
} // namespace UlinCore
