// 见 PluginMarketController.h：插件市场数据面。
// 本文件在 common/**（领域层）：**不 include core/**、不碰 qmlbridge/**。"装完市场包重启内置服务端"
// 是宿主行为，只发 serverRestartRequested()，由 qmlbridge/QmlBridge 接住调 ClientRuntime::restartServer()。

#include <QCoreApplication>
#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include "common/agent/dsh/pluginmarket/PluginMarketController.h"

#include "common/appearance/TranslationManager.h"
#include "common/agent/dsh/pluginmarket/PluginMarketClient.h"
#include "common/agent/dsh/pluginmarket/PluginMarketInstaller.h"
#include "common/agent/dsh/pluginmarket/PluginMarketProgress.h"
#include "common/agent/dsh/DshApiClient.h"

#include <QCoreApplication>
#include <QJsonArray>
#include <QJsonValue>
#include <QTimer>
#include <QVariantMap>

namespace
{
QString taskActionLabel(const QString& action)
{
	if (action == QLatin1String("install"))
		return qtTrId("plugin_install_action");
	if (action == QLatin1String("update"))
		return qtTrId("plugin_update_action");
	if (action == QLatin1String("uninstall"))
		return qtTrId("plugin_uninstall_action");
	if (action == QLatin1String("market"))
		return qtTrId("plugin_market_title");
	if (action == QLatin1String("approve"))
		return qtTrId("plugin_task_approve");
	if (action == QLatin1String("restart"))
		return qtTrId("plugin_restart_server");
	return action;
}

QString taskStateLabel(const QString& state)
{
	if (state == QLatin1String("running"))
		return qtTrId("plugin_task_state_running");
	if (state == QLatin1String("blocked"))
		return qtTrId("plugin_task_state_blocked");
	if (state == QLatin1String("ok"))
		return qtTrId("plugin_task_state_ok");
	if (state == QLatin1String("failed"))
		return qtTrId("plugin_task_state_failed");
	return state;
}
}

PluginMarketController::PluginMarketController(DshApiClient* api, QObject* parent)
	: QObject(parent)
	, m_api(api)
	, m_client(new PluginMarketClient(this))
	, m_installer(new PluginMarketInstaller(this))
{
	connect(m_client, &PluginMarketClient::registryLoaded, this,
		[this](const QJsonArray& plugins, const QString& source) {
			// 已经有快照了、这次回来的又是快照 ⇒ 内容一样，别重建列表（否则 4 秒后白解析一遍
			// 839 条、还可能闪一下）。只有拿到**非快照**（实时/缓存）才替换。
			if (source == QLatin1String("snapshot") && !m_all.isEmpty() && m_haveRegistry) {
				qInfo().noquote() << "[Market] 后台回来的仍是快照，内容一致 ⇒ 不动列表";
				return;
			}

			m_all = PluginMarketModel::parsePlugins(plugins);
			m_haveRegistry = true;   // 之后打开市场直接用这份，不再重取（见 openPage）
			setBusy(false);

			if (source == QLatin1String("snapshot"))   // 三种来源的文案保持一致（快照 / 缓存 / 实时）
				setStatus(m_installing ? qtTrId("plugin_installing_market") : qtTrId("plugin_loading"));
			else if (source == QLatin1String("cache"))
				setStatus(qtTrId("plugin_loaded_cached_fmt").arg(m_all.size()));
			else
				setStatus(qtTrId("plugin_loaded_fmt").arg(m_all.size()));

			rebuild();
		});

	connect(m_client, &PluginMarketClient::registryFailed, this,
		[this](const QString& error, int status) {
			setBusy(false);

			// 401 = 宿主还没完成 DSH 登录握手（装完市场引擎重启后必然发生一次）。
			// 这时不该报错：等 cookie 到手后自动重来几次即可（用户手动重开面板能好，说明就是这个原因）。
			if (status == 401) {
			    static int sAuthRetries = 0;
			    if (++sAuthRetries <= 8) {
			        setStatus(qtTrId("market_logging_in"));
			        QTimer::singleShot(1200, this, [this] { refresh(); });
			        return;
			    }
			    sAuthRetries = 0;
			}
			setStatus(qtTrId("plugin_load_failed_fmt").arg(error));
			if (status == 404 && !m_marketInstallTried)   // 404 = /dsh-market/* 不存在 ⇒ 市场包没装：自动安装
			{
				m_marketInstallTried = true;
				startMarketInstall();
			}
			else if (status == 404)
			{
				// 已经试过装市场包仍是 404 ⇒ 引擎确实没有这个端点。别再重试：否则 refresh() 会把
				// 状态打回 plugin_loading（"正在等待最新数据"），界面看起来永远在等。
				setStatus(m_installing ? qtTrId("plugin_installing_market") : qtTrId("plugin_loading"));
			}
		});

	connect(m_installer, &PluginMarketInstaller::installStarted, this, [this] {
		m_installing = true;
		m_installStartedAtMs = QDateTime::currentMSecsSinceEpoch();
		m_installLog.clear();
		m_installStatus = qtTrId("plugin_installing_market");
		beginTask(QStringLiteral("market"), QStringLiteral("dshmarket"), QString());
		setProgress(true, -1.0, m_installStatus, 0, false);
		qInfo().noquote() << "[Plugins] 市场包缺失，开始自动安装";
		emit installChanged();
	});

	connect(m_installer, &PluginMarketInstaller::installOutput, this, [this](const QString& line) {
		m_installLog.append(line);
		while (m_installLog.size() > 40)   // 只留最近 40 行，够排障
			m_installLog.removeFirst();
		m_installStatus = line;
		const int seconds = static_cast<int>(qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - m_installStartedAtMs) / 1000);
		setProgress(true, MarketProgress::percentFromPnpmLine(line), line, seconds, false);
		for (const QVariant& row : m_installTasks) {
			const QVariantMap task = row.toMap();
			if (task.value(QStringLiteral("action")).toString() == QLatin1String("market")
				&& task.value(QStringLiteral("state")).toString() == QLatin1String("running")) {
				updateTask(task.value(QStringLiteral("id")).toString(), QStringLiteral("running"), line, true, line);
				break;
			}
		}
		emit installChanged();
	});

	connect(m_installer, &PluginMarketInstaller::installFinished, this, [this](bool ok) {
		m_installing = false;
		setBusy(false);
		m_installStatus = ok ? qtTrId("plugin_install_done_restarting") : qtTrId("plugin_install_failed");
		setProgress(false, -1.0, QString(), 0, false);
		updateProgressPolling();
		for (const QVariant& row : m_installTasks) {
			const QVariantMap task = row.toMap();
			if (task.value(QStringLiteral("action")).toString() == QLatin1String("market")
				&& task.value(QStringLiteral("state")).toString() == QLatin1String("running")) {
				updateTask(task.value(QStringLiteral("id")).toString(), ok ? QStringLiteral("ok") : QStringLiteral("failed"), m_installStatus);
				break;
			}
		}
		emit installChanged();

		if (!ok)
			return;   // 安装失败：不重启服务端、不重试拉数据

		// 装完必须重启内置服务端，新插件才会被加载；稍后自动重试拉市场数据。
		// 重启本身是宿主行为：这里只发信号（接线层同步接住 ⇒ 与原 m_server->restart() 同时机）。
		emit serverRestartRequested();
	QTimer::singleShot(1800, this, [this] { if (!m_haveRegistry) refresh(); });
	});

	connect(m_client, &PluginMarketClient::installedLoaded, this,
		[this](const QJsonObject& installed) {
			m_installed = installed;
			rebuild();
		});

	connect(m_client, &PluginMarketClient::operationCompleted, this,
		[this](const QString& path) {
			qInfo().noquote() << "[Plugins] 操作完成:" << path;
			setBusy(false);
			setStatus(qtTrId("market_done"));
			finishTaskForPath(path, true);
			if (path == PluginMarketClient::installPath() || path == PluginMarketClient::updatePath()
				|| path == PluginMarketClient::uninstallPath()) {
				if (m_blockedBuilds.isEmpty()) {
					m_pendingInstallUrl.clear();
					m_pendingUpdateName.clear();
				}
				refresh();
			}
		});

	connect(m_client, &PluginMarketClient::operationFailed, this,
		[this](const QString& path, const QString& error, int) {
			setBusy(false);
			finishTaskForPath(path, false, error);
			qWarning().noquote() << "[Plugins] 操作失败:" << path << error;

			// 构建脚本被拦截时保留 buildsBlocked 的提示，不要被通用错误盖掉。
			if (m_blockedBuilds.isEmpty())
				setStatus(qtTrId("plugin_action_failed_fmt").arg(error));
		});

	connect(m_client, &PluginMarketClient::buildsBlocked, this,
		[this](const QStringList& packages) {
			m_blockedBuilds = packages;
			const QString message = qtTrId("plugin_build_scripts_blocked_fmt").arg(packages.join(QStringLiteral(", ")));
			for (int i = 0; i < m_installTasks.size(); ++i) {
				QVariantMap task = m_installTasks.at(i).toMap();
				if (task.value(QStringLiteral("state")).toString() == QLatin1String("running")) {
					task.insert(QStringLiteral("state"), QStringLiteral("blocked"));
					task.insert(QStringLiteral("message"), message);
					m_installTasks[i] = task;
					break;
				}
			}
			recountActiveTasks();
			emit blockedBuildsChanged();
			setBusy(false);
			setStatus(message);
		});

	connect(m_client, &PluginMarketClient::buildsApproved, this,
		[this](const QStringList&) {
			m_blockedBuilds.clear();
			emit blockedBuildsChanged();
			setBusy(true);
			if (!m_pendingInstallUrl.isEmpty()) {
				const QString url = m_pendingInstallUrl;
				beginTask(QStringLiteral("install"), url.section(QLatin1Char('/'), -1), url);   // 重试另起新任务，旧任务保留 blocked 历史
				setStatus(qtTrId("plugin_action_submitted"));
				m_client->installPlugin(url);
			}
			else if (!m_pendingUpdateName.isEmpty()) {
				const QString name = m_pendingUpdateName;
				beginTask(QStringLiteral("update"), name, QString());
				setStatus(qtTrId("plugin_action_submitted"));
				m_client->updatePlugin(name);
			}
			else {
				setBusy(false);
				setStatus(qtTrId("plugin_approve_builds_done"));
				refresh();
			}
		});

	updateBaseUrl();

	// 进度轮询：只在"有进行中任务"时跑（见 updateProgressPolling），700ms 一次 /dsh-market/status。
	// 市场包自动安装期间不轮询（那个阶段 /dsh-market/* 还不存在），进度直接取 pnpm 输出行。
	m_progressTimer = new QTimer(this);
	m_progressTimer->setInterval(700);
	connect(m_progressTimer, &QTimer::timeout, this, [this] { m_client->fetchStatus(); });
	connect(m_client, &PluginMarketClient::statusLoaded, this, &PluginMarketController::applyMarketStatus);

	m_taskClock = new QTimer(this);
	m_taskClock->setInterval(1000);
	connect(m_taskClock, &QTimer::timeout, this, [this]() {
		if (m_activeTaskCount > 0)
			emit installChanged();
		else
			m_taskClock->stop();
	});
	connect(&TranslationNotifier::instance(), &TranslationNotifier::languageChanged, this, [this]() {
		emit installChanged();
	});
}

QVariantList PluginMarketController::installTasks() const
{
	QVariantList rows;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	for (const QVariant& value : m_installTasks) {
		QVariantMap task = value.toMap();
		const QString state = task.value(QStringLiteral("state")).toString();
		task.insert(QStringLiteral("actionLabel"), taskActionLabel(task.value(QStringLiteral("action")).toString()));
		task.insert(QStringLiteral("stateLabel"), taskStateLabel(state));
		QString elapsed;
		if (state == QLatin1String("running")) {
			const qint64 started = task.value(QStringLiteral("startedAt")).toLongLong();
			elapsed = QString::number(qMax<qint64>(0, (now - started) / 1000)) + QLatin1Char('s');
		}
		task.insert(QStringLiteral("elapsedText"), elapsed);
		rows.append(task);
	}
	return rows;
}

void PluginMarketController::startMarketInstall()
{
	if (!m_installer || m_installing)
		return;

	if (!m_installer->ensureInstalled(QCoreApplication::applicationDirPath()))   // 市场包已存在或安装进行中时返回 false
		return;

	setBusy(true);
}

void PluginMarketController::beginTask(const QString& action, const QString& name, const QString& url)
{
	m_lastLoggedPhase.clear();
	m_lastLoggedPercent10 = -1;
	m_lastLoggedStageText.clear();
	QVariantMap task;
	const QString id = action + QLatin1Char('-') + QString::number(++m_taskSeq);
	task.insert(QStringLiteral("id"), id);
	task.insert(QStringLiteral("action"), action);
	task.insert(QStringLiteral("name"), name.isEmpty() ? url : name);
	task.insert(QStringLiteral("url"), url);
	task.insert(QStringLiteral("state"), QStringLiteral("running"));
	task.insert(QStringLiteral("message"), qtTrId("market_submitted"));
	task.insert(QStringLiteral("startedAt"), QDateTime::currentMSecsSinceEpoch());
	task.insert(QStringLiteral("log"), QStringList());
	m_installTasks.prepend(task);
	while (m_installTasks.size() > 20)
		m_installTasks.removeLast();
	++m_activeTaskCount;
	if (m_taskClock && !m_taskClock->isActive())
		m_taskClock->start();
	emit installChanged();
	updateProgressPolling();
}

void PluginMarketController::updateTask(const QString& id, const QString& state, const QString& message, bool appendLog, const QString& logLine)
{
	if (id.isEmpty())
		return;
	for (int i = 0; i < m_installTasks.size(); ++i) {
		QVariantMap task = m_installTasks.at(i).toMap();
		if (task.value(QStringLiteral("id")).toString() != id)
			continue;
		task.insert(QStringLiteral("state"), state);
		if (!message.isEmpty())
			task.insert(QStringLiteral("message"), message);
		if (appendLog && !logLine.isEmpty()) {
			QStringList log = task.value(QStringLiteral("log")).toStringList();
			log.append(logLine);
			while (log.size() > 20)
				log.removeFirst();
			task.insert(QStringLiteral("log"), log);
		}
		m_installTasks[i] = task;
		recountActiveTasks();
		return;
	}
}

QString PluginMarketController::activeTaskIdForPath(const QString& path) const
{
	QString action;
	if (path == PluginMarketClient::installPath())
		action = QStringLiteral("install");
	else if (path == PluginMarketClient::updatePath())
		action = QStringLiteral("update");
	else if (path == PluginMarketClient::uninstallPath())
		action = QStringLiteral("uninstall");
	else if (path == PluginMarketClient::restartPath())
		action = QStringLiteral("restart");
	else if (path == PluginMarketClient::approveBuildsPath())
		action = QStringLiteral("approve");
	if (action.isEmpty())
		return QString();
	for (const QVariant& row : m_installTasks) {
		const QVariantMap task = row.toMap();
		if (task.value(QStringLiteral("action")).toString() == action
			&& task.value(QStringLiteral("state")).toString() == QLatin1String("running"))
			return task.value(QStringLiteral("id")).toString();
	}
	return QString();
}

void PluginMarketController::recountActiveTasks()
{
	int active = 0;
	for (const QVariant& row : m_installTasks) {
		if (row.toMap().value(QStringLiteral("state")).toString() == QLatin1String("running"))
			++active;
	}
	m_activeTaskCount = active;
	if (m_taskClock) {
		if (active > 0 && !m_taskClock->isActive())
			m_taskClock->start();
		else if (active == 0)
			m_taskClock->stop();
	}
	emit installChanged();
	updateProgressPolling();
}

void PluginMarketController::finishTaskForPath(const QString& path, bool ok, const QString& message)
{
	const QString id = activeTaskIdForPath(path);
	if (id.isEmpty())
		return;
	updateTask(id, ok ? QStringLiteral("ok") : QStringLiteral("failed"),
		message.isEmpty() ? (ok ? qtTrId("plugin_task_state_ok") : qtTrId("plugin_task_state_failed")) : message);
}

void PluginMarketController::updateBaseUrl() {
	if (m_api) {
		m_client->setBaseUrl(m_api->baseUrl());
		m_client->setNetworkAccessManager(m_api->networkAccessManager());   // 关键：复用同一个 NAM ⇒ 带上宿主完成 launch token 握手后得到的鉴权 cookie
		m_client->setAuthToken(m_api->launchToken());   // 引擎认宿主靠 ?token=（新版市场 401 时必需）
		static int sAuthRetry = 0;
		if (m_api && !m_api->authenticated() && ++sAuthRetry <= 25) { QTimer::singleShot(400, this, [this] { refresh(); }); return; }
		if (m_api && m_api->authenticated()) sAuthRetry = 0;
	}
}

void PluginMarketController::setBusy(bool busy)
{
	if (m_busy == busy)
		return;

	m_busy = busy;
	emit busyChanged();
	updateProgressPolling();
}

void PluginMarketController::setStatus(const QString& text)
{
	if (m_status == text)
		return;

	m_status = text;
	emit statusChanged();
}

void PluginMarketController::setProgress(bool active, double percent, const QString& text, int seconds, bool cancelling, int stage)
{
	const double bounded = percent >= 0.0 ? qBound(0.0, percent, 100.0) : -1.0;
	if (m_progressActive == active
		&& qFuzzyCompare(m_progressPercent + 2.0, bounded + 2.0)
		&& m_progressText == text
		&& m_progressSeconds == seconds
		&& m_progressCancelling == cancelling
		&& m_progressStage == stage)
		return;

	m_progressActive = active;
	m_progressPercent = bounded;
	m_progressText = text;
	m_progressSeconds = seconds;
	m_progressCancelling = cancelling;
	m_progressStage = stage;
	emit progressChanged();
}

void PluginMarketController::applyMarketStatus(const QJsonObject& status)
{
	if (m_installing)   // 市场包自动安装阶段 /dsh-market/* 还不存在，进度由 pnpm 输出行给
		return;

	const MarketProgress::View view = MarketProgress::interpretStatus(status, m_installStatus);
	if (!view.active) {
		m_lastLoggedPhase.clear();
		m_lastLoggedPercent10 = -1;

		// 没有活动状态：任务都已结束 ⇒ 收起进度；任务还在（终态轮询滞后一拍）⇒ 保持现状，别闪回。
		if (m_activeTaskCount == 0)
			setProgress(false, -1.0, QString(), 0, false);
		else if (!m_progressActive) {
			// pnpm 还没开始（市场自己在解析/下载 GitHub 直连包）：/status 没有任何进度字段，
			// 但市场自己的 log.ndjson 会写"正在下载哪个目标"——用它当真实阶段文案，别只写"正在处理…"。
			QString text = marketLogStageText();
			if (text.isEmpty())
				text = m_installStatus.isEmpty() ? qtTrId("plugin_processing") : m_installStatus;
			if (text != m_lastLoggedStageText) {
				m_lastLoggedStageText = text;
				qInfo().noquote() << "[Plugins] 市场阶段(无百分比):" << text
					<< "| 已耗时" << activeTaskElapsedSeconds() << "s";
			}
			setProgress(true, -1.0, text, activeTaskElapsedSeconds(), false);
		}
		return;
	}

	setProgress(true, view.percent, view.text, view.seconds, view.cancelling, view.stage);

	// 阶段或百分比档（每 10%）变化才记一行：既方便排障确认"这些数字是服务端给的真值"，
	// 又不会 700ms 刷一条日志。
	const int bucket = view.percent >= 0.0 ? static_cast<int>(view.percent / 10.0) : -1;
	if (view.phase != m_lastLoggedPhase || bucket != m_lastLoggedPercent10) {
		m_lastLoggedPhase = view.phase;
		m_lastLoggedPercent10 = bucket;
		qInfo().noquote() << "[Plugins] 市场进度:" << view.text
			<< "| phase=" << (view.phase.isEmpty() ? QStringLiteral("-") : view.phase)
			<< "percent=" << (view.percent >= 0.0 ? QString::number(qRound(view.percent)) : QStringLiteral("-"))
			<< "downloaded=" << view.downloaded << "size=" << view.size;
	}
}

void PluginMarketController::updateProgressPolling()
{
	if (!m_progressTimer)   // 构造早期（连接已挂、定时器还没建）可能被 setBusy 调到
		return;

	// 只在"确实有操作在跑"且不是市场包自动安装时轮询：刷新列表（busy）没有任务，不该白轮询。
	const bool need = m_activeTaskCount > 0 && !m_installing;

	if (need) {
		if (!m_progressTimer->isActive()) {
			m_progressTimer->start();
			qInfo().noquote() << "[Plugins] 开始轮询 /dsh-market/status 取进度";
			m_client->fetchStatus();   // 先取一次，别让首个 700ms 空着
		}
		return;
	}

	if (m_progressTimer->isActive()) {
		m_progressTimer->stop();
		qInfo().noquote() << "[Plugins] 操作结束，停止轮询市场进度";
		m_client->fetchStatus();   // 收尾再取一次：刚好在轮询间隔内完成时也能把真实终态读回来
	}
	if (!m_installing && m_activeTaskCount == 0 && m_progressActive)
		setProgress(false, -1.0, QString(), 0, false);
}

QString PluginMarketController::marketLogStageText() const
{
	// 市场包的操作日志：<exe>/resources/server/harness/profiles/web/.dsh-market/log.ndjson
	// 每行 { at, level, event, detail }。最近一条就是当前真实阶段（含网络重试告警）。
	const QString path = QCoreApplication::applicationDirPath()
		+ QStringLiteral("/resources/server/harness/profiles/web/.dsh-market/log.ndjson");
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return QString();
	const QByteArray raw = file.readAll();
	file.close();

	// 只看本次操作开始之后的日志：log.ndjson 是追加的，上一次失败的记录还躺在文件里，
	// 不按时间过滤就会把"上次的错误"当成本次当前阶段（真机联调时踩过）。
	qint64 earliest = 0;
	for (const QVariant& row : m_installTasks) {
		const QVariantMap task = row.toMap();
		if (task.value(QStringLiteral("state")).toString() != QLatin1String("running"))
			continue;
		const qint64 startedAt = static_cast<qint64>(task.value(QStringLiteral("startedAt")).toDouble());
		if (startedAt > 0 && (earliest == 0 || startedAt < earliest))
			earliest = startedAt;
	}
	if (earliest <= 0)
		return QString();
	const QList<QByteArray> lines = raw.split('\n');
	int scanned = 0;
	for (int i = lines.size() - 1; i >= 0 && scanned < 8; --i) {
		const QByteArray line = lines.at(i).trimmed();
		if (line.isEmpty())
			continue;
		++scanned;
		const QJsonObject object = QJsonDocument::fromJson(line).object();
		const QDateTime when = QDateTime::fromString(object.value(QStringLiteral("at")).toString(), Qt::ISODate);
		if (when.isValid() && when.toMSecsSinceEpoch() < earliest)
			continue;   // 上一条操作的旧记录
		QString detail = object.value(QStringLiteral("detail")).toString().trimmed();
		if (detail.isEmpty())
			continue;
		if (detail.size() > 120)
			detail = detail.left(117) + QStringLiteral("…");
		if (object.value(QStringLiteral("level")).toString() == QLatin1String("warn"))
			detail.prepend(qtTrId("plugin_retry_waiting") + QStringLiteral(" · "));
		else if (object.value(QStringLiteral("level")).toString() == QLatin1String("error"))
			detail.prepend(qtTrId("plugin_task_state_failed") + QStringLiteral(" · "));
		return detail;
	}
	return QString();
}

int PluginMarketController::activeTaskElapsedSeconds() const
{
	qint64 earliest = 0;
	for (const QVariant& row : m_installTasks) {
		const QVariantMap task = row.toMap();
		if (task.value(QStringLiteral("state")).toString() != QLatin1String("running"))
			continue;
		const qint64 startedAt = static_cast<qint64>(task.value(QStringLiteral("startedAt")).toDouble());
		if (startedAt > 0 && (earliest == 0 || startedAt < earliest))
			earliest = startedAt;
	}
	if (earliest <= 0)
		return 0;
	return static_cast<int>(qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - earliest) / 1000);
}

QString PluginMarketController::pageLabel() const
{
	return qtTrId("plugin_page_fmt").arg(m_page + 1).arg(m_pageCount);   // plugin_page_fmt = "第 %1 / %2 页"
}

void PluginMarketController::openPage()
{
	if (m_open)
		return;

	m_open = true;
	emit openChanged();

	// 打开时不无条件 refresh()：启动后 1.8 秒已预热过一次，重复请求会让列表整体 reset；
	// 有数据直接用缓存，只有尚未取到过时才请求。数据到达后由 registryLoaded 整体替换并更新状态。
	if (!m_all.isEmpty()) {
		setBusy(false);
		setStatus(m_installing ? qtTrId("plugin_installing_market") : qtTrId("plugin_loading"));
	}
	else {
		loadLocalSnapshot();
	}
	refresh();
}

void PluginMarketController::closePage()
{
	if (!m_open)
		return;

	m_open = false;
	emit openChanged();
}

void PluginMarketController::setTab(int tab)
{
	const int bounded = qBound(0, tab, 1);
	if (m_tab == bounded)
		return;

	m_tab = bounded;
	emit viewChanged();
}

void PluginMarketController::setSearch(const QString& keyword)
{
	if (m_search == keyword)
		return;

	m_search = keyword;
	m_page = 0;   // 搜索词变化回到第 0 页
	rebuild();
}

void PluginMarketController::refresh()
{
	// refresh: 重新取 token —— 引擎每次重启都会换 launch token（例如装完市场那次重启），
	// 构造时缓存的旧 token 会一直 401 host requires authentication。
	if (m_api)
		m_client->setAuthToken(m_api->launchToken());
	updateBaseUrl();
	setBusy(true);
	setStatus(qtTrId("plugin_loading"));
	m_client->fetchRegistry();
	m_client->fetchInstalled();
}

void PluginMarketController::prevPage()
{
	if (!canPrev())
		return;

	--m_page;
	rebuild();
}

void PluginMarketController::nextPage()
{
	if (!canNext())
		return;

	++m_page;
	rebuild();
}

void PluginMarketController::install(const QString& url)
{
	if (url.isEmpty())
		return;

	m_pendingInstallUrl = url;
	m_pendingUpdateName.clear();
	if (!m_blockedBuilds.isEmpty()) {
		m_blockedBuilds.clear();
		emit blockedBuildsChanged();
	}
	beginTask(QStringLiteral("install"), url.section(QLatin1Char('/'), -1), url);
	setBusy(true);
	setStatus(qtTrId("market_installing"));
	m_client->installPlugin(url);
}

void PluginMarketController::update(const QString& name)
{
	if (name.isEmpty())
		return;

	m_pendingUpdateName = name;
	m_pendingInstallUrl.clear();
	if (!m_blockedBuilds.isEmpty()) {
		m_blockedBuilds.clear();
		emit blockedBuildsChanged();
	}
	beginTask(QStringLiteral("update"), name, QString());
	setBusy(true);
	setStatus(qtTrId("market_updating"));
	m_client->updatePlugin(name);
}

void PluginMarketController::uninstall(const QString& name)
{
	if (name.isEmpty())
		return;

	m_pendingInstallUrl.clear();
	m_pendingUpdateName.clear();
	beginTask(QStringLiteral("uninstall"), name, QString());
	setBusy(true);
	setStatus(qtTrId("market_uninstalling"));
	m_client->uninstallPlugin(name);
}

void PluginMarketController::restartServer()
{
	beginTask(QStringLiteral("restart"), qtTrId("plugin_task_target_server"), QString());
	setBusy(true);
	setStatus(qtTrId("market_restarting"));
	m_client->restartServer();
}

void PluginMarketController::approveBuilds()
{
	if (m_blockedBuilds.isEmpty())
		return;

	beginTask(QStringLiteral("approve"), qtTrId("plugin_task_target_allow_builds"), QString());
	setBusy(true);
	setStatus(qtTrId("plugin_approving_builds"));
	m_client->approveBuilds(m_blockedBuilds);
}

bool PluginMarketController::loadLocalSnapshot()
{
	// 快照随插件包发布在 resources/server/harness/profiles/web/node_modules/dshmarket/data/
	// （顶层是 { name, count, categories, plugins: [...] }，与 registry 接口的 registry.plugins 不同）。
	const QString appDir = QCoreApplication::applicationDirPath();
	const QStringList candidates = {
		appDir + QStringLiteral("/resources/server/harness/profiles/web/node_modules/dshmarket/data/registry-snapshot.json"),
		appDir + QStringLiteral("/resources/server/node_modules/dshmarket/data/registry-snapshot.json"),
		appDir + QStringLiteral("/../misc/ReleaseBuild/bin/resources/server/harness/profiles/web/node_modules/dshmarket/data/registry-snapshot.json"),
	};

	for (const QString& path : candidates)
	{
		QFile file(path);
		if (!file.open(QIODevice::ReadOnly))
			continue;
		const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
		if (!doc.isObject())
			continue;
		const QJsonArray plugins = doc.object().value(QStringLiteral("plugins")).toArray();
		if (plugins.isEmpty())
			continue;

		m_all = PluginMarketModel::parsePlugins(plugins);
		m_haveRegistry = true;
		setBusy(false);
		setStatus(m_installing ? qtTrId("plugin_installing_market") : qtTrId("plugin_loading"));   // 快照 ⇒ 离线
		rebuild();
		qInfo().noquote() << "[Market] 先读本地快照" << m_all.size() << "个插件 ·" << path;
		return true;
	}
	return false;
}

void PluginMarketController::rebuild()
{
	m_filtered = PluginMarketModel::filter(m_all, m_search);   // 市场列表：过滤 + 分页（都在 PluginMarketModel 里）
	const PluginMarketModel::Page page = PluginMarketModel::paginate(m_filtered.size(), kPageSize, m_page);
	m_page = page.index;
	m_pageCount = page.count;

	QVariantList market;
	for (int i = page.begin; i < page.end; ++i) {
		const MarketPlugin& plugin = m_filtered.at(i);
		QVariantMap row;
		row.insert(QStringLiteral("name"), plugin.name);
		row.insert(QStringLiteral("category"), plugin.category);
		row.insert(QStringLiteral("url"), plugin.url);
		row.insert(QStringLiteral("description"), plugin.displayDescription());   // 中文优先、回落英文（PluginMarketModel::displayDescription）
		market.append(row);
	}
	m_marketItems = market;

	QVariantList installed;  // 已安装列表：name -> version
	for (auto it = m_installed.constBegin(); it != m_installed.constEnd(); ++it) {
		QVariantMap row;
		row.insert(QStringLiteral("name"), it.key());
		row.insert(QStringLiteral("version"), it.value().toString());
		installed.append(row);
	}
	m_installedItems = installed;

	emit viewChanged();
}
