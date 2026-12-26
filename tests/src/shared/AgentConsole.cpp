#include "AgentConsole.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/model/OpenAiModel.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QCoreApplication>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QStringList>
#include <QTimer>

#include <cstdio>
#include <algorithm>
#include <iostream>
#include <memory>
#include <string>

#ifdef Q_OS_WIN
#include <io.h>
#else
#include <unistd.h>
#endif

using namespace UlinCore;

// 通用 ULinCore Agent 控制台（不是固定任务的测试/探针）
//
// 为什么要有这个入口：
// 客户端是复杂 UI，内核和真实模型的行为很难只靠离线脚本验证。本控制台把真实
// UlinCoreKernel 接到 stdin/stdout：用户输入任意用户消息（或 /it 生成命令），
// 就能和真实模型 Agent 连续对话；脚本也可以用 stdin 管道驱动同一入口。
// 它不内置任务、不自动断言模型结果，也不为某个实验维护专用测试类。
//
// 使用方式：
//   菜单第 5 项                      交互对话（Ctrl+Z/EOF 或 /exit 退出）
//   ULin Hub.Tests.exe --chat        从 stdin 读，每行作为一条用户消息
//   ULin Hub.Tests.exe --chat "..."  单条消息后退出
//   --chat --workspace <dir>         指定工作区（环境变量 ULINCORE_AGENT_WORKSPACE）
//   --chat --schema l1 --start simplified  启动时选择 Schema 展示
// 管道输入时仍会回显 "> " + 原始行，便于保留一份可读会话日志。
//
// 设置与安全：
// - 默认读取 x64/Release/data/ulincore/settings.json，保持应用现有的 provider、
//   model、temperature、maxTokens、systemPrompt、workspaceRoot、权限配置口径。
// - 默认工作区是执行文件所在目录下的 agent-workspace（在构建树内，不碰用户的
//   工作区）；默认 Intents 文件是执行文件目录下的 agent-console-intents.json。
//   这两个默认值都可以通过参数/环境变量改指向别的测试夹具。
// - 设置里的 allowWrites/allowFullAccess/allowShell 原样交给 Kernel；控制台会打印。
// - 不在 ctest 默认列表：它会发真实模型请求并消耗 API 用量，只有显式菜单/--chat 才启动。
//
// 会话模型：
// - 一个 runAgentConsole() 只创建一个 UlinCoreKernel（同一会话、同一消息历史），
//   连续 stdin 行不会重新建会话；需要全新上下文时退出重启，或换 Intents 文件。
// - 每行直接调用 kernel.run(line)，在本地 QEventLoop 里等待 turnFinished；
//   超时会调用 cancel()（默认 300s，可用 ULINCORE_AGENT_TIMEOUT_MS 调整）。
// - /schema 改的是同一个 kernel 的 Options::schemaIntuition，下一轮请求生效，
//   不重建会话；可用于在同一对话上下文中对手动输入的内容比较 L0/L1。
// - 其余以 / 开头的内容（包括 /it）都交给 Agent 自己的命令解析，不会拦截。
//
// 输出协议（stdout，方便 python 脚本/人工阅读）：
// - [assistant] ...：assistantMessage 的文本（不重复打印流式增量）。
// - [tool-call] name stepId=... arguments={json} metadata={json}：模型返回的调用；
//   arguments 超过 1200 字符会截断，metadata 也按 1200 字符截断，但完整字段足够
//   观察模型是否填写 __ulincore_meta（例如 constraints/defVar）。
// - [tool-result] name ok|error ...：执行结果（换行压成一行，超过 600 字符截断）。
// - [turn] ok=true|false steps=N tokens=N error=...：回合结束摘要。
// - [schema] 状态由 printSchemaStatus 输出；错误写 stderr。
// 若用脚本解析，只要按这些行前缀筛选；不要把 [assistant] 的多行文本当 JSON。
//
// 参数解析：
// - --workspace/-w <dir>、--schema/--level l0|l1、--start full|simplified；
//   其它参数 join 成单条启动消息（引号在 Windows PowerShell 直传时可能丢失，
//   含引号的 /it 请走 stdin 管道）。
// - 环境变量：ULINCORE_AGENT_SETTINGS / _WORKSPACE / _INTENTS / _MODEL / _TIMEOUT_MS，
//   ULINCORE_SCHEMA_LEVEL / _START；命令行参数优先于环境变量。
// - Schema 环境值非法时静默保持默认 L1；/schema 非法参数会打印 usage 并保持原值。
//
// 实现依赖的 Kernel 信号：
// - assistantMessage：模型每步的文本 + IntentCall（含 metadata） -> [assistant]/[tool-call]
// - intentFulfilmentFinished：真实工具执行结果 -> [tool-result]
// - turnFinished：本地等待循环结束和 [turn] 摘要
// - errorOccurred：仅在本轮尚未 turnFinished 时作为补充错误文本。
//
// 本文件是测试工程的控制台基础设施，不修改内核/模型/协议；Schema 展示能力本身
// 仍由 SchemaIntuition 的策略与协议编码器实现。
namespace
{
void writeRaw(const QString& text)
{
	const QByteArray bytes = text.toUtf8();
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
	std::fflush(stdout);
}

void writeLine(const QString& text)
{
	writeRaw(text + QLatin1Char('\n'));
}

void writeError(const QString& text)
{
	const QByteArray bytes = text.toUtf8();
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr);
	std::fflush(stderr);
}

bool readInputLine(QString* line)
{
	std::string raw;
	if (!std::getline(std::cin, raw))
		return false;
	if (!raw.empty() && raw.back() == '\r')
		raw.pop_back();
	*line = QString::fromUtf8(raw.data(), static_cast<int>(raw.size()));
	return true;
}

bool stdinIsTerminal()
{
#ifdef Q_OS_WIN
	return _isatty(_fileno(stdin)) != 0;
#else
	return isatty(fileno(stdin)) != 0;
#endif
}

QString readTextFile(const QString& path)
{
	QFile file(path);
	return file.open(QIODevice::ReadOnly) ? QString::fromUtf8(file.readAll()) : QString();
}

QString compactJson(const QJsonObject& object, int maxChars = 1200)
{
	QString text = QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
	if (text.size() > maxChars)
		text = text.left(maxChars) + QStringLiteral("…");
	return text;
}

QString clipped(const QString& text, int maxChars = 600)
{
	QString oneLine = text;
	oneLine.replace(QLatin1Char('\n'), QLatin1Char(' '));
	return oneLine.size() > maxChars ? oneLine.left(maxChars) + QStringLiteral("…") : oneLine;
}

struct AgentSettings
{
	QString settingsPath;
	QString baseUrl;
	QString apiKey;
	QString model;
	QString systemPrompt;
	double temperature = 0.2;
	int maxTokens = 0;
	int maxSteps = 0;
	int maxToolFailures = 0;
	int toolThreads = 4;
	bool allowWrites = false;
	bool allowFullAccess = false;
};

bool loadSettings(const QString& path, AgentSettings* settings, QString* error)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("cannot open settings: %1").arg(path);
		return false;
	}
	QJsonParseError parseError;
	const QJsonObject root = QJsonDocument::fromJson(file.readAll(), &parseError).object();
	if (parseError.error != QJsonParseError::NoError) {
		*error = QStringLiteral("invalid settings JSON (%1): %2").arg(parseError.errorString(), path);
		return false;
	}
	settings->settingsPath = path;
	settings->systemPrompt = root.value(QStringLiteral("systemPrompt")).toString();
	settings->maxSteps = root.value(QStringLiteral("maxSteps")).toInt(0);
	settings->maxToolFailures = root.value(QStringLiteral("maxToolFailures")).toInt(0);
	settings->toolThreads = root.value(QStringLiteral("toolThreads")).toInt(4);
	settings->allowWrites = root.value(QStringLiteral("allowWrites")).toBool(false);
	settings->allowFullAccess = root.value(QStringLiteral("allowFullAccess")).toBool(false);
	const QString selectedProvider = root.value(QStringLiteral("selectedProvider")).toString();
	const QString selectedModel = root.value(QStringLiteral("selectedModel")).toString();
	for (const QJsonValue& providerValue : root.value(QStringLiteral("providers")).toArray()) {
		const QJsonObject provider = providerValue.toObject();
		if (provider.value(QStringLiteral("id")).toString() != selectedProvider)
			continue;
		settings->baseUrl = provider.value(QStringLiteral("baseUrl")).toString().trimmed();
		settings->apiKey = provider.value(QStringLiteral("apiKey")).toString();
		for (const QJsonValue& modelValue : provider.value(QStringLiteral("models")).toArray()) {
			const QJsonObject model = modelValue.toObject();
			if (model.value(QStringLiteral("id")).toString() != selectedModel)
				continue;
			settings->model = selectedModel;
			settings->temperature = model.value(QStringLiteral("temperature")).toDouble(0.2);
			// 与产品 Settings::load 保持一致：旧 maxTokens 字段只是历史默认上限，已忽略；
			// 只有显式 maxOutputTokens 才限制输出，缺省/0 表示不发送 max_tokens。
			settings->maxTokens = model.value(QStringLiteral("maxOutputTokens")).toInt(0);
		}
	}
	const QString modelOverride = qEnvironmentVariable("ULINCORE_AGENT_MODEL");
	if (!modelOverride.isEmpty())
		settings->model = modelOverride;
	if (settings->baseUrl.isEmpty() || settings->apiKey.isEmpty() || settings->model.isEmpty()) {
		*error = QStringLiteral("settings need provider baseUrl/API key and selected model: %1").arg(path);
		return false;
	}
	return true;
}

bool parseLevelToken(const QString& token, Intuition::SchemaIntuitionLevel* level)
{
	const QString value = token.trimmed().toLower();
	if (value == QStringLiteral("l0") || value == QStringLiteral("0") || value == QStringLiteral("full")) {
		*level = Intuition::SchemaIntuitionLevel::L0Full;
		return true;
	}
	if (value == QStringLiteral("l1") || value == QStringLiteral("1") || value == QStringLiteral("alternating")) {
		*level = Intuition::SchemaIntuitionLevel::L1Alternating;
		return true;
	}
	if (value == QStringLiteral("l2") || value == QStringLiteral("2") || value == QStringLiteral("weighted")) {
		*level = Intuition::SchemaIntuitionLevel::L2Weighted;
		return true;
	}
	return false;
}

bool parseStartToken(const QString& token, bool* startWithFull)
{
	const QString value = token.trimmed().toLower();
	if (value == QStringLiteral("full") || value == QStringLiteral("fs")
		|| value == QStringLiteral("fsfs")) {
		*startWithFull = true;
		return true;
	}
	if (value == QStringLiteral("simplified") || value == QStringLiteral("simple")
		|| value == QStringLiteral("sf") || value == QStringLiteral("sfsf")) {
		*startWithFull = false;
		return true;
	}
	return false;
}

bool parseShapeToken(const QString& token, Intuition::SimplifiedSchemaShape* shape)
{
	const QString value = token.trimmed().toLower();
	if (value == QStringLiteral("skeleton") || value == QStringLiteral("strip")
		|| value == QStringLiteral("descriptions")) {
		*shape = Intuition::SimplifiedSchemaShape::DescriptionsStripped;
		return true;
	}
	if (value == QStringLiteral("keys") || value == QStringLiteral("topkeys")) {
		*shape = Intuition::SimplifiedSchemaShape::TopLevelKeys;
		return true;
	}
	if (value == QStringLiteral("reference") || value == QStringLiteral("ref")) {
		*shape = Intuition::SimplifiedSchemaShape::ReferenceOnly;
		return true;
	}
	if (value == QStringLiteral("omit") || value == QStringLiteral("none")) {
		*shape = Intuition::SimplifiedSchemaShape::OmitMetadata;
		return true;
	}
	return false;
}

QString shapeName(Intuition::SimplifiedSchemaShape shape)
{
	switch (shape) {
	case Intuition::SimplifiedSchemaShape::TopLevelKeys: return QStringLiteral("keys");
	case Intuition::SimplifiedSchemaShape::ReferenceOnly: return QStringLiteral("reference");
	case Intuition::SimplifiedSchemaShape::OmitMetadata: return QStringLiteral("omit");
	case Intuition::SimplifiedSchemaShape::DescriptionsStripped:
	default: return QStringLiteral("skeleton");
	}
}

Intuition::SchemaIntuitionConfig schemaFromEnvironment()
{
	Intuition::SchemaIntuitionConfig config;
	Intuition::SchemaIntuitionLevel level;
	if (parseLevelToken(qEnvironmentVariable("ULINCORE_SCHEMA_LEVEL"), &level))
		config.level = level;
	bool startWithFull = true;
	if (parseStartToken(qEnvironmentVariable("ULINCORE_SCHEMA_START"), &startWithFull))
		config.startWithFull = startWithFull;
	const QString familiarity = qEnvironmentVariable("ULINCORE_SCHEMA_FAMILIARITY").trimmed().toLower();
	if (familiarity == QStringLiteral("0") || familiarity == QStringLiteral("false")
		|| familiarity == QStringLiteral("off") || familiarity == QStringLiteral("no"))
		config.familiarityEnabled = false;
	const QString profile = qEnvironmentVariable("ULINCORE_SCHEMA_FAMILIARITY_PROFILE").trimmed().toLower();
	if (profile == QStringLiteral("full")) {
		config.familiarityEnabled = true;
		config.familiarityDiscount = 0.25;
		config.familiarityHalfLifeTokens = 2000.0;
		config.familiarityGrace = 0.0;
	} else if (profile == QStringLiteral("gentle")) {
		config.familiarityEnabled = true;
		config.familiarityDiscount = 0.08;
		config.familiarityHalfLifeTokens = 4000.0;
		config.familiarityGrace = 2.0;
	} else if (profile == QStringLiteral("moderate")) {
		config.familiarityEnabled = true;
		config.familiarityDiscount = 0.12;
		config.familiarityHalfLifeTokens = 6000.0;
		config.familiarityGrace = 1.0;
	} else if (profile == QStringLiteral("off")) {
		config.familiarityEnabled = false;
	}
	bool ok = false;
	double numeric = qEnvironmentVariable("ULINCORE_SCHEMA_FAMILIARITY_DISCOUNT").toDouble(&ok);
	if (ok && numeric >= 0.0)
		config.familiarityDiscount = numeric;
	numeric = qEnvironmentVariable("ULINCORE_SCHEMA_FAMILIARITY_HALFLIFE").toDouble(&ok);
	if (ok && numeric > 0.0)
		config.familiarityHalfLifeTokens = numeric;
	numeric = qEnvironmentVariable("ULINCORE_SCHEMA_FAMILIARITY_GRACE").toDouble(&ok);
	if (ok && numeric >= 0.0)
		config.familiarityGrace = numeric;
	const QString reorder = qEnvironmentVariable("ULINCORE_SCHEMA_REORDER").trimmed().toLower();
	if (reorder == QStringLiteral("0") || reorder == QStringLiteral("false")
		|| reorder == QStringLiteral("off") || reorder == QStringLiteral("no"))
		config.reorderEnabled = false;
	numeric = qEnvironmentVariable("ULINCORE_SCHEMA_EXPOSURE_RATIO").toDouble(&ok);
	if (ok)
		config.fixedExposureRatio = std::min(1.0, std::max(0.0, numeric));
	Intuition::SimplifiedSchemaShape shape;
	if (parseShapeToken(qEnvironmentVariable("ULINCORE_SCHEMA_SHAPE"), &shape))
		config.simplifiedShape = shape;
	return config;
}

void printSchemaStatus(const Intuition::SchemaIntuitionConfig& config)
{
	if (config.level == Intuition::SchemaIntuitionLevel::L1Alternating) {
		writeLine(QStringLiteral("schema: L1 alternating, start=%1, shape=%2")
			.arg(config.startWithFull ? QStringLiteral("full (FSFS...)") : QStringLiteral("simplified (SFSF...)"),
				shapeName(config.simplifiedShape)));
		return;
	}
	if (config.level == Intuition::SchemaIntuitionLevel::L2Weighted) {
		writeLine(QStringLiteral("schema: L2 weighted (base weights + global familiarity, per metadata item)"));
		return;
	}
	writeLine(QStringLiteral("schema: L0 (all full metadata)"));
}

void printHelp()
{
	writeLine(QStringLiteral("Commands:"));
	writeLine(QStringLiteral("  /schema [l0|l1 [full|simplified]]  show or switch Schema display level"));
	writeLine(QStringLiteral("  /exit, /quit                        leave the agent console"));
	writeLine(QStringLiteral("  /help                               show this help"));
	writeLine(QStringLiteral("Anything else is sent to the ULinCore Agent as a user message."));
}

void printUsage()
{
	writeLine(QStringLiteral("ULinCore Agent console"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat [message]"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat --workspace <dir> [message]"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat --schema l1 --start simplified [message]"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat --schema l1 --schema-shape keys|reference|omit [message]"));
	writeLine(QStringLiteral("  echo \"message\" | ULin Hub.Tests.exe --chat       (one message per stdin line)"));
	writeLine(QStringLiteral("Environment: ULINCORE_AGENT_SETTINGS, ULINCORE_AGENT_WORKSPACE, ULINCORE_AGENT_INTENTS,"));
	writeLine(QStringLiteral("             ULINCORE_SCHEMA_LEVEL (l0/l1/l2), ULINCORE_SCHEMA_START (full/simplified),"));
	writeLine(QStringLiteral("             ULINCORE_SCHEMA_SHAPE (skeleton/keys/reference/omit),"));
	writeLine(QStringLiteral("             ULINCORE_SCHEMA_FAMILIARITY (1/0, pause global familiarity),"));
	writeLine(QStringLiteral("             ULINCORE_SCHEMA_FAMILIARITY_PROFILE (full/gentle/moderate/off),"));
	writeLine(QStringLiteral("             ULINCORE_SCHEMA_REORDER (1/0), ULINCORE_SCHEMA_EXPOSURE_RATIO (0..1),"));
	writeLine(QStringLiteral("             ULINCORE_AGENT_MODEL"));
}

QString defaultWorkspacePath()
{
	const QString fromEnv = qEnvironmentVariable("ULINCORE_AGENT_WORKSPACE");
	if (!fromEnv.isEmpty())
		return QDir(fromEnv).absolutePath();
	return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("agent-workspace"));
}

QString defaultIntentsPath()
{
	const QString fromEnv = qEnvironmentVariable("ULINCORE_AGENT_INTENTS");
	if (!fromEnv.isEmpty())
		return QDir(fromEnv).absolutePath();
	return QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("agent-console-intents.json"));
}

QString defaultSettingsPath()
{
	const QString fromEnv = qEnvironmentVariable("ULINCORE_AGENT_SETTINGS");
	if (!fromEnv.isEmpty())
		return QDir(fromEnv).absolutePath();
	return QDir::current().filePath(QStringLiteral("x64/Release/data/ulincore/settings.json"));
}
}

int runAgentConsole(const QStringList& arguments)
{
	if (arguments.contains(QStringLiteral("--help")) || arguments.contains(QStringLiteral("-h"))) {
		printUsage();
		return 0;
	}

	QString workspacePath;
	QStringList messageParts;
	Intuition::SchemaIntuitionConfig schemaConfig = schemaFromEnvironment();
	bool schemaFromArgs = false;
	for (int i = 0; i < arguments.size(); ++i) {
		const QString argument = arguments.at(i);
		if (argument == QStringLiteral("--workspace") || argument == QStringLiteral("-w")) {
			if (i + 1 < arguments.size())
				workspacePath = arguments.at(++i);
			continue;
		}
		if (argument == QStringLiteral("--schema") || argument == QStringLiteral("--level")) {
			Intuition::SchemaIntuitionLevel level;
			if (i + 1 < arguments.size() && parseLevelToken(arguments.at(i + 1), &level)) {
				schemaConfig.level = level;
				schemaFromArgs = true;
				++i;
			}
			continue;
		}
		if (argument == QStringLiteral("--start")) {
			bool startWithFull = true;
			if (i + 1 < arguments.size() && parseStartToken(arguments.at(i + 1), &startWithFull)) {
				schemaConfig.startWithFull = startWithFull;
				schemaFromArgs = true;
				++i;
			}
			continue;
		}
		if (argument == QStringLiteral("--schema-shape")) {
			Intuition::SimplifiedSchemaShape shape;
			if (i + 1 < arguments.size() && parseShapeToken(arguments.at(i + 1), &shape)) {
				schemaConfig.simplifiedShape = shape;
				schemaFromArgs = true;
				++i;
			}
			continue;
		}
		messageParts.append(argument);
	}
	Q_UNUSED(schemaFromArgs)

	AgentSettings settings;
	QString error;
	if (!loadSettings(defaultSettingsPath(), &settings, &error)) {
		writeError(error + QLatin1Char('\n'));
		return 2;
	}
	if (workspacePath.isEmpty())
		workspacePath = defaultWorkspacePath();
	workspacePath = QDir(workspacePath).absolutePath();
	if (!QDir().mkpath(workspacePath)) {
		writeError(QStringLiteral("cannot create workspace: %1\n").arg(workspacePath));
		return 2;
	}

	OpenAiModelConfig modelConfig;
	modelConfig.baseUrl = settings.baseUrl;
	modelConfig.apiKey = settings.apiKey;
	modelConfig.model = settings.model;
	modelConfig.temperature = settings.temperature;
	modelConfig.maxTokens = settings.maxTokens;
	auto model = std::make_shared<UlinCoreOpenAiModel>(modelConfig);

	UlinCoreKernel kernel;
	kernel.setModel(model);
	const QString intentsPath = defaultIntentsPath();
	kernel.setIntentsPath(intentsPath);
	UlinCoreKernel::Options options = kernel.options();
	options.systemPrompt = settings.systemPrompt.trimmed().isEmpty()
		? UlinCorePromptBuilder::defaultSystemPrompt()
		: settings.systemPrompt;
	options.workflowSkill = readTextFile(QStringLiteral("assets/resources/skills/ulincore-reusable-intent.md"));
	options.workflowSkillCore = readTextFile(QStringLiteral("assets/resources/skills/ulincore-reusable-intent-core.md"));
	if (options.workflowSkill.isEmpty())
		writeError(QStringLiteral("warning: assets/resources/skills/ulincore-reusable-intent.md not found from the current directory\n"));
	options.intentContext.workspaceRoot = workspacePath;
	options.intentContext.allowWrites = settings.allowWrites;
	options.intentContext.allowFullAccess = settings.allowFullAccess;
	options.intentContext.allowShell = settings.allowFullAccess;
	options.maxSteps = settings.maxSteps;
	options.maxToolFailures = settings.maxToolFailures;
	options.toolThreads = settings.toolThreads;
	options.schemaIntuition = schemaConfig;
	kernel.setOptions(options);

	writeLine(QStringLiteral("ULinCore Agent console (real model)"));
	writeLine(QStringLiteral("model: %1  base: %2  temperature: %3  maxTokens: %4")
		.arg(settings.model, settings.baseUrl).arg(settings.temperature).arg(settings.maxTokens));
	writeLine(QStringLiteral("workspace: %1").arg(workspacePath));
	writeLine(QStringLiteral("intents: %1").arg(intentsPath));
	writeLine(QStringLiteral("permissions: writes=%1 fullAccess=%2 maxSteps=%3 maxToolFailures=%4")
		.arg(settings.allowWrites ? QStringLiteral("on") : QStringLiteral("off"),
			settings.allowFullAccess ? QStringLiteral("on") : QStringLiteral("off"))
		.arg(settings.maxSteps).arg(settings.maxToolFailures));
	printSchemaStatus(schemaConfig);
	writeLine(QStringLiteral("Type /help for console commands; each stdin line is sent as one user message."));

	auto printAssistant = [](const Message& message) {
		if (!message.text.trimmed().isEmpty())
			writeLine(QStringLiteral("[assistant] ") + message.text);
		for (const IntentCall& call : message.intentCalls) {
			QString line = QStringLiteral("[tool-call] %1").arg(call.name);
			if (!call.stepId.isEmpty())
				line += QStringLiteral(" stepId=%1").arg(call.stepId);
			line += QStringLiteral(" arguments=%1").arg(compactJson(call.arguments));
			if (!call.metadata.isEmpty())
				line += QStringLiteral(" metadata=%1").arg(compactJson(call.metadata));
			writeLine(line);
		}
	};
	QObject::connect(&kernel, &UlinCoreKernel::assistantMessage, &kernel,
		[&](const Message& message) { printAssistant(message); });
	QObject::connect(&kernel, &UlinCoreKernel::intentFulfilmentFinished, &kernel,
		[&](const QString&, const QString&, const QString& name, const IntentResult& result) {
			const QString content = result.ok
				? (result.display.isEmpty() ? result.content : result.display)
				: result.error;
			writeLine(QStringLiteral("[tool-result] %1 %2 %3").arg(name,
				result.ok ? QStringLiteral("ok") : QStringLiteral("error"), clipped(content)));
		});

	bool turnFinished = false;
	bool turnOk = false;
	QString turnError;
	QString pendingError;
	TurnResult lastTurn;
	QEventLoop* activeLoop = nullptr;
	QObject::connect(&kernel, &UlinCoreKernel::turnFinished, &kernel, [&](const TurnResult& result) {
		turnFinished = true;
		turnOk = result.ok;
		lastTurn = result;
		if (!result.error.isEmpty())
			turnError = result.error;
		if (activeLoop)
			activeLoop->quit();
	});
	QObject::connect(&kernel, &UlinCoreKernel::errorOccurred, &kernel, [&](const QString& message) {
		pendingError = message;
	});

	const bool askTimeout = qEnvironmentVariableIsSet("ULINCORE_AGENT_TIMEOUT_MS");
	const int timeoutMs = askTimeout ? qEnvironmentVariableIntValue("ULINCORE_AGENT_TIMEOUT_MS") : 300000;
	auto sendMessage = [&](const QString& text) -> bool {
		turnFinished = false;
		turnOk = false;
		turnError.clear();
		pendingError.clear();
		lastTurn = TurnResult();
		QEventLoop loop;
		QTimer timer;
		timer.setSingleShot(true);
		activeLoop = &loop;
		QObject::connect(&timer, &QTimer::timeout, &loop, [&] {
			writeError(QStringLiteral("[turn] timeout after %1 ms, cancelling\n").arg(timeoutMs));
			kernel.cancel();
			loop.quit();
		});
		timer.start(timeoutMs);
		kernel.run(text);
		if (!turnFinished)
			loop.exec();
		activeLoop = nullptr;
		if (!turnFinished) {
			if (!pendingError.isEmpty())
				writeError(QStringLiteral("[turn] error: %1\n").arg(pendingError));
			return false;
		}
		const QString err = turnError.isEmpty() ? pendingError : turnError;
		writeLine(QStringLiteral("[turn] ok=%1 steps=%2 tokens=%3%4")
			.arg(turnOk ? QStringLiteral("true") : QStringLiteral("false"))
			.arg(lastTurn.steps).arg(lastTurn.usage.totalTokens())
			.arg(err.isEmpty() ? QString() : QStringLiteral(" error=%1").arg(err)));
		return turnOk;
	};

	auto runInput = [&](const QString& rawLine, bool* shouldExit) -> bool {
		*shouldExit = false;
		const QString command = rawLine.trimmed();
		if (command == QStringLiteral("/exit") || command == QStringLiteral("/quit")) {
			*shouldExit = true;
			return true;
		}
		if (command == QStringLiteral("/help")) {
			printHelp();
			return true;
		}
		if (command == QStringLiteral("/schema")
			|| command.startsWith(QStringLiteral("/schema "))) {
			const QStringList parts = command.split(QLatin1Char(' '), Qt::SkipEmptyParts);
			Intuition::SchemaIntuitionConfig next = kernel.options().schemaIntuition;
			if (parts.size() >= 2) {
				Intuition::SchemaIntuitionLevel level;
				if (!parseLevelToken(parts.at(1), &level)) {
					writeError(QStringLiteral("usage: /schema [l0|l1 [full|simplified]]\n"));
					return false;
				}
				next.level = level;
				if (parts.size() >= 3) {
					bool startWithFull = true;
					if (!parseStartToken(parts.at(2), &startWithFull)) {
						writeError(QStringLiteral("usage: /schema [l0|l1 [full|simplified]]\n"));
						return false;
					}
					next.startWithFull = startWithFull;
				}
			}
			UlinCoreKernel::Options nextOptions = kernel.options();
			nextOptions.schemaIntuition = next;
			kernel.setOptions(nextOptions);
			schemaConfig = next;
			printSchemaStatus(next);
			return true;
		}
		if (command.isEmpty())
			return true;
		return sendMessage(rawLine);
	};

	if (!messageParts.isEmpty()) {
		bool shouldExit = false;
		const bool ok = runInput(messageParts.join(QLatin1Char(' ')), &shouldExit);
		return ok ? 0 : 1;
	}

	const bool interactive = stdinIsTerminal();
	while (true) {
		if (interactive)
			writeRaw(QStringLiteral("> "));
		QString line;
		if (!readInputLine(&line))
			break;
		if (!interactive)
			writeLine(QStringLiteral("> ") + line);
		bool shouldExit = false;
		runInput(line, &shouldExit);
		if (shouldExit)
			break;
	}
	kernel.cancel();
	return 0;
}
