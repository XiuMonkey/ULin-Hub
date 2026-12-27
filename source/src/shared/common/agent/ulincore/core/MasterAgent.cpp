#include "common/agent/ulincore/core/MasterAgent.h"

#include "common/agent/ulincore/model/EchoModel.h"
#include "common/agent/ulincore/model/OpenAiModel.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/prompt/WorkflowSkill.h"
#include "common/agent/ulincore/settings/Settings.h"

#include "VirtualClass/VirtualMain.h"

#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUuid>

#include <algorithm>

namespace UlinCore
{
namespace
{
Intuition::SchemaIntuitionConfig schemaConfigFromSettings(const UlinCoreSettings& settings)
{
	Intuition::SchemaIntuitionConfig config = Intuition::schemaIntuitionConfigForStrength(settings.familiarityStrength());
	config.reorderEnabled = settings.intentReordering();
	return config;
}

QString normalizedWorkspacePath(const QString& path)
{
	if (path.trimmed().isEmpty())
		return QString();
	QString normalized = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
	while (normalized.size() > 1 && normalized.endsWith(QLatin1Char('/')))
		normalized.chop(1);
	return normalized;
}

QString eventPlainText(const QJsonObject& event)
{
	const QJsonObject message = event.value(QStringLiteral("message")).toObject();
	const QJsonArray content = message.value(QStringLiteral("content")).toArray();
	QStringList parts;
	for (const QJsonValue& value : content) {
		const QJsonObject block = value.toObject();
		if (block.value(QStringLiteral("type")).toString() == QStringLiteral("text")) {
			const QString text = block.value(QStringLiteral("text")).toString();
			if (!text.isEmpty())
				parts.append(text);
		}
	}
	return parts.join(QLatin1Char('\n')).trimmed();
}

bool hiddenUserEvent(const QJsonObject& event)
{
	const QJsonObject message = event.value(QStringLiteral("message")).toObject();
	const QJsonObject source = message.value(QStringLiteral("source")).toObject();
	const QString kind = source.value(QStringLiteral("kind")).toString();
	if (kind == QStringLiteral("runtime-context") || kind == QStringLiteral("time-context")
		|| kind == QStringLiteral("compact-checkpoint") || kind == QStringLiteral("goal"))
		return true;
	const QString form = source.value(QStringLiteral("form")).toString();
	if (form == QStringLiteral("snapshot") || form == QStringLiteral("instructions")
		|| form == QStringLiteral("catalog"))
		return true;
	return kind == QStringLiteral("agent-message") || kind == QStringLiteral("subagent-settled");
}

// DSH 的 session/follow 与 session/page 共用一套历史窗口语义：maxMessages 数的是
// user/assistant 消息（不是事件），turnWindow 给出下限（至少 minMessages 条消息、
// 跨 minTurns 个 turn），截断点只落在 turn/start 上，不把一轮劈成两半。
// ulincore 的账本是本地全量 events，必须按同一套语义切片，喂给前端的快照/分页
// 才和 DSH 同形 —— 否则前端"首帧收束到 60 行 + 翻页补位"那套几何补偿会失配。
struct EventPage
{
	QJsonArray records;    // {type:"event", event:{…}}，按 seq 升序
	int cursor = 0;        // 本页最后一条的 seq
	bool hasMore = false;  // 左侧是否还有更早的记录
};

EventPage sliceEventPage(const QJsonArray& events, int throughSeq, int beforeSeq,
	int maxMessages, int minMessages, int minTurns)
{
	EventPage page;
	if (events.isEmpty())
		return page;

	// 预取调用可以不带 turnWindow：此时按"整页"处理，别退化成只取最后一轮。
	if (minMessages <= 0 && minTurns <= 0) {
		minMessages = maxMessages > 0 ? maxMessages : 60;
		minTurns = 1;
	}
	if (minTurns <= 0)
		minTurns = 1;

	// 右端（不含）：seq <= throughSeq；上翻时还要 < beforeSeq。throughSeq 缺省取账本末尾。
	if (throughSeq <= 0)
		throughSeq = events.at(events.size() - 1).toObject().value(QStringLiteral("seq")).toInt();
	int hi = events.size();
	for (int i = 0; i < events.size(); ++i) {
		const int seq = events.at(i).toObject().value(QStringLiteral("seq")).toInt();
		if (seq > throughSeq || (beforeSeq > 0 && seq >= beforeSeq)) {
			hi = i;
			break;
		}
	}
	if (hi <= 0)
		return page;

	// 从右往左凑窗口；截断点落在 turn/start 上（或账本开头）。
	int messages = 0;
	int turns = 0;
	int start = 0;
	for (int i = hi - 1; i >= 0; --i) {
		const QString type = events.at(i).toObject().value(QStringLiteral("type")).toString();
		if (type == QStringLiteral("turn/start")) {
			++turns;
			if ((messages >= minMessages && turns >= minTurns)
				|| (maxMessages > 0 && messages >= maxMessages)) {
				start = i;
				break;
			}
			continue;
		}
		if (type == QStringLiteral("user/message") || type == QStringLiteral("assistant/message"))
			++messages;
	}

	for (int i = start; i < hi; ++i) {
		page.records.append(QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("event") },
			{ QStringLiteral("event"), events.at(i) }
		});
	}
	page.cursor = events.at(hi - 1).toObject().value(QStringLiteral("seq")).toInt();
	page.hasMore = start > 0;
	return page;
}

} // namespace
UlinCoreMasterAgent::UlinCoreMasterAgent(VirtualApiHost* host, VirtualMain* main, QObject* parent)
	: QObject(parent)
	, m_host(host)
	, m_main(main)
{
}

UlinCoreMasterAgent::~UlinCoreMasterAgent() = default;

bool UlinCoreMasterAgent::RegisterExecutor(const char* id, UlinCoreNativeExecutor* executor)
{
	if (!id || !*id || !executor)
		return false;
	const QString executorId = QString::fromUtf8(id);

	// 内置 ID 不允许被扩展覆盖。
	if (executorId.startsWith(QStringLiteral("builtin.")))
		return false;
	ensureKernel();
	if (m_kernel->executors().contains(executorId))
		return false;
	m_kernel->executors().add(executorId,
		std::shared_ptr<UlinCoreNativeExecutor>(executor));
	return true;
}

void UlinCoreMasterAgent::UnregisterExecutor(const char* id)
{
	if (!id || !*id || !m_kernel)
		return;
	m_kernel->executors().remove(QString::fromUtf8(id));
}

bool UlinCoreMasterAgent::HasExecutor(const char* id) const
{
	if (!id || !*id)
		return false;
	if (!m_kernel)
		const_cast<UlinCoreMasterAgent*>(this)->ensureKernel();
	return m_kernel && m_kernel->executors().contains(QString::fromUtf8(id));
}

void UlinCoreMasterAgent::setModel(std::shared_ptr<UlinCoreModel> model)
{
	m_modelExplicit = true;
	m_model = std::move(model);
	if (m_kernel)
		m_kernel->setModel(m_model);
}

void UlinCoreMasterAgent::setWorkspaceRoot(const QString& root)
{
	m_workspaceRoot = root;
}

void UlinCoreMasterAgent::setDataDir(const QString& dir)
{
	m_dataDir = dir;
	if (!m_dataDir.isEmpty()) {
		// dataDir 决定设置文件、会话索引与默认工作区的位置。
		QDir().mkpath(m_dataDir);
		QDir().mkpath(m_dataDir + QStringLiteral("/sessions"));
		const QString skillDir = m_dataDir + QStringLiteral("/skills");
		m_workflowSkill = loadOrReleaseSkill(skillDir, QStringLiteral("ulincore-reusable-intent.md"),
			QStringLiteral(":/ULinHub/skills/ulincore-reusable-intent.md"));
		m_workflowSkillCore = loadOrReleaseSkill(skillDir, QStringLiteral("ulincore-reusable-intent-core.md"),
			QStringLiteral(":/ULinHub/skills/ulincore-reusable-intent-core.md"));
		if (m_workflowSkillCore.isEmpty())
			m_workflowSkillCore = m_workflowSkill;   // core 两份都缺时退回完整 skill
		if (m_workspaceRoot.isEmpty())
			m_workspaceRoot = m_dataDir + QStringLiteral("/launch-root");
		QDir().mkpath(m_workspaceRoot);
	}
	auto& settings = UlinCoreSettings::instance();
	settings.setDataDir(m_dataDir);
	if (m_kernel && !m_dataDir.isEmpty())
		m_kernel->setIntentsPath(m_dataDir + QStringLiteral("/intents.json"));
	if (m_kernel && !m_dataDir.isEmpty())
		m_kernel->setSchemaIntuitionPath(m_dataDir + QStringLiteral("/schema-intuition.json"));
	if (!m_settingsConnected) {
		connect(&settings, &UlinCoreSettings::saved, this, &UlinCoreMasterAgent::reloadSettings);
		m_settingsConnected = true;
	}
	loadSettings();
	loadState();
}

void UlinCoreMasterAgent::loadSettings()
{
	if (m_dataDir.isEmpty())
		return;

	auto& settings = UlinCoreSettings::instance();
	settings.setDataDir(m_dataDir);

	m_systemPrompt = settings.systemPrompt();
	const QString workspace = settings.workspaceRoot().trimmed();
	if (!workspace.isEmpty()) {
		m_workspaceRoot = QDir::isAbsolutePath(workspace)
			? workspace
			: QDir(m_dataDir).absoluteFilePath(workspace);
		QDir().mkpath(m_workspaceRoot);
	}

	if (m_modelExplicit)
		return;

	// 未显式注入模型时按设置构建 OpenAI 兼容模型；缺模型名或 key 就退回 echo。
	m_model.reset();
	OpenAiModelConfig config;
	config.baseUrl = settings.selectedBaseUrl().trimmed();
	if (config.baseUrl.isEmpty())
		config.baseUrl = QStringLiteral("https://api.deepseek.com/v1");
	config.apiKey = settings.selectedApiKey();
	if (config.apiKey.isEmpty())
		config.apiKey = qEnvironmentVariable("DEEPSEEK_API_KEY");
	if (config.apiKey.isEmpty())
		config.apiKey = qEnvironmentVariable("OPENAI_API_KEY");
	config.model = settings.selectedModelName().trimmed();
	config.temperature = settings.selectedTemperature();
	config.maxTokens = settings.selectedMaxTokens();

	if (config.model.isEmpty()) {
		qWarning().noquote() << "[UlinCore] no model selected in" << settings.settingsPath()
			<< "-> using echo model";
		return;
	}
	if (config.apiKey.isEmpty()) {
		qWarning().noquote() << "[UlinCore] no API key in" << settings.settingsPath()
			<< "-> using echo model (fill provider apiKey or set DEEPSEEK_API_KEY)";
		return;
	}

	m_model = std::make_shared<UlinCoreOpenAiModel>(config);
	qInfo().noquote() << "[UlinCore] model ready:" << config.model << config.baseUrl;
}

void UlinCoreMasterAgent::reloadSettings()
{
	// 设置变更：取消在跑的回合，重建模型与 Options。
	if (m_kernel && m_kernel->running())
		m_kernel->cancel();

	loadSettings();
	if (m_kernel) {
		m_kernel->setModel(m_model ? m_model : std::make_shared<UlinCoreEchoModel>());
		UlinCoreKernel::Options options = m_kernel->options();
		options.systemPrompt = m_systemPrompt.isEmpty()
			? UlinCorePromptBuilder::defaultSystemPrompt()
			: m_systemPrompt;
		options.workflowSkill = m_workflowSkill;
		options.workflowSkillCore = m_workflowSkillCore;
		options.intentContext.workspaceRoot = m_workspaceRoot.isEmpty()
			? QDir::currentPath()
			: m_workspaceRoot;
		const auto& settings = UlinCoreSettings::instance();
		options.toolThreads = settings.toolThreads();
		options.maxSteps = settings.maxSteps();
		options.maxToolFailures = settings.maxToolFailures();
		options.intentContext.allowWrites = settings.allowWrites();
		options.intentContext.allowFullAccess = settings.allowFullAccess();
		options.intentContext.allowShell = settings.allowFullAccess();
		options.schemaIntuition = schemaConfigFromSettings(settings);
		m_kernel->setOptions(options);
	}
	qInfo().noquote() << "[UlinCore] settings reloaded";
}

void UlinCoreMasterAgent::ActivateMasterAgent()
{
	ensureKernel();
	m_active = true;

	if (m_host)
		m_host->Takenover(true);

	// 接管态不会由 DSH 的 $events ready 触发 connected，后端要自己喊一声"我准备好了"。
	// HandleConnected 内部有一次性闸门，不会滚雪球。
	if (m_main)
		m_main->HandleConnected();

	// 接管态不会由 DSH 打开 workspace/follow：激活时主动补一次工作区基线，
	// 否则会话带 workspaceId 但会话栏没有对应分组，整条会话不会显示。
	forwardWorkspaceSnapshot();

	qInfo().noquote() << "[UlinCore] master agent activated";
}

void UlinCoreMasterAgent::DeactivateMasterAgent()
{
	if (m_kernel)
		m_kernel->cancel();
	m_active = false;
	if (m_host)
		m_host->Takenover(false);
	qInfo().noquote() << "[UlinCore] master agent deactivated";
}

void UlinCoreMasterAgent::ensureKernel()
{
	if (m_kernel)
		return;

	m_kernel = new UlinCoreKernel(this);
	m_kernel->setModel(m_model ? m_model : std::make_shared<UlinCoreEchoModel>());
	if (!m_dataDir.isEmpty())
		m_kernel->setIntentsPath(m_dataDir + QStringLiteral("/intents.json"));
	if (!m_dataDir.isEmpty())
		m_kernel->setSchemaIntuitionPath(m_dataDir + QStringLiteral("/schema-intuition.json"));

	// 内核懒创建：设置里的线程数、步数、写权限在这里落到 Options。
	UlinCoreKernel::Options options;
	options.systemPrompt = m_systemPrompt.isEmpty()
		? UlinCorePromptBuilder::defaultSystemPrompt()
		: m_systemPrompt;
	options.workflowSkill = m_workflowSkill;
	options.workflowSkillCore = m_workflowSkillCore;
	options.intentContext.workspaceRoot = m_workspaceRoot.isEmpty()
		? QDir::currentPath()
		: m_workspaceRoot;
	options.intentContext.allowWrites = UlinCoreSettings::instance().allowWrites();
	options.intentContext.allowFullAccess = UlinCoreSettings::instance().allowFullAccess();
	options.intentContext.allowShell = UlinCoreSettings::instance().allowFullAccess();
	options.toolThreads = UlinCoreSettings::instance().toolThreads();
	options.maxSteps = UlinCoreSettings::instance().maxSteps();
	options.maxToolFailures = UlinCoreSettings::instance().maxToolFailures();
	options.schemaIntuition = schemaConfigFromSettings(UlinCoreSettings::instance());
	m_kernel->setOptions(options);
	syncKernelHiddenIntents();

	connect(m_kernel, &UlinCoreKernel::assistantDelta, this,
		[this](const QString&, const QString& text, const QString& thinking) {
			m_streamedThisTurn = true;
			forwardText(text, thinking);
		});
	connect(m_kernel, &UlinCoreKernel::assistantMessage, this,
		[this](const Message& message) {
			if (!message.text.isEmpty() || !message.thinking.isEmpty()) {
				appendSessionEvent(QStringLiteral("assistant/message"), QJsonObject{
					{ QStringLiteral("message"), QJsonObject{
						{ QStringLiteral("content"), messageContent(message) }
					} }
				});
			}
			if (!m_streamedThisTurn)
				forwardFullMessage(message);
		});
	connect(m_kernel, &UlinCoreKernel::intentFulfilmentStarted, this,
		[this](const QString&, const QString&, const QString& name, const QJsonObject& arguments) {
			appendSessionEvent(QStringLiteral("tool/call"), QJsonObject{
				{ QStringLiteral("name"), name },
				{ QStringLiteral("arguments"), arguments }
			});
			forwardIntentFulfilment(name, arguments);
		});
	connect(m_kernel, &UlinCoreKernel::intentFulfilmentFinished, this,
		[this](const QString&, const QString&, const QString&, const IntentResult& result) {
			m_streamedThisTurn = false;   // 下一段模型输出可能不再流式
			const QString content = !result.display.isEmpty()
				? result.display
				: (result.ok ? result.content : result.error);
			appendSessionEvent(QStringLiteral("tool/result"), QJsonObject{
				{ QStringLiteral("message"), content },
				{ QStringLiteral("ok"), result.ok }
			});
			forwardIntentResult(content, result.ok);
		});
	connect(m_kernel, &UlinCoreKernel::turnFinished, this,
		[this](const TurnResult& result) {
			QJsonObject data{
				{ QStringLiteral("ok"), result.ok },
				{ QStringLiteral("cancelled"), result.cancelled }
			};
			if (!result.error.isEmpty())
				data.insert(QStringLiteral("error"), result.error);
			if (result.usage.totalTokens() > 0) {
				data.insert(QStringLiteral("usage"), QJsonObject{
					{ QStringLiteral("inputTokens"), result.usage.promptTokens },
					{ QStringLiteral("outputTokens"), result.usage.completionTokens },
					{ QStringLiteral("totalTokens"), result.usage.totalTokens() }
				});
			}
			appendSessionEvent(QStringLiteral("turn/end"), data);
			forwardEvent(QStringLiteral("turn/end"), data);
			sendUsageProjections();
		});
	connect(m_kernel, &UlinCoreKernel::errorOccurred, this,
		[this](const QString& message) {
			const QString text = QStringLiteral("[ulincore] ") + message;
			const QJsonObject payload{
				{ QStringLiteral("message"), QJsonObject{
					{ QStringLiteral("content"), QJsonArray{
						QJsonObject{
							{ QStringLiteral("type"), QStringLiteral("text") },
							{ QStringLiteral("text"), text }
						}
					} }
				} }
			};
			appendSessionEvent(QStringLiteral("assistant/message"), payload);
			forwardEvent(QStringLiteral("assistant/message"), payload);
		});
}

void UlinCoreMasterAgent::OnOutboundRequest(const char* rpcId, const char* method, const char* argsJson)
{
	const QString name = QString::fromUtf8(method ? method : "");
	const QJsonObject args = QJsonDocument::fromJson(QByteArray(argsJson ? argsJson : "")).object();

	// 接管 DSH 的 outbound RPC：按 method 分发，未实现的显式失败。
	if (name == QStringLiteral("session/prompt")) {
		// 正在处理的回合仍属于原会话，拒绝并发请求时不能切换会话或追加 turn/start。
		if (m_kernel && m_kernel->running()) {
			if (m_host)
				m_host->FailCall(rpcId, "ulincore-busy", "kernel is already running");
			return;
		}
		// 真实 wire 形状：{ request: { sessionId, content: [{type:"text", text}, ...] } }
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		m_sessionId = request.value(QStringLiteral("sessionId")).toString(m_sessionId);

		QString text;
		const QJsonArray content = request.value(QStringLiteral("content")).toArray();
		for (const QJsonValue& part : content) {
			const QJsonObject object = part.toObject();
			if (object.value(QStringLiteral("type")).toString() == QStringLiteral("text"))
				text += object.value(QStringLiteral("text")).toString();
		}
		if (text.isEmpty())
			text = request.value(QStringLiteral("text")).toString();

		if (m_host)
			m_host->CompleteCall(rpcId, "{}");
		if (text.trimmed().isEmpty())
			return;

		m_streamedThisTurn = false;
		ensureKernel();
		UlinCoreKernel::Options options = m_kernel->options();
		options.intentContext.sessionId = m_sessionId;
		m_kernel->setOptions(options);

		appendSessionEvent(QStringLiteral("turn/start"));
		appendSessionEvent(QStringLiteral("user/message"), QJsonObject{
			{ QStringLiteral("message"), QJsonObject{
				{ QStringLiteral("content"), QJsonArray{
					QJsonObject{
						{ QStringLiteral("type"), QStringLiteral("text") },
						{ QStringLiteral("text"), text }
					}
				} }
			} }
		});
		m_kernel->run(text);
		return;
	}

	if (name == QStringLiteral("session/cancel") || name == QStringLiteral("agent/cancel")) {
		if (m_kernel)
			m_kernel->cancel();
		if (m_host)
			m_host->CompleteCall(rpcId, "{}");
		return;
	}

	// 流打开：session/follow 先给一个空快照；job/list 给空名册。
	if (name == QStringLiteral("$takeover/stream-open")) {
		const QString endpoint = args.value(QStringLiteral("endpoint")).toString();
		const QJsonObject streamArgs = args.value(QStringLiteral("args")).toObject();

		if (endpoint == QStringLiteral("session/follow")) {
			// 真实 wire 形状：{ request: { address: { kind, sessionId } } }
			const QJsonObject request = streamArgs.value(QStringLiteral("request")).toObject();
			const QJsonObject address = request.value(QStringLiteral("address")).toObject();
			const QString nextSessionId = address.value(QStringLiteral("sessionId")).toString();
			const bool switchedSession = nextSessionId != m_sessionId;
			if (switchedSession && m_kernel) {
				if (m_kernel->running())
					m_kernel->cancel();

				// Kernel 只有一个模型会话；UI 切会话时必须清掉上一会话的模型历史。
				m_kernel->session()->clear();
			}
			m_sessionId = nextSessionId;

			auto it = m_sessions.find(m_sessionId);
			if (it == m_sessions.end()) {
				SessionRecord record;
				record.id = m_sessionId;
				record.title = QStringLiteral("新会话");
				record.cwd = m_workspaceRoot;
				record.createdAt = record.updatedAt = QDateTime::currentMSecsSinceEpoch();
	ensureWorkspaceForSession(record);
				m_sessions.insert(record.id, record);
				saveState();
				it = m_sessions.find(m_sessionId);
			}
			if (it != m_sessions.end() && it->events.isEmpty())
				loadSessionLog(*it);
			if (switchedSession && m_kernel && it != m_sessions.end())
				rebuildKernelHistory(it->events);
			if (it != m_sessions.end()) {
				// 与 DSH 一致：首帧只给一页（maxMessages + turnWindow），更早的靠 session/page 上翻。
				// 原来一次下发全量，前端按"首帧只留 60 行"收束后，被收掉的行既翻不回来
				// （session/page 是空桩）也撑不住滚动几何 —— 长会话会停在半截且能滚出空白。
				const QJsonObject turnWindow = request.value(QStringLiteral("turnWindow")).toObject();
				const EventPage page = sliceEventPage(it->events, it->nextSeq - 1, 0,
					request.value(QStringLiteral("maxMessages")).toInt(0),
					turnWindow.value(QStringLiteral("minMessages")).toInt(0),
					turnWindow.value(QStringLiteral("minTurns")).toInt(0));
				qInfo().noquote() << "[UlinCore] session/follow 首帧 records=" << page.records.size()
					<< "hasMore=" << page.hasMore << "events=" << it->events.size();
				if (m_main)
					m_main->HandleSessionSnapshot(m_sessionId, it->nextSeq - 1, page.records, page.hasMore);
			}
			else if (m_main) {
				m_main->HandleSessionSnapshot(m_sessionId, 0, QJsonArray(), false);
			}
			if (switchedSession)
				syncKernelHiddenIntents();
			if (switchedSession)
				sendUsageProjections();
			if (m_host)
				m_host->CompleteCall(rpcId, "{}");
			return;
		}
		if (endpoint == QStringLiteral("workspace/follow")) {
			forwardWorkspaceSnapshot();
			if (m_host)
				m_host->CompleteCall(rpcId, "{}");
			return;
		}
		if (endpoint == QStringLiteral("job/list")) {
			if (m_host)
				m_host->CompleteCall(rpcId, "{\"jobs\":[]}");
			return;
		}
		if (m_host)
			m_host->CompleteCall(rpcId, "{}");
		return;
	}

	if (name == QStringLiteral("session/create")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		const QString workspaceId = request.value(QStringLiteral("workspaceId")).toString();
		const QString cwd = request.value(QStringLiteral("cwd")).toString();
		if (m_kernel) {
			if (m_kernel->running())
				m_kernel->cancel();
			m_kernel->session()->clear();
		}
		const QString id = createSessionRecord(workspaceId, cwd);
		const QByteArray result = QJsonDocument(QJsonObject{
			{ QStringLiteral("sessionId"), id }
		}).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (name == QStringLiteral("session/list")) {
		const QByteArray result = QJsonDocument(sessionListResult()).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (name == QStringLiteral("intent/list")) {
		ensureKernel();
		const QJsonObject body{ { QStringLiteral("intents"), intentListJson() } };
		if (m_host)
			m_host->CompleteCall(rpcId, QJsonDocument(body).toJson(QJsonDocument::Compact).constData());
		return;
	}

	if (name == QStringLiteral("intent/setVisibility")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		QString sessionId = request.value(QStringLiteral("sessionId")).toString();
		if (sessionId.isEmpty())
			sessionId = m_sessionId;
		const QString intentName = request.value(QStringLiteral("name")).toString();
		const bool visible = request.value(QStringLiteral("visible")).toBool(true);
		auto it = m_sessions.find(sessionId);
		QJsonObject result;
		if (it == m_sessions.end() || !m_kernel || !m_kernel->intents().contains(intentName)) {
			result.insert(QStringLiteral("ok"), false);
			result.insert(QStringLiteral("error"), QStringLiteral("unknown session or intent"));
		} else {
			if (visible)
				it->hiddenIntents.remove(intentName);
			else
				it->hiddenIntents.insert(intentName);
			saveState();
			if (sessionId == m_sessionId)
				syncKernelHiddenIntents();
			result.insert(QStringLiteral("ok"), true);
		}
		if (m_host)
			m_host->CompleteCall(rpcId, QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
		return;
	}

	if (name == QStringLiteral("session/delete")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		QString sessionId = request.value(QStringLiteral("sessionId")).toString();
		if (sessionId.isEmpty())
			sessionId = args.value(QStringLiteral("sessionId")).toString();
		m_sessions.remove(sessionId);
		m_archivedSessionIds.remove(sessionId);
		QFile::remove(sessionLogPath(sessionId));
		if (sessionId == m_sessionId) {
			// 删除当前会话必须同时清掉模型历史；否则 UI 里删了，模型还记得。
			if (m_kernel) {
				if (m_kernel->running())
					m_kernel->cancel();
				m_kernel->session()->clear();
			}
			m_sessionId.clear();
			m_streamedThisTurn = false;
		}
		saveState();
		if (m_host)
			m_host->CompleteCall(rpcId, "{}");
		return;
	}

	// 上翻历史：原来恒回空页，于是前端一旦收束过行就永远翻不回更早的内容
	// （只能走"展开本地收束行"那条整表重建的兜底，滚动几何会错位）。
	// 现在和 DSH 同语义：按 beforeSeq 从本地账本切一页更早的记录。
	if (name == QStringLiteral("session/page")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		const QString sessionId = request.value(QStringLiteral("address")).toObject()
			.value(QStringLiteral("sessionId")).toString();
		QJsonObject result{
			{ QStringLiteral("records"), QJsonArray() },
			{ QStringLiteral("cursor"), 0 },
			{ QStringLiteral("hasMore"), false }
		};
		auto it = m_sessions.constFind(sessionId.isEmpty() ? m_sessionId : sessionId);
		if (it != m_sessions.constEnd()) {
			const QJsonObject turnWindow = request.value(QStringLiteral("turnWindow")).toObject();
			const EventPage page = sliceEventPage(it->events,
				request.value(QStringLiteral("throughSeq")).toInt(0),
				request.value(QStringLiteral("beforeSeq")).toInt(0),
				request.value(QStringLiteral("maxMessages")).toInt(0),
				turnWindow.value(QStringLiteral("minMessages")).toInt(0),
				turnWindow.value(QStringLiteral("minTurns")).toInt(0));
			result.insert(QStringLiteral("records"), page.records);
			result.insert(QStringLiteral("cursor"), page.cursor);
			result.insert(QStringLiteral("hasMore"), page.hasMore);
			qInfo().noquote() << "[UlinCore] session/page records=" << page.records.size()
				<< "hasMore=" << page.hasMore << "beforeSeq="
				<< request.value(QStringLiteral("beforeSeq")).toInt(0);
		}
		if (m_host)
			m_host->CompleteCall(rpcId, QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
		return;
	}

	if (name == QStringLiteral("commands/execute")) {
		const QString line = args.value(QStringLiteral("line")).toString().trimmed();
		QJsonObject result;
		if (!line.startsWith(QStringLiteral("/permission"))) {
			result = QJsonObject{
				{ QStringLiteral("result"), QJsonObject{
					{ QStringLiteral("kind"), QStringLiteral("error") },
					{ QStringLiteral("text"), QStringLiteral("unsupported command: %1").arg(line) }
				} }
			};
		} else {
			const QStringList parts = line.split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
			const QString preset = parts.size() == 2 ? parts.at(1) : QString();
			auto& settings = UlinCoreSettings::instance();
			if (preset == QStringLiteral("read-only")) {
				settings.setAllowWrites(false);
				settings.setAllowFullAccess(false);
			} else if (preset == QStringLiteral("workspace-write")) {
				settings.setAllowWrites(true);
				settings.setAllowFullAccess(false);
			} else if (preset == QStringLiteral("danger-full-access")) {
				settings.setAllowWrites(true);
				settings.setAllowFullAccess(true);
			} else {
				result = QJsonObject{
					{ QStringLiteral("result"), QJsonObject{
						{ QStringLiteral("kind"), QStringLiteral("error") },
						{ QStringLiteral("text"), QStringLiteral("unknown permission preset: %1").arg(preset) }
					} }
				};
				if (m_host)
					m_host->CompleteCall(rpcId, QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
				return;
			}
			settings.save();
			reloadSettings();
			result = QJsonObject{
				{ QStringLiteral("result"), QJsonObject{
					{ QStringLiteral("kind"), QStringLiteral("success") },
					{ QStringLiteral("text"), QStringLiteral("permission set to %1").arg(preset) }
				} }
			};
		}
		if (m_host)
			m_host->CompleteCall(rpcId, QJsonDocument(result).toJson(QJsonDocument::Compact).constData());
		return;
	}

	if (name == QStringLiteral("session/projections")) {
		auto& settings = UlinCoreSettings::instance();
		const QString preset = settings.allowFullAccess()
			? QStringLiteral("danger-full-access")
			: (settings.allowWrites() ? QStringLiteral("workspace-write") : QStringLiteral("read-only"));
		const QByteArray result = QJsonDocument(QJsonObject{
			{ QStringLiteral("values"), QJsonObject{
				{ QStringLiteral("permissions"), QJsonObject{
					{ QStringLiteral("currentValue"), preset }
				} }
			} }
		}).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (name == QStringLiteral("workspace/create")) {
		const QString path = args.value(QStringLiteral("request")).toObject()
			.value(QStringLiteral("path")).toString();
		const QString resolvedPath = path.isEmpty()
			? normalizedWorkspacePath(m_workspaceRoot.isEmpty() ? QDir::currentPath() : m_workspaceRoot)
			: normalizedWorkspacePath(path);

		// 同一个路径只能有一个工作区：否则每次启动/新建都可能再建一个同名分组。
		for (const WorkspaceRecord& existing : m_workspaces) {
			if (!resolvedPath.isEmpty()
				&& normalizedWorkspacePath(existing.path).compare(resolvedPath, Qt::CaseInsensitive) == 0) {
				const QJsonObject body{
					{ QStringLiteral("workspace"), QJsonObject{
						{ QStringLiteral("workspaceId"), existing.id },
						{ QStringLiteral("title"), existing.title },
						{ QStringLiteral("path"), existing.path },
						{ QStringLiteral("sessionIds"), QJsonArray() }
					} },
					{ QStringLiteral("created"), false }
				};
				if (m_host)
					m_host->CompleteCall(rpcId, QJsonDocument(body).toJson(QJsonDocument::Compact).constData());
				return;
			}
		}

		WorkspaceRecord workspace;
		workspace.id = QStringLiteral("ulincore-ws-")
			+ QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
		workspace.title = QDir(resolvedPath).dirName();
		if (workspace.title.isEmpty())
			workspace.title = QStringLiteral("ULin Core");
		workspace.path = resolvedPath;
		m_workspaces.insert(workspace.id, workspace);
		saveState();

		const QJsonObject body{
			{ QStringLiteral("workspace"), QJsonObject{
				{ QStringLiteral("workspaceId"), workspace.id },
				{ QStringLiteral("title"), workspace.title },
				{ QStringLiteral("path"), workspace.path },
				{ QStringLiteral("sessionIds"), QJsonArray() }
			} },
			{ QStringLiteral("created"), true }
		};
		const QByteArray result = QJsonDocument(body).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (name == QStringLiteral("workspace/delete")) {
		const QString workspaceId = args.value(QStringLiteral("request")).toObject()
			.value(QStringLiteral("workspaceId")).toString();
		m_workspaces.remove(workspaceId);
		saveState();

		// 前端工作区分组只认 workspace/follow 推来的帧，refreshSessions() 刻意不刷新分组。
		// 这里必须补一条 remove 增量帧，否则后端虽然删了，UI 上分组还挂着
		// （表现为"只归档了组内会话、工作区没删掉"）。
		if (m_main)
			m_main->HandleWorkspaceRemoved(workspaceId);
		if (m_host)
			m_host->CompleteCall(rpcId, "{}");
		return;
	}

	if (name == QStringLiteral("workspace/archiveSession")
		|| name == QStringLiteral("session/archive")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		QString sessionId = request.value(QStringLiteral("sessionId")).toString();
		if (sessionId.isEmpty())
			sessionId = args.value(QStringLiteral("sessionId")).toString();
		if (!sessionId.isEmpty()) {
			m_archivedSessionIds.insert(sessionId);
			if (sessionId == m_sessionId) {
				if (m_kernel) {
					if (m_kernel->running())
						m_kernel->cancel();
					m_kernel->session()->clear();
				}
				m_sessionId.clear();
				m_streamedThisTurn = false;
			}
			saveState();
		}
		const QByteArray result = QJsonDocument(QJsonObject{
			{ QStringLiteral("archivedSessionIds"), archivedSessionIdsJson() }
		}).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (name == QStringLiteral("workspace/unarchiveSession")) {
		const QJsonObject request = args.value(QStringLiteral("request")).toObject();
		QString sessionId = request.value(QStringLiteral("sessionId")).toString();
		if (sessionId.isEmpty())
			sessionId = args.value(QStringLiteral("sessionId")).toString();
		m_archivedSessionIds.remove(sessionId);
		saveState();
		const QByteArray result = QJsonDocument(QJsonObject{
			{ QStringLiteral("archivedSessionIds"), archivedSessionIdsJson() }
		}).toJson(QJsonDocument::Compact);
		if (m_host)
			m_host->CompleteCall(rpcId, result.constData());
		return;
	}

	if (m_host) {
		const QByteArray code = QByteArrayLiteral("ulincore-unsupported");
		const QByteArray message = QStringLiteral("ulincore backend does not implement %1 yet").arg(name).toUtf8();
		qWarning().noquote() << "[UlinCore] unsupported outbound:" << name;
		m_host->FailCall(rpcId, code.constData(), message.constData());
	}
}

void UlinCoreMasterAgent::forwardEvent(const QString& type, const QJsonObject& data)
{
	if (!m_main || m_sessionId.isEmpty())
		return;

	// 所有事件统一包成 session/event 帧，前端按 sessionId 过滤。
	const QJsonObject frame{
		{ QStringLiteral("payload"), QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("session/event") },
			{ QStringLiteral("sessionId"), m_sessionId },
			{ QStringLiteral("event"), QJsonObject{
				{ QStringLiteral("type"), type },
				{ QStringLiteral("data"), data }
			} }
		} }
	};
	m_main->ForwardMuxFrame(frame);
}

void UlinCoreMasterAgent::forwardText(const QString& text, const QString& thinking)
{
	// reasoning 与正文分成不同 chunk 类型下发，前端各自渲染。
	if (!thinking.isEmpty()) {
		forwardEvent(QStringLiteral("assistant/chunk"), QJsonObject{
			{ QStringLiteral("chunk"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("reasoning-delta") },
				{ QStringLiteral("text"), thinking }
			} }
		});
	}
	if (!text.isEmpty()) {
		forwardEvent(QStringLiteral("assistant/chunk"), QJsonObject{
			{ QStringLiteral("chunk"), QJsonObject{
				{ QStringLiteral("type"), QStringLiteral("text-delta") },
				{ QStringLiteral("text"), text }
			} }
		});
	}
}

void UlinCoreMasterAgent::forwardIntentFulfilment(const QString& name, const QJsonObject& arguments)
{
	forwardEvent(QStringLiteral("tool/call"), QJsonObject{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("arguments"), arguments }
	});
}

void UlinCoreMasterAgent::forwardIntentResult(const QString& content, bool ok)
{
	forwardEvent(QStringLiteral("tool/result"), QJsonObject{
		{ QStringLiteral("message"), content },
		{ QStringLiteral("ok"), ok }
	});
}

void UlinCoreMasterAgent::forwardFullMessage(const Message& message)
{
	const QJsonArray content = messageContent(message);
	if (content.isEmpty())
		return;

	forwardEvent(QStringLiteral("assistant/message"), QJsonObject{
		{ QStringLiteral("message"), QJsonObject{
			{ QStringLiteral("content"), content }
		} }
	});
}

QJsonArray UlinCoreMasterAgent::archivedSessionIdsJson() const
{
	QStringList ids = m_archivedSessionIds.values();
	ids.sort();
	QJsonArray out;
	for (const QString& id : ids)
		out.append(id);
	return out;
}
QJsonArray UlinCoreMasterAgent::messageContent(const Message& message) const
{
	QJsonArray content;
	if (!message.thinking.isEmpty()) {
		content.append(QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("reasoning") },
			{ QStringLiteral("text"), message.thinking }
		});
	}
	if (!message.text.isEmpty()) {
		content.append(QJsonObject{
			{ QStringLiteral("type"), QStringLiteral("text") },
			{ QStringLiteral("text"), message.text }
		});
	}
	return content;
}

QString UlinCoreMasterAgent::sessionLogPath(const QString& sessionId) const
{
	if (m_dataDir.isEmpty() || sessionId.isEmpty())
		return QString();
	return m_dataDir + QStringLiteral("/sessions/") + sessionId + QStringLiteral(".json");
}

void UlinCoreMasterAgent::loadSessionLog(SessionRecord& record) const
{
	const QString path = sessionLogPath(record.id);
	if (path.isEmpty())
		return;

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return;

	const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();

	// 事件日志只存 events 数组，nextSeq 由最大 seq 推回。
	record.events = root.value(QStringLiteral("events")).toArray();
	int maxSeq = 0;
	for (const QJsonValue& value : record.events)
		maxSeq = std::max(maxSeq, value.toObject().value(QStringLiteral("seq")).toInt());
	record.nextSeq = maxSeq + 1;
}

QJsonObject UlinCoreMasterAgent::usageProjectionValues() const
{
	auto it = m_sessions.constFind(m_sessionId);
	if (it == m_sessions.constEnd())
		return QJsonObject();

	int turns = 0;
	int steps = 0;
	qint64 llmMs = 0;
	qint64 inputTokens = 0;
	qint64 outputTokens = 0;
	qint64 turnStart = 0;
	for (const QJsonValue& value : it->events) {
		const QJsonObject event = value.toObject();
		const QString type = event.value(QStringLiteral("type")).toString();
		const qint64 time = static_cast<qint64>(event.value(QStringLiteral("time")).toDouble());
		if (type == QStringLiteral("turn/start")) {
			turnStart = time;
		} else if (type == QStringLiteral("turn/end")) {
			++turns;
			if (time > turnStart && turnStart > 0)
				llmMs += time - turnStart;
			const QJsonObject usage = event.value(QStringLiteral("usage")).toObject();
			inputTokens += static_cast<qint64>(usage.value(QStringLiteral("inputTokens")).toDouble());
			outputTokens += static_cast<qint64>(usage.value(QStringLiteral("outputTokens")).toDouble());
		} else if (type == QStringLiteral("tool/call")) {
			++steps;
		}
	}
	if (turns == 0)
		return QJsonObject();
	return QJsonObject{
		{ QStringLiteral("sessionStats"), QJsonObject{
			{ QStringLiteral("turns"), turns },
			{ QStringLiteral("steps"), steps },
			{ QStringLiteral("llmMs"), static_cast<double>(llmMs) }
		} },
		{ QStringLiteral("tokenUsage"), QJsonObject{
			{ QStringLiteral("uncachedInputTokens"), static_cast<double>(inputTokens) },
			{ QStringLiteral("cacheReadTokens"), 0 },
			{ QStringLiteral("cacheWriteTokens"), 0 },
			{ QStringLiteral("outputTokens"), static_cast<double>(outputTokens) }
		} }
	};
}

void UlinCoreMasterAgent::sendUsageProjections()
{
	if (!m_main || m_sessionId.isEmpty())
		return;
	const QJsonObject values = usageProjectionValues();
	if (values.isEmpty())
		return;
	auto it = m_sessions.constFind(m_sessionId);
	const int seq = it == m_sessions.constEnd() ? 0 : it->nextSeq - 1;
	m_main->HandleSessionProjections(m_sessionId, seq, values);
}
void UlinCoreMasterAgent::syncKernelHiddenIntents()
{
	if (!m_kernel)
		return;
	const auto it = m_sessions.constFind(m_sessionId);
	m_kernel->setHiddenIntents(it == m_sessions.constEnd() ? QSet<QString>() : it->hiddenIntents);
}

QJsonArray UlinCoreMasterAgent::intentListJson() const
{
	QJsonArray list;
	if (!m_kernel)
		return list;
	const auto sessionIt = m_sessions.constFind(m_sessionId);
	const QSet<QString> hidden = sessionIt == m_sessions.constEnd() ? QSet<QString>() : sessionIt->hiddenIntents;
	for (const Intent& intent : m_kernel->intents().all()) {
		if (intent.name == QStringLiteral("null"))
			continue;
		QJsonArray parameters;
		for (const IntentParameter& parameter : intent.parameters) {
			parameters.append(QJsonObject{
				{ QStringLiteral("name"), parameter.name },
				{ QStringLiteral("type"), parameter.type }
			});
		}
		QString kind = QStringLiteral("prompt");
		if (intent.hasNative())
			kind = QStringLiteral("native");
		else if (intent.hasChain())
			kind = QStringLiteral("chain");
		else if (intent.hasSkill())
			kind = QStringLiteral("skill");
		list.append(QJsonObject{
			{ QStringLiteral("name"), intent.name },
			{ QStringLiteral("description"), intent.description },
			{ QStringLiteral("executor"), intent.executor },
			{ QStringLiteral("kind"), kind },
			{ QStringLiteral("parameters"), parameters },
			{ QStringLiteral("hidden"), hidden.contains(intent.name) }
		});
	}
	return list;
}

void UlinCoreMasterAgent::rebuildKernelHistory(const QJsonArray& events)
{
	if (!m_kernel)
		return;

	// 持久化的是展示事件；模型历史需要单独重建，否则重启/切会话后会失忆。
	QList<Message> history;
	QString pendingAssistant;
	bool turnOpen = false;
	for (const QJsonValue& value : events) {
		const QJsonObject event = value.toObject();
		const QString type = event.value(QStringLiteral("type")).toString();
		if (type == QStringLiteral("turn/start")) {
			turnOpen = true;
			pendingAssistant.clear();
			continue;
		}
		if (type == QStringLiteral("turn/end")) {
			if (turnOpen && !pendingAssistant.isEmpty())
				history.append(Message::assistant(pendingAssistant));
			turnOpen = false;
			pendingAssistant.clear();
			continue;
		}
		if (type == QStringLiteral("user/message")) {
			if (hiddenUserEvent(event))
				continue;
			const QString text = eventPlainText(event);
			if (!text.isEmpty())
				history.append(Message::user(text));
			continue;
		}
		if (type == QStringLiteral("assistant/message")) {
			const QString text = eventPlainText(event);
			if (!text.isEmpty())
				pendingAssistant = text;
		}
	}

	m_kernel->session()->clear();
	for (const Message& message : history)
		m_kernel->session()->append(message);
	qInfo().noquote() << "[UlinCore] rebuilt model history messages=" << history.size();
}
void UlinCoreMasterAgent::saveSessionLog(const SessionRecord& record) const
{
	const QString path = sessionLogPath(record.id);
	if (path.isEmpty())
		return;

	// 事件日志按会话落到 <dataDir>/sessions/<sessionId>.json，索引另存 sessions.json。
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
		return;
	file.write(QJsonDocument(QJsonObject{
		{ QStringLiteral("id"), record.id },
		{ QStringLiteral("events"), record.events }
	}).toJson(QJsonDocument::Compact));
	file.commit();
}

void UlinCoreMasterAgent::appendSessionEvent(const QString& type, const QJsonObject& data)
{
	if (m_sessionId.isEmpty())
		return;
	auto it = m_sessions.find(m_sessionId);
	if (it == m_sessions.end())
		return;

	// 事件按 seq 单调递增追加，随后立即落盘。
	QJsonObject event = data;
	event.insert(QStringLiteral("type"), type);
	event.insert(QStringLiteral("seq"), it->nextSeq++);

	// 供历史回放计算 turn 耗时；旧事件没有该字段时按未知处理。
	event.insert(QStringLiteral("time"), QDateTime::currentMSecsSinceEpoch());
	it->events.append(event);
	it->updatedAt = QDateTime::currentMSecsSinceEpoch();
	saveSessionLog(*it);
}

void UlinCoreMasterAgent::loadState()
{
	m_sessions.clear();
	m_workspaces.clear();
	m_archivedSessionIds.clear();
	if (m_dataDir.isEmpty())
		return;

	QFile file(m_dataDir + QStringLiteral("/sessions.json"));
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();

	for (const QJsonValue& value : root.value(QStringLiteral("archivedSessionIds")).toArray()) {
		const QString id = value.toString();
		if (!id.isEmpty())
			m_archivedSessionIds.insert(id);
	}

	for (const QJsonValue& value : root.value(QStringLiteral("workspaces")).toArray()) {
		const QJsonObject object = value.toObject();
		WorkspaceRecord record;
		record.id = object.value(QStringLiteral("id")).toString();
		if (record.id.isEmpty())
			continue;
		record.title = object.value(QStringLiteral("title")).toString();
		record.path = object.value(QStringLiteral("path")).toString();
		m_workspaces.insert(record.id, record);
	}

	// 旧版本 workspace/create 不按路径复用，可能留下多个同路径工作区；加载时合并，
	// 并把会话重新挂到保留下来的那个 id 上。
	QHash<QString, QString> canonicalByPath;
	QHash<QString, QString> remap;
	for (auto it = m_workspaces.begin(); it != m_workspaces.end();) {
		const QString key = normalizedWorkspacePath(it->path);
		if (!key.isEmpty() && canonicalByPath.contains(key)) {
			remap.insert(it.key(), canonicalByPath.value(key));
			it = m_workspaces.erase(it);
			continue;
		}
		if (!key.isEmpty())
			canonicalByPath.insert(key, it.key());
		++it;
	}

	for (const QJsonValue& value : root.value(QStringLiteral("sessions")).toArray()) {
		const QJsonObject object = value.toObject();
		SessionRecord record;
		record.id = object.value(QStringLiteral("id")).toString();
		if (record.id.isEmpty())
			continue;
		record.title = object.value(QStringLiteral("title")).toString();
		record.workspaceId = object.value(QStringLiteral("workspaceId")).toString();
		record.cwd = object.value(QStringLiteral("cwd")).toString();
		record.createdAt = static_cast<qint64>(object.value(QStringLiteral("createdAt")).toDouble());
		record.updatedAt = static_cast<qint64>(object.value(QStringLiteral("updatedAt")).toDouble());
		for (const QJsonValue& hidden : object.value(QStringLiteral("hiddenIntentIds")).toArray()) {
			const QString intentName = hidden.toString();
			if (!intentName.isEmpty())
				record.hiddenIntents.insert(intentName);
		}
		if (remap.contains(record.workspaceId))
			record.workspaceId = remap.value(record.workspaceId);
		m_sessions.insert(record.id, record);
	}

	bool repaired = false;
	for (const SessionRecord& record : m_sessions)
		repaired = ensureWorkspaceForSession(record) || repaired;
	if (!remap.isEmpty() || repaired) {
		saveState();
		qInfo().noquote() << "[UlinCore] merged" << remap.size() << "duplicate workspaces";
	}

	qInfo().noquote() << "[UlinCore] loaded" << m_sessions.size()
		<< "sessions from" << m_dataDir;
}

void UlinCoreMasterAgent::saveState() const
{
	if (m_dataDir.isEmpty())
		return;

	// 索引只存工作区与会话元数据，事件正文在各自的日志里。
	QJsonArray workspaces;
	for (const WorkspaceRecord& workspace : m_workspaces) {
		workspaces.append(QJsonObject{
			{ QStringLiteral("id"), workspace.id },
			{ QStringLiteral("title"), workspace.title },
			{ QStringLiteral("path"), workspace.path }
		});
	}

	QJsonArray sessions;
	for (const SessionRecord& session : m_sessions) {
		sessions.append(QJsonObject{
			{ QStringLiteral("id"), session.id },
			{ QStringLiteral("title"), session.title },
			{ QStringLiteral("workspaceId"), session.workspaceId },
			{ QStringLiteral("cwd"), session.cwd },
			{ QStringLiteral("createdAt"), session.createdAt },
			{ QStringLiteral("updatedAt"), session.updatedAt },
			{ QStringLiteral("hiddenIntentIds"), [&session]() { QJsonArray ids; for (const QString& id : session.hiddenIntents) ids.append(id); return ids; }() }
		});
	}

	QSaveFile file(m_dataDir + QStringLiteral("/sessions.json"));
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text))
		return;
	file.write(QJsonDocument(QJsonObject{
		{ QStringLiteral("workspaces"), workspaces },
		{ QStringLiteral("sessions"), sessions },
		{ QStringLiteral("archivedSessionIds"), archivedSessionIdsJson() }
	}).toJson(QJsonDocument::Compact));
	file.commit();
}

bool UlinCoreMasterAgent::ensureWorkspaceForSession(const SessionRecord& record)
{
	if (record.workspaceId.isEmpty() || m_workspaces.contains(record.workspaceId))
		return false;

	// 旧账本/DSH 切过来的会话可能只带 workspaceId，没有对应 workspace 记录。
	// 会话栏按 workspace 分组时这种会话会找不到归属，补一条同 id 的工作区把它挂回去。
	WorkspaceRecord workspace;
	workspace.id = record.workspaceId;
	workspace.path = record.cwd.isEmpty()
		? (m_workspaceRoot.isEmpty() ? QDir::currentPath() : m_workspaceRoot)
		: record.cwd;
	workspace.title = QDir(workspace.path).dirName();
	if (workspace.title.isEmpty())
		workspace.title = QStringLiteral("ULin Core");
	m_workspaces.insert(workspace.id, workspace);
	qInfo().noquote() << "[UlinCore] repair workspace for session:" << record.id
		<< "workspace=" << workspace.id << "path=" << workspace.path;
	return true;
}
QString UlinCoreMasterAgent::createSessionRecord(const QString& workspaceId, const QString& cwd)
{
	SessionRecord record;
	record.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
	record.title = QStringLiteral("新会话");
	record.workspaceId = workspaceId;
	record.cwd = cwd;
	if (record.cwd.isEmpty() && m_workspaces.contains(workspaceId))
		record.cwd = m_workspaces.value(workspaceId).path;
	if (record.cwd.isEmpty())
		record.cwd = m_workspaceRoot.isEmpty() ? QDir::currentPath() : m_workspaceRoot;
	record.createdAt = record.updatedAt = QDateTime::currentMSecsSinceEpoch();
	ensureWorkspaceForSession(record);
	m_sessions.insert(record.id, record);

	// 新会话同时写索引与一条空事件日志。
	saveSessionLog(record);
	saveState();
	qInfo().noquote() << "[UlinCore] session created:" << record.id
		<< "workspace=" << (workspaceId.isEmpty() ? QStringLiteral("(none)") : workspaceId);
	return record.id;
}

QJsonObject UlinCoreMasterAgent::sessionListResult() const
{
	QList<SessionRecord> records = m_sessions.values();
	// 会话列表按 updatedAt 倒序，最近活动的排最前。
	std::sort(records.begin(), records.end(), [](const SessionRecord& a, const SessionRecord& b) {
		return a.updatedAt > b.updatedAt;
	});

	QJsonArray items;
	for (const SessionRecord& record : records) {
		items.append(QJsonObject{
			{ QStringLiteral("sessionId"), record.id },
			{ QStringLiteral("title"), record.title },
			{ QStringLiteral("workspaceId"), record.workspaceId },
			{ QStringLiteral("cwd"), record.cwd },
			{ QStringLiteral("createdAt"), record.createdAt },
			{ QStringLiteral("updatedAt"), record.updatedAt },
			{ QStringLiteral("running"), false }
		});
	}
	qDebug().noquote() << "[UlinCore] session list items=" << items.size();
	return QJsonObject{ { QStringLiteral("items"), items } };
}

void UlinCoreMasterAgent::forwardWorkspaceSnapshot()
{
	if (!m_main)
		return;

	// workspace/follow 打开时先推一份完整工作区快照。
	QJsonArray items;
	for (const WorkspaceRecord& workspace : m_workspaces) {
		// sessionIds 是归属账：重启后 UI 靠它把会话挂回分组，不能留空。
		QJsonArray sessionIds;
		for (const SessionRecord& session : m_sessions) {
			if (session.workspaceId == workspace.id)
				sessionIds.append(session.id);
		}
		items.append(QJsonObject{
			{ QStringLiteral("workspaceId"), workspace.id },
			{ QStringLiteral("title"), workspace.title },
			{ QStringLiteral("path"), workspace.path },
			{ QStringLiteral("sessionIds"), sessionIds }
		});
	}
	qDebug().noquote() << "[UlinCore] workspace snapshot items=" << items.size();
	m_main->HandleWorkspaceSnapshot(items, archivedSessionIdsJson());
}
} // namespace UlinCore
