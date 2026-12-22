#include "common/agent/ulincore/core/Kernel.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/runner/FulfilmentScheduler.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"
#include "common/agent/ulincore/intent/runner/FillerRunner.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/intent/IntentStore.h"
#include "common/agent/ulincore/core/Journal.h"
#include "common/agent/ulincore/executor/BuiltinIntents.h"
#include "common/agent/ulincore/intent/resolve/FulfilmentParser.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QDebug>
#include <QDateTime>
#include <QEventLoop>
#include <QThread>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QRunnable>
#include <QSet>
#include <QThreadPool>
#include <QTimer>
#include <QUuid>

#include <functional>
#include <utility>

namespace
{
using namespace UlinCore;

bool referencesDynamicValue(const QJsonValue& value)
{
	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		const QString ref = object.value(QStringLiteral("$ref")).toString();
		if (ref.startsWith(QStringLiteral("steps.")) || ref.startsWith(QStringLiteral("variables.")))
			return true;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			if (referencesDynamicValue(it.value()))
				return true;
		}
		return false;
	}
	if (value.isArray()) {
		for (const QJsonValue& item : value.toArray()) {
			if (referencesDynamicValue(item))
				return true;
		}
	}
	return false;
}

QString firstBareLiteralPath(const QJsonValue& value, const QString& path, QJsonValue* literal = nullptr)
{
	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		if (object.size() == 1 && object.contains(QStringLiteral("$ref")))
			return QString();
		for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
			const QString found = firstBareLiteralPath(it.value(), path + QLatin1Char('.') + it.key(), literal);
			if (!found.isEmpty())
				return found;
		}
		return QString();
	}
	if (value.isArray()) {
		const QJsonArray array = value.toArray();
		for (int i = 0; i < array.size(); ++i) {
			const QString found = firstBareLiteralPath(array.at(i), path + QStringLiteral("[%1]").arg(i), literal);
			if (!found.isEmpty())
				return found;
		}
		return QString();
	}
	if (!value.isUndefined() && !value.isNull()) {
		if (literal)
			*literal = value;
		return path;
	}
	return QString();
}

bool applyLiveConstants(const QJsonObject& metadata, UlinCoreScope* scope, QString* error)
{
	for (const QJsonValue& value : metadata.value(QStringLiteral("defConst")).toArray()) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defConst name is empty");
			return false;
		}
		if (!item.contains(QStringLiteral("value"))) {
			*error = QStringLiteral("defConst %1 has no value").arg(name);
			return false;
		}
		const bool forceConst = item.value(QStringLiteral("forceConst")).toBool();
		if (scope->variables.contains(name)) {
			*error = QStringLiteral("defConst name collides with variables.%1").arg(name);
			return false;
		}
		if (scope->inputs.contains(name) && !forceConst) {
			*error = QStringLiteral("defConst %1 collides with inputs.%1; "
				"use $ref inputs.%1 if this value must follow the parameter, "
				"or add \"forceConst\": true if it is an independent fixed constant").arg(name);
			return false;
		}
		if (scope->constants.contains(name)) {
			*error = QStringLiteral("defConst %1 already exists").arg(name);
			return false;
		}
		if (!forceConst) {
			for (auto input = scope->inputs.constBegin(); input != scope->inputs.constEnd(); ++input) {
				if (item.value(QStringLiteral("value")) == input.value()) {
					*error = QStringLiteral("defConst %1 duplicates the value of inputs.%2; "
						"use $ref inputs.%2 if this value must follow the parameter, "
						"or add \"forceConst\": true if it is an independent fixed constant")
						.arg(name, input.key());
					return false;
				}
			}
		}
		QJsonObject entry{ { QStringLiteral("value"), item.value(QStringLiteral("value")) } };
		if (item.value(QStringLiteral("description")).isString())
			entry.insert(QStringLiteral("description"), item.value(QStringLiteral("description")));
		scope->constants.insert(name, entry);
	}
	return true;
}

bool applyLiveVariables(const IntentCall& call, const IntentResult& result,
	UlinCoreScope* scope, QString* error)
{
	for (const QJsonValue& value : call.metadata.value(QStringLiteral("defVar")).toArray()) {
		const QJsonObject item = value.toObject();
		const QString name = item.value(QStringLiteral("name")).toString().trimmed();
		if (name.isEmpty()) {
			*error = QStringLiteral("defVar name is empty");
			return false;
		}
		if (scope->constants.contains(name) || scope->variables.contains(name)) {
			*error = QStringLiteral("defVar %1 already exists; reuse $ref variables.%1").arg(name);
			return false;
		}

		QJsonValue variableValue;
		QString resolveError;
		if (item.contains(QStringLiteral("value"))) {
			variableValue = item.value(QStringLiteral("value"));
		} else {
			const QJsonObject source = item.value(QStringLiteral("source")).toObject();
			const QString kind = source.value(QStringLiteral("kind")).toString();
			const QString sourceStep = source.value(QStringLiteral("stepId")).toString();
			if (kind == QStringLiteral("step") && !sourceStep.isEmpty() && scope->steps.contains(sourceStep)) {
				QString stepError;
				variableValue = scope->resolve(QStringLiteral("steps.") + sourceStep + QStringLiteral(".data.text"),
					&stepError);
				if (!stepError.isEmpty() || variableValue.isUndefined()) {
					stepError.clear();
					variableValue = scope->resolve(QStringLiteral("steps.") + sourceStep + QStringLiteral(".content"),
						&stepError);
				}
				if (!stepError.isEmpty()) {
					*error = stepError;
					return false;
				}
			} else if (kind == QStringLiteral("reasoning") && scope->inputs.contains(name)) {
				variableValue = scope->inputs.value(name);
			} else if (kind == QStringLiteral("reasoning") && scope->variables.contains(name)) {
				variableValue = scope->variables.value(name);
			} else {
				// Current step result is the normal live binding.
				variableValue = result.content;
				if (variableValue.toString().isEmpty() && !result.data.isEmpty())
					variableValue = result.data;
			}
		}
		scope->variables.insert(name, variableValue);
	}
	return true;
}

QString resultEnvelopeJson(const IntentResult& result, int maxChars = 0)
{
	return QString::fromUtf8(QJsonDocument(result.toJson(maxChars)).toJson(QJsonDocument::Compact));
}

int resultCharLimit(const UlinCoreKernel::Options& options, const IntentResult& result)
{
	if (!result.ok)
		return qMin(options.maxIntentResultChars, options.maxErrorResultChars);
	if (result.kind == QStringLiteral("file"))
		return qMin(options.maxIntentResultChars, options.maxFileResultChars);
	if (result.kind == QStringLiteral("search"))
		return qMin(options.maxIntentResultChars, options.maxSearchResultChars);
	return qMin(options.maxIntentResultChars, options.maxTextResultChars);
}

// 结果超限截断：调用方只关心“文本 + 限长”，不重复写三行。
QString truncatedResultText(const UlinCoreKernel::Options& options, const IntentResult& result,
	const QString& fallbackError)
{
	QString content = result.ok
		? result.content
		: (result.error.isEmpty() ? fallbackError : result.error);
	const int limit = resultCharLimit(options, result);
	if (content.size() > limit) {
		const int dropped = content.size() - limit;
		content = content.left(limit)
			+ QStringLiteral("\n...[truncated %1 chars]").arg(dropped);
	}
	return content;
}

QJsonValue parameterizeGeneratedValue(const QJsonValue& value, const QJsonObject& inputs,
	QJsonObject* constants, int* constantIndex)
{
	for (auto it = inputs.constBegin(); it != inputs.constEnd(); ++it) {
		if (value == it.value())
			return QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("inputs.") + it.key() } };
	}

	if (value.isObject()) {
		const QJsonObject object = value.toObject();
		if (object.size() == 1 && object.contains(QStringLiteral("$ref")))
			return value;
		QJsonObject resolved;
		for (auto it = object.constBegin(); it != object.constEnd(); ++it)
			resolved.insert(it.key(), parameterizeGeneratedValue(it.value(), inputs, constants, constantIndex));
		return resolved;
	}
	if (value.isArray()) {
		QJsonArray resolved;
		for (const QJsonValue& item : value.toArray())
			resolved.append(parameterizeGeneratedValue(item, inputs, constants, constantIndex));
		return resolved;
	}
	if (value.isUndefined())
		return value;

	const QString name = QStringLiteral("const_%1").arg(++(*constantIndex));
	constants->insert(name, QJsonObject{ { QStringLiteral("value"), value } });
	return QJsonObject{ { QStringLiteral("$ref"), QStringLiteral("constants.") + name } };
}

bool parseIntentJson(const QString& text, Intent* out, QString* error)
{
	const int start = text.indexOf(QLatin1Char('{'));
	const int end = text.lastIndexOf(QLatin1Char('}'));
	if (start < 0 || end <= start) {
		if (error)
			*error = QStringLiteral("authored Intent does not contain a JSON object");
		return false;
	}

	QJsonParseError parseError{};
	const QJsonDocument document = QJsonDocument::fromJson(text.mid(start, end - start + 1).toUtf8(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
		if (error)
			*error = QStringLiteral("authored Intent JSON is invalid: %1").arg(parseError.errorString());
		return false;
	}

	QJsonObject object = document.object();
	if (object.value(QStringLiteral("Intent")).isObject())
		object = object.value(QStringLiteral("Intent")).toObject();
	if (out)
		*out = Intent::fromJson(object);
	return true;
}
} // namespace

namespace UlinCore
{
UlinCoreKernel::UlinCoreKernel(QObject* parent)
	: QObject(parent)
	, m_session(new UlinCoreSession(QString(), this))
{
	m_executors.addBuiltins();
	installBuiltinIntents();
	m_turnFulfiller = std::make_unique<UlinCoreTurnFulfiller>(this);
	m_shapeRunner = std::make_unique<UlinCoreShapeRunner>(this, &m_executors, m_options.toolThreads);
	m_directRunner = std::make_unique<UlinCoreDirectExecutionRunner>(this);
	m_fillRunner = std::make_unique<UlinCoreFillRunner>(this);
	m_fillerRunner = std::make_unique<UlinCoreFillerRunner>(this);
	m_generationRunner = std::make_unique<UlinCoreGenerationRunner>(this);
}

UlinCoreKernel::~UlinCoreKernel() = default;

bool UlinCoreKernel::running() const
{
	return m_turnFulfiller && m_turnFulfiller->running();
}

void UlinCoreKernel::setModel(std::shared_ptr<UlinCoreModel> model)
{
	if (m_turnFulfiller->m_running)
		cancel();
	m_model = std::move(model);
}

void UlinCoreKernel::setOptions(const Options& options)
{
	m_options = options;
	if (m_shapeRunner)
		m_shapeRunner->setThreadCount(options.toolThreads);
}

void UlinCoreKernel::setJournalPath(const QString& filePath)
{
	if (!m_journal)
		m_journal = std::make_unique<UlinCoreJournal>(filePath);
	else
		m_journal->setFilePath(filePath);
}

void UlinCoreKernel::setIntentsPath(const QString& filePath)
{
	m_intents.setFilePath(filePath);
	QString error;
	if (!m_intents.load(&error))
		qWarning().noquote() << "[UlinCore] intent store load failed:" << error;
	installBuiltinIntents();
}

void UlinCoreKernel::run(const QString& userText)
{
	if (running()) {
		emit errorOccurred(QStringLiteral("kernel is already running"));
		return;
	}
	if (!m_turnFulfiller->beginTurn(userText))
		return;
	if (userText.trimmed().isEmpty()) {
		m_turnFulfiller->fail(QStringLiteral("empty prompt"));
		return;
	}

	auto fulfilment = IntentFulfilmentParser::parse(userText);
	UlinCoreModelRunner modelRunner(this);
	UlinCoreDefinitionRunner definitionRunner(this);
	UlinCoreRunnerSet runners{ &modelRunner, m_generationRunner.get(), &definitionRunner, m_shapeRunner.get() };
	UlinCoreIntentPlanner planner(&m_intents);
	planner.dispatch(fulfilment, runners);
}

bool UlinCoreKernel::addIntent(const Intent& intent, bool persist, QString* error)
{
	if (intent.name.trimmed().isEmpty()) {
		*error = QStringLiteral("intent name is empty");
		return false;
	}
	if (!persist) {
		m_intents.add(intent);
		return true;
	}
	if (m_intents.filePath().isEmpty()) {
		*error = QStringLiteral("cannot save intent %1: no intent store path configured").arg(intent.name);
		return false;
	}

	// 先提交副本，避免写盘失败后覆盖内存中的旧定义或在下次保存时夹带失败的修改。
	auto pending = m_intents;
	pending.add(intent);
	if (!pending.save(error))
		return false;
	m_intents = std::move(pending);
	return true;
}

void UlinCoreKernel::installBuiltinIntents()
{
	// 内置 Intent 每次重新装载，store 加载后也不会丢掉内置项。
	for (const Intent& intent : builtinIntents())
		m_intents.add(intent);
}

QString UlinCoreKernel::askModel(const QString& systemPrompt, const QString& prompt, QString* error)
{
	if (!m_model) {
		if (error)
			*error = QStringLiteral("ask has no model");
		return QString();
	}
	if (prompt.trimmed().isEmpty()) {
		if (error)
			*error = QStringLiteral("ask prompt is empty");
		return QString();
	}

	ModelRequest request;
	request.systemPrompt = systemPrompt.isEmpty()
		? QStringLiteral("You are a focused assistant. Answer the user's question directly and concisely.")
		: systemPrompt;
	request.messages = { Message::user(prompt) };
	request.tools = QJsonArray();
	request.fullToolMetadata = false;

	QString answer;
	QString failure;
	bool finished = false;
	QEventLoop loop;
	QTimer timer;
	timer.setSingleShot(true);
	auto finish = [&]() {
		if (finished)
			return;
		finished = true;
		timer.stop();
		loop.quit();
	};
	QObject::connect(&timer, &QTimer::timeout, &loop, [&]() {
		if (!finished) {
			failure = QStringLiteral("ask timed out");
			m_model->cancel();
			finish();
		}
	});
	ModelCallbacks callbacks;
	callbacks.onComplete = [&](const QList<IntentCall>&, const QString& text,
		const QString&, const Usage&, const QString&) {
		if (!finished) {
			answer = text;
			finish();
		}
	};
	callbacks.onError = [&](const QString& message) {
		if (!finished) {
			failure = message;
			finish();
		}
	};
	m_model->start(request, callbacks);
	timer.start(120000);
	if (!finished)
		loop.exec();
	if (error)
		*error = failure;
	return failure.isEmpty() ? answer.trimmed() : QString();
}

QJsonArray UlinCoreKernel::executableIntentSchemas(bool allowRefs, bool includeIntentBridge) const
{
	QJsonArray intents;
	// 只把可读取/可执行的 Intent 暴露给模型：prompt/chain/native/skill 都算可履行形态。
	for (const Intent& intent : m_intents.all()) {
		if (m_hiddenIntents.contains(intent.name))
			continue;
		if (!intent.hasNative() && !intent.hasChain() && !intent.hasPrompt()
			&& !intent.hasSkill() && intent.name != QStringLiteral("null"))
			continue;
		QJsonObject function{
			{ QStringLiteral("name"), intent.name },
			{ QStringLiteral("description"), intent.description },
			{ QStringLiteral("parameters"), parametersSchema(intent.parameters, allowRefs) }
		};
		intents.append(QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("function") },
			{ QStringLiteral("function"), function }
		});
	}
	if (includeIntentBridge && !m_intents.contains(QStringLiteral("intent"))) {
		// 统一入口：语义等价于 /it <name> {args} -> {metadata}。
		// 独立 Intent 工具继续保留；模型对已知 Intent 优先用独立工具，对动态/新定义 Intent 用本工具。
		const QJsonObject function{
			{ QStringLiteral("name"), QStringLiteral("intent") },
			{ QStringLiteral("description"),
				QStringLiteral("Fulfil or author a ULinCore Intent by name. Mirrors `/it <name> {arguments} -> {metadata}`. "
					"Use for dynamic Intents or to define/save an Intent. Put business parameters in arguments. "
					"Place stepId and __ulincore_meta (Intent, tags) alongside name and arguments. "
					"During generation both tool forms accept defConst, defVar and constraints in __ulincore_meta. "
					"Native executors include builtin.web_search for public web search, and builtin.js for reusable JavaScript (full access required). "
					"__ulincore_meta.tags:[\"getDef\"] reads a saved definition. Use this tag alone; only caller may accompany it and is ignored. "
					"Intent.name must equal name. Persistence requires save.") },
			{ QStringLiteral("parameters"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("object") },
				{ QStringLiteral("properties"), QJsonObject{
					{ QStringLiteral("name"), QJsonObject{
						{ QStringLiteral("type"), QStringLiteral("string") },
						{ QStringLiteral("description"), QStringLiteral("Existing Intent name, or the Intent name being defined.") }
					} },
					{ QStringLiteral("arguments"), QJsonObject{
						{ QStringLiteral("type"), QStringLiteral("object") },
						{ QStringLiteral("description"), QStringLiteral("Arguments for the Intent; must match its parameters. Use {} for a definition-only call.") },
						{ QStringLiteral("additionalProperties"), true }
					} }
				} },
				{ QStringLiteral("required"), QJsonArray{ QStringLiteral("name"), QStringLiteral("arguments") } },
				{ QStringLiteral("additionalProperties"), true }
			} }
		};
		intents.append(QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("function") },
			{ QStringLiteral("function"), function }
		});
	}
	return intents;
}

void UlinCoreKernel::cancel()
{
	if (!m_turnFulfiller->m_running)
		return;

	// 先让旧代次的回调全部失效，再调模型的 cancel；否则 cancel 同步触发 onError
	// 会把这一轮写成失败而不是 cancelled。
	++m_turnFulfiller->m_generation;
	m_fillRunner->cancel();
	if (m_shapeRunner)
		m_shapeRunner->clear();   // 丢弃排队中的工具；正在跑的那个无法中断，回包会因代次失效被丢弃
	if (m_model)
		m_model->cancel();
	m_turnFulfiller->cancelTurn(QStringLiteral("cancelled"));
}

void UlinCoreKernel::journal(const QString& type, const QJsonObject& payload)
{
	if (m_journal)
		m_journal->append(type, payload);
}
} // namespace UlinCore
