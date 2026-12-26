#include "common/agent/ulincore/executor/JsExecutor.h"

#include <QByteArray>
#include <QJSValue>
#include <QJSEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <QStringList>
#include <QtGlobal>
#include <QVariant>
#include <QVariantMap>

#include <atomic>
#include <chrono>
#include <memory>
#include <thread>

namespace UlinCore
{
namespace
{
	constexpr int kMaxScriptBytes = 256 * 1024;
	constexpr int kDefaultTimeoutMs = 5000;
	constexpr int kMinTimeoutMs = 100;
	constexpr int kMaxTimeoutMs = 30000;

	// QJSEngine::toScriptValue(QVariantMap) 会把嵌套 QVariantList 暴露成
	// JS object（Array.isArray 为 false），生成的原生 Intent 无法用
	// args.shows.length / Array.isArray(args.shows)。按 JSON 类型递归
	// 构造真实的 QJSValue 对象和数组，保证 JS 看到的结构与模型一致。
	QJSValue jsonToScriptValue(QJSEngine& engine, const QJsonValue& value)
	{
		if (value.isObject()) {
			const QJsonObject object = value.toObject();
			QJSValue result = engine.newObject();
			for (auto it = object.constBegin(); it != object.constEnd(); ++it)
				result.setProperty(it.key(), jsonToScriptValue(engine, it.value()));
			return result;
		}
		if (value.isArray()) {
			const QJsonArray array = value.toArray();
			QJSValue result = engine.newArray(static_cast<uint>(array.size()));
			for (int index = 0; index < array.size(); ++index)
				result.setProperty(static_cast<uint>(index), jsonToScriptValue(engine, array.at(index)));
			return result;
		}
		if (value.isString())
			return QJSValue(value.toString());
		if (value.isBool())
			return QJSValue(value.toBool());
		if (value.isDouble())
			return QJSValue(value.toDouble());
		if (value.isNull())
			return QJSValue(QJSValue::NullValue);
		return QJSValue(QJSValue::UndefinedValue);
	}

	QJsonObject valueHolder(const QJsonValue& value)
	{
		return QJsonObject{ { QStringLiteral("value"), value } };
	}

	ExecuteResult successNull()
	{
		return ExecuteResult::success(QString(), valueHolder(QJsonValue(QJsonValue::Null)),
			QStringLiteral("js"));
	}

	ExecuteResult jsFailure(const QString& error)
	{
		ExecuteResult result = ExecuteResult::failure(error);
		result.kind = QStringLiteral("js");
		return result;
	}
} // namespace

ExecuteResult UlinCoreJsExecutor::execute(const QJsonObject& arguments, const ExecutorContext& context)
{
	// 唯一的权限闸门：JS 执行与 shell 能力共用 allowShell。
	if (!context.allowShell)
		return jsFailure(QStringLiteral("js execution is disabled (allowShell=false)"));

	const QJsonValue scriptValue = arguments.value(QStringLiteral("script"));
	if (!scriptValue.isString())
		return jsFailure(QStringLiteral("script is required (string)"));
	const QString script = scriptValue.toString();
	if (script.trimmed().isEmpty())
		return jsFailure(QStringLiteral("script is empty"));
	if (script.toUtf8().size() > kMaxScriptBytes)
		return jsFailure(QStringLiteral("script is too large (max %1 bytes)").arg(kMaxScriptBytes));

	QJsonObject jsArgs = arguments.value(QStringLiteral("args")).toObject();
	if (jsArgs.isEmpty()) {
		// Intent 直接把业务参数放在顶层时，也让脚本能通过 args.n 读取。
		jsArgs = arguments;
		jsArgs.remove(QStringLiteral("script"));
		jsArgs.remove(QStringLiteral("timeoutMs"));
	}
	const int timeoutMs = qBound(kMinTimeoutMs,
		arguments.value(QStringLiteral("timeoutMs")).toInt(kDefaultTimeoutMs), kMaxTimeoutMs);

	// 每次调用都用全新的引擎，避免全局变量、原型污染等在调用间泄漏。
	QJSEngine engine;
	engine.installExtensions(QJSEngine::ConsoleExtension);

	QJsonObject contextObject;
	contextObject.insert(QStringLiteral("workspaceRoot"), context.workspaceRoot);
	contextObject.insert(QStringLiteral("sessionId"), context.sessionId);
	contextObject.insert(QStringLiteral("turnId"), context.turnId);
	contextObject.insert(QStringLiteral("allowWrites"), context.allowWrites);
	contextObject.insert(QStringLiteral("allowFullAccess"), context.allowFullAccess);
	contextObject.insert(QStringLiteral("allowShell"), context.allowShell);

	engine.globalObject().setProperty(QStringLiteral("args"), jsonToScriptValue(engine, jsArgs));
	engine.globalObject().setProperty(QStringLiteral("context"), jsonToScriptValue(engine, contextObject));

	// QJSEngine::setInterrupted 是线程安全的；看门狗只碰 engine 和 done，
	// 且 join 之前不会销毁 engine。
	std::atomic<bool> done{ false };
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
	std::thread watchdog([&engine, &done, deadline]() {
		while (!done.load(std::memory_order_acquire)) {
			if (std::chrono::steady_clock::now() >= deadline) {
				engine.setInterrupted(true);
				return;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		}
	});

	QStringList exceptionStackTrace;
	QJSValue result;
	try {
		result = engine.evaluate(script, QStringLiteral("ulincore-js"), 1, &exceptionStackTrace);
	} catch (...) {
		// 任何 C++ 异常都必须先停掉并 join 看门狗，再由 engine 析构。
		done.store(true, std::memory_order_release);
		if (watchdog.joinable())
			watchdog.join();
		return jsFailure(QStringLiteral("js execution failed"));
	}

	done.store(true, std::memory_order_release);
	if (watchdog.joinable())
		watchdog.join();

	if (engine.isInterrupted())
		return jsFailure(QStringLiteral("js execution timed out after %1 ms").arg(timeoutMs));

	// throw 原始值（字符串/对象）时 result.isError() 为 false，但栈非空，
	// 所以两者任一成立都按异常处理。
	if (result.isError() || !exceptionStackTrace.isEmpty()) {
		const QJSValue nameValue = result.property(QStringLiteral("name"));
		const QJSValue messageValue = result.property(QStringLiteral("message"));
		const QJSValue lineValue = result.property(QStringLiteral("lineNumber"));
		QString name = nameValue.isUndefined() ? QString() : nameValue.toString();
		const QString message = messageValue.isUndefined() ? QString() : messageValue.toString();
		const int lineNumber = lineValue.isNumber() ? lineValue.toInt() : 0;
		if (name.isEmpty())
			name = QStringLiteral("Error");

		QString error = QStringLiteral("%1: %2 (line %3)").arg(name,
			message.isEmpty() ? result.toString() : message).arg(lineNumber);
		if (!exceptionStackTrace.isEmpty())
			error += QLatin1Char('\n') + exceptionStackTrace.join(QLatin1Char('\n'));
		return jsFailure(error);
	}

	// undefined / null 统一为 JSON null，避免 QJsonValue::Undefined 混入 data。
	if (result.isUndefined() || result.isNull())
		return successNull();

	const QVariant variant = result.toVariant();
	QJsonValue jsonValue = QJsonValue::fromVariant(variant);
	if (jsonValue.isUndefined()) {
		// 函数等无法转换成 JSON 的值按 null 处理，不能把 Undefined 放进 data。
		return successNull();
	}

	if (jsonValue.isNull())
		return successNull();

	if (jsonValue.isString()) {
		const QString text = jsonValue.toString();
		return ExecuteResult::success(text, valueHolder(jsonValue), QStringLiteral("js"));
	}

	if (jsonValue.isBool()) {
		return ExecuteResult::success(jsonValue.toBool() ? QStringLiteral("true") : QStringLiteral("false"),
			valueHolder(jsonValue), QStringLiteral("js"));
	}

	if (jsonValue.isDouble()) {
		return ExecuteResult::success(QString::number(jsonValue.toDouble(), 'g', 17),
			valueHolder(jsonValue), QStringLiteral("js"));
	}

	if (jsonValue.isObject()) {
		const QJsonObject object = jsonValue.toObject();
		const QByteArray compact = QJsonDocument(object).toJson(QJsonDocument::Compact);
		// JS 结果统一通过 data.value 引用。脚本按约定 return {value: ...} 时
		// 直接使用该对象，不能再包第二层；旧脚本返回不含 value 的普通对象时，
		// 把整个对象放入 data.value。标量/数组也由 valueHolder 放入 data.value。
		const QJsonObject data = object.contains(QStringLiteral("value"))
			? object : valueHolder(jsonValue);
		return ExecuteResult::success(QString::fromUtf8(compact), data,
			QStringLiteral("js"));
	}

	if (jsonValue.isArray()) {
		const QByteArray compact = QJsonDocument(jsonValue.toArray()).toJson(QJsonDocument::Compact);
		return ExecuteResult::success(QString::fromUtf8(compact), valueHolder(jsonValue),
			QStringLiteral("js"));
	}

	return successNull();
}

void registerJsExecutor(UlinCoreNativeRegistry& registry)
{
	registry.add(QStringLiteral("builtin.js"), std::make_shared<UlinCoreJsExecutor>());
}
} // namespace UlinCore
