#include "core/ServerManager.h"
#include "common/util/ConnectionManager.h"
#include "ExtensionSystem/ExtensionRegistry.h"
#include "common/settings/SettingsStore.h"
#include "common/agent/dsh/pluginmarket/BuiltinMarker.h"
#include "common/agent/dsh/pluginmarket/PnpmStore.h"
#include "common/util/Process.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QPair>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrlQuery>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#ifdef Q_OS_LINUX
#  include <signal.h>
#  include <sys/prctl.h>
#  include <unistd.h>
#endif

namespace
{
	QUrl usableServerUrl(const QString& text)   // 合法才算数：必须能解析且带 host，否则退回空 QUrl 交给调用方走内置服务端
	{
		const QUrl url(text);
		return url.isValid() && !url.host().isEmpty() ? url : QUrl();
	}

	QUrl storedServerUrl()   // 环境变量优先于持久化配置
	{
		const QUrl envUrl = usableServerUrl(qEnvironmentVariable("DSH_SERVER_URL").trimmed());
		if (!envUrl.isEmpty())
			return envUrl;

		return usableServerUrl(SettingsStore::serverUrl());
	}

	// ---------- DSH 0.3.0 profile migration ----------
	int leadingIndent(const QString& line)
	{
		int i = 0;
		while (i < line.size() && (line.at(i) == QLatin1Char(' ') || line.at(i) == QLatin1Char('\t')))
			++i;
		return i;
	}

	// 删除一条 patch 行（含它下面更深缩进的 name/config/inject 子行）。不碰同一 insert 块里的其它行。
	QString removePatchRowById(const QString& text, const QString& id)
	{
		const QStringList lines = text.split(QLatin1Char('\n'));
		const QString needle = QStringLiteral("- id: ") + id;
		QStringList kept;
		bool changed = false;
		for (int i = 0; i < lines.size(); ++i) {
			const QString& line = lines.at(i);
			if (line.trimmed() == needle) {
				const int indent = leadingIndent(line);
				int j = i + 1;
				while (j < lines.size()) {
					const QString& next = lines.at(j);
					if (next.trimmed().isEmpty() || leadingIndent(next) <= indent)
						break;
					++j;
				}
				i = j - 1;
				changed = true;
				continue;
			}
			kept.append(line);
		}
		return changed ? kept.join(QLatin1Char('\n')) : text;
	}

	// 删除 0.2.x profile 里的旧 presets：每个 preset 是独立顶层 - insert: 块。
	QString removeLegacyPresetBlocks(const QString& text)
	{
		const QStringList lines = text.split(QLatin1Char('\n'));
		QList<QPair<int, int>> ranges;
		int i = 0;
		while (i < lines.size()) {
			const QString& line = lines.at(i);
			if (!line.isEmpty() && line.at(0) == QLatin1Char('-')
				&& (line.size() == 1 || line.at(1) == QLatin1Char(' '))) {
				const int start = i;
				int j = i + 1;
				while (j < lines.size()) {
					const QString& next = lines.at(j);
					if (!next.isEmpty() && next.at(0) == QLatin1Char('-')
						&& (next.size() == 1 || next.at(1) == QLatin1Char(' ')))
						break;
					++j;
				}
				bool hasPreset = false;
				bool hasOtherRow = false;
				for (int k = start + 1; k < j; ++k) {
					const QString& row = lines.at(k);
					if (row.trimmed().startsWith(QLatin1String("- id: ")) && leadingIndent(row) <= 4) {
						const QString rowId = row.trimmed().mid(6).trimmed();
						if (rowId.startsWith(QLatin1String("preset-")))
							hasPreset = true;
						else if (leadingIndent(row) == 4)
							hasOtherRow = true;
					}
				}
				if (hasPreset && !hasOtherRow) {
					int startWithComments = start;
					while (startWithComments > 0
						&& lines.at(startWithComments - 1).trimmed().startsWith(QLatin1String("# Agent preset")))
						--startWithComments;
					ranges.append(qMakePair(startWithComments, j - 1));
				}
				i = j;
				continue;
			}
			++i;
		}
		if (ranges.isEmpty())
			return text;
		QStringList kept;
		int pos = 0;
		for (const auto& range : ranges) {
			while (pos < range.first)
				kept.append(lines.at(pos++));
			pos = range.second + 1;
		}
		while (pos < lines.size())
			kept.append(lines.at(pos++));
		return kept.join(QLatin1Char('\n'));
	}

	QStringList managedPresetIds()
	{
		return { QStringLiteral("standard"), QStringLiteral("chat"), QStringLiteral("ptc"),
			QStringLiteral("minimal"), QStringLiteral("cordis") };
	}

	QString buildManagedPresets(const QString& presetDir, const QString& revision, QString* missing)
	{
		QString out = QStringLiteral("# BEGIN ULin Hub managed presets (generated from @deepseek-ai/dsh-web-app)\n");
		out += QStringLiteral("# ulin-presets-revision: ")
			+ (revision.isEmpty() ? QStringLiteral("unknown") : revision) + QLatin1Char('\n');
		for (const QString& id : managedPresetIds()) {
			QFile source(presetDir + QLatin1Char('/') + id + QStringLiteral(".patch.yml"));
			if (!source.open(QIODevice::ReadOnly)) {
				if (missing)
					*missing = source.fileName();
				return QString();
			}
			QString content = QString::fromUtf8(source.readAll());
			content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
			out += QLatin1Char('\n') + content.trimmed() + QLatin1Char('\n');
		}
		out += QStringLiteral("# END ULin Hub managed presets\n");
		return out;
	}

	QString readWebAppVersion(const QString& appDir)
	{
		QFile file(appDir
			+ QStringLiteral("/resources/server/node_modules/@deepseek-ai/dsh-web-app/package.json"));
		if (!file.open(QIODevice::ReadOnly))
			return QString();
		const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
		return doc.object().value(QStringLiteral("version")).toString();
	}

	bool rewritePresetContent(QString& content, const QString& presetDir, const QString& revision)
	{
		bool changed = false;
		if (!content.contains(QStringLiteral("id: agent-preset-registry"))) {
			content += QStringLiteral("\n- id: agent-preset-registry\n"
				"  name: '@deepseek-ai/dsh-agent-preset-registry'\n"
				"  config:\n"
				"    default: standard\n"
				"    selectedDefault: standard\n");
			changed = true;
		}

		// 0.3.0 的 preset 有破坏性变化（旧 preset 的 list-agents 子路径已删除）。
		// 用带版本标记的 managed 区整段替换；没有标记的旧 profile 先清掉旧 preset 块再追加。
		const QString beginMarker = QStringLiteral("# BEGIN ULin Hub managed presets");
		const QString endMarker = QStringLiteral("# END ULin Hub managed presets");
		const int begin = content.indexOf(beginMarker);
		int end = -1;
		if (begin >= 0)
			end = content.indexOf(endMarker, begin + beginMarker.size());

		bool upToDate = false;
		if (begin >= 0 && end > begin) {
			const QString section = content.mid(begin, end + endMarker.size() - begin);
			upToDate = !revision.isEmpty()
				&& section.contains(QStringLiteral("# ulin-presets-revision: ") + revision);
			if (upToDate) {
				for (const QString& id : managedPresetIds()) {
					if (!section.contains(QStringLiteral("id: preset-") + id)) {
						upToDate = false;
						break;
					}
				}
			}
		}

		if (!upToDate) {
			QString missing;
			const QString managed = buildManagedPresets(presetDir, revision, &missing);
			if (managed.isEmpty()) {
				qWarning().noquote() << "[ServerManager] 缺少内置 preset:" << missing;
			}
			else {
				if (begin >= 0 && end > begin) {
					int endLine = content.indexOf(QLatin1Char('\n'), end);
					if (endLine < 0)
						endLine = content.size();
					else
						++endLine;
					content = content.left(begin) + managed + content.mid(endLine);
				}
				else {
					const QString cleaned = removeLegacyPresetBlocks(content).trimmed();
					content = cleaned.isEmpty() ? managed
						: (cleaned + QStringLiteral("\n\n") + managed);
				}
				changed = true;
			}
		}
		return changed;
	}

	// 已有 profile 的 0.3.0 迁移：删旧账号控制器/url-printer 行，补 Token Provider；旧 preset 由 ensureAgentPresets 刷新。
	void migrateLegacyProfileRows(const QString& profileDir)
	{
		const QString patchPath = profileDir + QStringLiteral("/cordis.patch.yml");
		if (!QFile::exists(patchPath))
			return;
		QFile patch(patchPath);
		if (!patch.open(QIODevice::ReadOnly))
			return;
		QString content = QString::fromUtf8(patch.readAll());
		content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
		patch.close();

		QString cleaned = removePatchRowById(content, QStringLiteral("api-account-controller"));
		cleaned = removePatchRowById(cleaned, QStringLiteral("url-printer"));
		if (cleaned != content) {
			QFile out(patchPath);
			if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				out.write(cleaned.toUtf8());
				out.close();
				qInfo().noquote() << QStringLiteral("[ServerManager] profile 已移除旧 account-controller/url-printer 行");
			}
		}

		QString error;
		const ExtensionRegistry::PatchEntryResult tokenRow = ExtensionRegistry::ensurePatchEntry(profileDir,
			QStringLiteral("authentication-token"), QStringLiteral("@deepseek-ai/dsh-host-authentication-token"),
			QStringLiteral("DSH 0.3.0 default token authentication provider"), &error);
		if (tokenRow == ExtensionRegistry::PatchEntryResult::Failed)
			qWarning().noquote() << QStringLiteral("[ServerManager] profile patch 补不上 authentication-token: %1").arg(error);
		else if (tokenRow == ExtensionRegistry::PatchEntryResult::Added)
			qInfo().noquote() << QStringLiteral("[ServerManager] profile patch: 已补上 authentication-token");

		QDir printerDir(profileDir + QStringLiteral("/node_modules/dsh-url-printer"));
		if (printerDir.exists())
			printerDir.removeRecursively();
	}

	// qrc 插件目录逐文件写到目标目录；.json 落盘前去掉 UTF-8 BOM（Node 的 JSON.parse 会被噎住）
	bool materializePluginFiles(const QString& sourceDir, const QString& destDir, QString* error)
	{
		const QDir srcDir(sourceDir);
		if (!srcDir.exists()) {
			if (error)
				*error = QStringLiteral("source directory does not exist: %1").arg(sourceDir);
			return false;
		}

		QDir dest(destDir);
		if (dest.exists() && !dest.removeRecursively()) {
			if (error)
				*error = QStringLiteral("cannot clear old plugin directory: %1").arg(destDir);
			return false;
		}
		if (!QDir().mkpath(destDir)) {
			if (error)
				*error = QStringLiteral("cannot create directory: %1").arg(destDir);
			return false;
		}

		const QStringList names = srcDir.entryList(QDir::Files, QDir::Name);
		for (const QString& name : names) {
			QFile source(sourceDir + QLatin1Char('/') + name);
			if (!source.open(QIODevice::ReadOnly)) {
				if (error)
					*error = QStringLiteral("cannot read resource: %1").arg(source.fileName());
				return false;
			}
			QByteArray data = source.readAll();
			source.close();

			if (name.endsWith(QStringLiteral(".json"), Qt::CaseInsensitive) && data.startsWith("\xEF\xBB\xBF"))
				data.remove(0, 3);

			QFile target(destDir + QLatin1Char('/') + name);
			if (!target.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
				if (error)
					*error = QStringLiteral("cannot write: %1").arg(target.fileName());
				return false;
			}
			target.write(data);
			target.close();
		}

		return true;
	}

	const char* const kFactorySettingsYaml = "# ULin Hub factory settings.\n";   // 出厂 settings.yaml 留空配置，让适配器提供其自带模型目录

	// 未分组会话的兜底：引擎只在 `initialized == false` 时按 session header 的 cwd 重建分组
	// （dsh-workspace 的 bootstrap）。用户把工作区删光后 workspace.json 仍是 initialized=true +
	// 空 workspaceIds，引擎不会重建 ⇒ 这里把它降回 false，让会话按 cwd 落回 launch-root。
	void reviveEmptyWorkspaceRegistry(const QString& dshHome)
	{
		const QString registryPath = dshHome + QStringLiteral("/storages/workspace.json");

		QJsonObject root;
		{
			QFile file(registryPath);   // 读完就关：下面 QSaveFile 要覆盖同一个文件，Windows 上留着读句柄会让替换失败
			if (!file.open(QIODevice::ReadOnly))
				return;

			const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
			if (!doc.isObject())
				return;
			root = doc.object();
		}

		QJsonObject state = root.value(QStringLiteral("global")).toObject();
		if (!state.value(QStringLiteral("initialized")).toBool())
			return;
		if (!state.value(QStringLiteral("workspaceIds")).toArray().isEmpty())
			return;

		// 只有真的存在可见的已存会话才重置；没有任何会话、或全部都已归档时都返回。后者很重要：
		// 删最后一个工作区的默认链路是"先归档组内会话、再 workspace/delete"，归档不删
		// sessions/<project>/session-* 目录；只看目录存在的话，每次启动都会把 initialized 重置一遍。
		QStringList archived;
		for (const auto& value : state.value(QStringLiteral("archivedSessionIds")).toArray())
			archived.append(value.toString());

		const QDir sessionsRoot(dshHome + QStringLiteral("/sessions"));
		bool hasVisibleSession = false;
		for (const QString& project : sessionsRoot.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
			for (const QString& entry : QDir(sessionsRoot.filePath(project)).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
				if (entry.startsWith(QStringLiteral("session-")) && !archived.contains(entry)) {
					hasVisibleSession = true;
					break;
				}
			}
			if (hasVisibleSession)
				break;
		}
		if (!hasVisibleSession)
			return;

		state.insert(QStringLiteral("initialized"), false);
		root.insert(QStringLiteral("global"), state);

		QSaveFile out(registryPath);
		if (!out.open(QIODevice::WriteOnly))
			return;
		out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		if (!out.commit())
			return;   // commit 失败 = 放弃临时文件，注册表保持原样

		qInfo().noquote() << QStringLiteral("[Workspace] 分组表为空但仍有历史会话："
			"已重置 initialized，交给引擎按会话 cwd 重建分组");
	}

	// 文件作用域静态而非成员：接管态须跨 ServerManager 实例存活；
	// 用成员的话，新实例的 start() 会把内置进程重新拉起（见 DshApiClient::Takenover）
	bool g_backendTakenover = false;

}

ServerManager::ServerManager(QObject* parent)
	: QObject(parent)
{
}

ServerManager::~ServerManager()
{
	// 正常退出走 aboutToQuit → stopForExit()；这里兜的是"没人显式调过就析构"的路径（测试、异常拆除）。
	// ⚠️ 但它靠不住，也不该被当成主路径：本应用的持有链是 QmlBridge（函数内 static）→ ClientRuntime
	// → ServerManager，析构发生在 main() 返回之后、QApplication 已经拆完的时候（每次退出日志里那句
	// "QObject::startTimer: current thread's event dispatcher has already been destroyed" 就是那时打的）——
	// 走到这儿已经太晚；崩溃 / 任务管理器强杀 / 调试器停止更是一步都走不到。
	stopBundledServer(QStringLiteral("对象析构"));
	if (!m_processHandedOff)   // 进程已移交下一窗口：关 job 会连带杀掉别人接手的进程树
		closeExitJob();
}

void ServerManager::start(const QUrl& initialBaseUrl, QProcess* initialServerProcess)
{
	const QString appDir = QCoreApplication::applicationDirPath();
#ifdef Q_OS_LINUX

	// HGFS（VMware 共享文件夹）不支持 Unix 权限，文件恒为 0777；DSH 的 credentials 插件硬性要求
	// .credentials.yaml 为 0600（assertOwnerOnly，无放行开关），spill 也拒绝 group/other 可写的目录。
	// 所以服务端状态目录只能落在本地 ext4：源码/二进制/node_modules 仍在宿主，只有 credentials、
	// sessions、storages 这些状态文件在本地。
	m_dshHome = QDir::homePath() + QStringLiteral("/.local/share/ulinhub/harness");
	QDir().mkpath(m_dshHome);
	QFile::setPermissions(m_dshHome, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
#else
	m_dshHome = appDir + QStringLiteral("/resources/server/harness");
#endif

	// store 的绝对路径被记在 profile 的 .modules.yaml 里：清过 pnpm 缓存或换过盘之后，
	// pnpm 会拒掉该 profile 的所有 add / remove（市场表现为"什么都装不上"）。启动时先对齐一次。
	PnpmStore::ensureProfile(m_dshHome);

	// 接管态：不启动内置 DSH 服务端（已被扩展取代）；此段必须在 m_dshHome 赋值之后，
	// 否则提前 return 会让 Settings / PluginsManager 拿到空 dshHome
	if (g_backendTakenover) {
		if (initialServerProcess) {  // 接管后仍被移交本窗口的进程一并停掉，否则留下没人管的内置服务端
			m_serverProcess = initialServerProcess;
			m_serverProcess->setParent(this);
			stopForTakeover();
		}
		qInfo().noquote() << QStringLiteral("[ServerManager] 后端已被客户端扩展接管：不启动内置 DSH 服务端");
		return;
	}

	QUrl baseUrl = initialBaseUrl;
	if (baseUrl.isEmpty())
		baseUrl = storedServerUrl();

	// 已有可用服务地址（上一窗口移交 / 扩展拉起的外部服务端）就直接复用，不拉内置进程
	if (!baseUrl.isEmpty()) {
		if (initialServerProcess) {
			m_serverProcess = initialServerProcess;
			m_serverProcess->setParent(this);
		}
		publishBaseUrl(baseUrl);
		return;
	}

	startBundledServer();
}

void ServerManager::restart()
{
	if (g_backendTakenover) {  // 接管态重启内置服务端没有意义，这里明确变成 no-op
		qInfo().noquote() << QStringLiteral("[ServerManager] 后端已被客户端扩展接管：restart() 不重启内置 DSH 服务端");
		return;
	}

	m_restarting = true;

	if (m_serverProcess) {
		stopBundledServer(QStringLiteral("重启内置引擎"));   // 杀整棵树而不是只杀 node：终端 shell / MCP 子进程也是内置引擎起的，重启时要一起换掉
		delete m_serverProcess;
		m_serverProcess = nullptr;
	}

	const QUrl baseUrl = storedServerUrl();
	if (!baseUrl.isEmpty()) {
		publishBaseUrl(baseUrl);
		return;
	}

	startBundledServer();
}

void ServerManager::publishBaseUrl(const QUrl& url)
{
	m_baseUrl = url;
	m_restarting = false;
	emit baseUrlReady(m_baseUrl);
}

// 接管时停掉内置 DSH 进程（不用 takeProcess()，那是移交下一个窗口）
// 幂等：未 spawn / 启动中 / 已退出 / 已停过四种切断点都必须当成功并清干净指针
void ServerManager::stopForTakeover()
{
	setTakenover(true);

	if (!m_serverProcess) {
		qInfo().noquote() << QStringLiteral("[ServerManager] 接管：当前没有内置 DSH 进程可停（还没启动 / 已移交）");
		return;
	}

	if (m_serverProcess->state() != QProcess::NotRunning) {
		qInfo().noquote() << QStringLiteral("[ServerManager] 接管：停掉内置 DSH 进程 pid=")
			<< m_serverProcess->processId();
		stopBundledServer(QStringLiteral("接管"));
	}
	else {
		qInfo().noquote() << QStringLiteral("[ServerManager] 接管：内置 DSH 进程已退出，只做清理");
	}

	delete m_serverProcess;
	m_serverProcess = nullptr;
}

void ServerManager::stopForExit()
{
	// 正常关闭这一条：内置引擎必须跟着走。放在 aboutToQuit 里（而不是只靠析构）是因为析构太晚 ——
	// 单例对象要等 QApplication 拆完才轮到它，而 node 一旦活过那一刻就成了孤儿，继续占着会话写句柄
	// （症状：下次启动 commands/list / 发消息全报 session/writer-held）。
	stopBundledServer(QStringLiteral("应用退出"));

	// 关句柄再兜一层：KILL_ON_JOB_CLOSE 会把 job 里可能残留的（含 node 自己起的子进程）一起带走。
	// 只关**我们这个** job 的句柄，别人的 node（用户自己跑的 DSH 等）不在里面。
	closeExitJob();
}

// 结束内置引擎的唯一实现：重启 / 接管 / 退出 / 析构四条路共用，行为因此一致（幂等）。
// 1) 先礼：terminate()（Linux 上同时对整个进程组发 SIGTERM，子进程也能收到）。
// 2) 后兵：整棵进程树一起杀（job 里全都在 → TerminateJobObject；job 不可用 → taskkill /T；
//    Linux → 对 -pgid 发 SIGKILL）。
// 3) 收尾：waitForFinished 等它真的没了，再把结果写进日志。
void ServerManager::stopBundledServer(const QString& reason)
{
	if (!m_serverProcess)
		return;

	const qint64 pid = m_serverProcess->processId();
	if (m_serverProcess->state() == QProcess::NotRunning) {
#ifdef Q_OS_LINUX

		// node 已经退出，但它起的 shell / MCP 子进程可能还挂在原进程组里。
		if (m_processGroup > 0)
			::kill(-static_cast<pid_t>(m_processGroup), SIGKILL);
		m_processGroup = -1;
#endif
		qInfo().noquote() << QStringLiteral("[ServerManager] %1：内置引擎已不在运行（PID %2），无需结束")
			.arg(reason).arg(pid);
		return;
	}

	// 1) 先礼。Linux 上 terminate() = SIGTERM；同时给整个进程组发一次，子进程也能收到。
	m_serverProcess->terminate();
#ifdef Q_OS_LINUX
	if (m_processGroup > 0)
		::kill(-static_cast<pid_t>(m_processGroup), SIGTERM);
#endif
#ifdef Q_OS_WIN
	constexpr int kTerminateGraceMs = 0;
#else
	constexpr int kTerminateGraceMs = 2000;
#endif
	if (kTerminateGraceMs > 0 && m_serverProcess->waitForFinished(kTerminateGraceMs)) {
#ifdef Q_OS_LINUX

		// node 已经退出，但同进程组的 shell / MCP 子进程可能还在。
		if (m_processGroup > 0)
			::kill(-static_cast<pid_t>(m_processGroup), SIGKILL);
		m_processGroup = -1;
#endif
		qInfo().noquote() << QStringLiteral("[ServerManager] %1：内置引擎已按 terminate 正常退出（PID %2）")
			.arg(reason).arg(pid);
		return;
	}

	// 2) 后兵：杀进程树。job 里有 node 和它起的全部子进程，TerminateJobObject 一把清；
	// job 建不出来/加不进去时才退回 taskkill /T /F（按 PID 点名，不碰别人的 node）。
	bool stopped = false;
	if (terminateExitJob())
		stopped = m_serverProcess->waitForFinished(2000);
#ifdef Q_OS_LINUX
	if (!stopped && m_processGroup > 0) {
		::kill(-static_cast<pid_t>(m_processGroup), SIGKILL);
		stopped = m_serverProcess->waitForFinished(2000);
	}
#endif
#ifdef Q_OS_WIN
	if (!stopped) {
		killProcessTree(pid, 2000);
		stopped = m_serverProcess->waitForFinished(2000);
	}
#endif
	if (!stopped && m_serverProcess->state() != QProcess::NotRunning) {
		m_serverProcess->kill();   // 最后一条：进程自己的 kill()（TerminateProcess）。到这儿说明上面都没生效，别再不声不响地退出
		stopped = m_serverProcess->waitForFinished(2000);
	}

	if (stopped)
		qInfo().noquote() << QStringLiteral("[ServerManager] %1，已结束内置引擎（PID %2，含进程树）")
			.arg(reason).arg(pid);
	else
		qWarning().noquote() << QStringLiteral("[ServerManager] %1：内置引擎（PID %2）2 秒内没能结束")
			.arg(reason).arg(pid);
}

// Job Object：Windows 上唯一能覆盖"本进程非正常消失"的机制 —— 句柄一关（正常退出 / 崩溃 / 被强杀），
// 内核把 job 里的进程全部终止。父进程死了子进程照样活的默认语义就靠它掰过来。
bool ServerManager::ensureExitJob()
{
	if (m_exitJob)
		return true;

#ifdef Q_OS_WIN
	HANDLE job = ::CreateJobObjectW(nullptr, nullptr);
	if (!job) {
		qWarning().noquote() << QStringLiteral("[ServerManager] 建 Job Object 失败（退出时只剩 aboutToQuit 兜底）: %1")
			.arg(qt_error_string(static_cast<int>(::GetLastError())));
		return false;
	}

	JOBOBJECT_EXTENDED_LIMIT_INFORMATION info{};   // KILL_ON_JOB_CLOSE：job 的最后一个句柄关闭时（= 本进程没了，句柄随之释放）终止 job 内所有进程
	info.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
	if (!::SetInformationJobObject(job, JobObjectExtendedLimitInformation, &info, sizeof(info))) {
		qWarning().noquote() << QStringLiteral("[ServerManager] Job Object 设 KILL_ON_JOB_CLOSE 失败（退出时只剩 aboutToQuit 兜底）: %1")
			.arg(qt_error_string(static_cast<int>(::GetLastError())));
		::CloseHandle(job);
		return false;
	}

	m_exitJob = job;
	qInfo().noquote() << QStringLiteral("[ServerManager] 已建 KillOnJobClose 的 Job Object：本进程无论怎么退出（含崩溃 / 被强杀），"
		"内核都会连带终止内置引擎");
	return true;
#else
	return false;   // 非 Windows 没有 job：退出清理全靠 aboutToQuit → stopBundledServer() 这条路
#endif
}

void ServerManager::adoptIntoExitJob(qint64 pid)
{
	if (pid <= 0 || !ensureExitJob())
		return;

#ifdef Q_OS_WIN

	// PROCESS_SET_QUOTA | PROCESS_TERMINATE 是 AssignProcessToJobObject 要求的最小权限组合
	HANDLE process = ::OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION,
		FALSE, static_cast<DWORD>(pid));
	if (!process) {
		qWarning().noquote() << QStringLiteral("[ServerManager] 打不开内置引擎进程（PID %1），它没进 job，退出时只能靠 aboutToQuit: %2")
			.arg(pid).arg(qt_error_string(static_cast<int>(::GetLastError())));
		return;
	}

	if (::AssignProcessToJobObject(static_cast<HANDLE>(m_exitJob), process)) {
		qInfo().noquote() << QStringLiteral("[ServerManager] 内置引擎已加入 Job Object（PID %1）").arg(pid);
	}
	else {
		// 常见原因：本进程已被外部塞进一个不允许嵌套的 job（Win7 / 某些 CI）。不是致命错误 ——
		// aboutToQuit 那条照样会杀，只是崩溃/强杀时没了系统级保险。
		qWarning().noquote() << QStringLiteral("[ServerManager] 内置引擎（PID %1）加不进 Job Object，退出时只能靠 aboutToQuit: %2")
			.arg(pid).arg(qt_error_string(static_cast<int>(::GetLastError())));
	}

	::CloseHandle(process);
#else
	Q_UNUSED(pid);
#endif
}

bool ServerManager::terminateExitJob()
{
#ifdef Q_OS_WIN
	if (!m_exitJob)
		return false;

	if (!::TerminateJobObject(static_cast<HANDLE>(m_exitJob), 1)) {
		qWarning().noquote() << QStringLiteral("[ServerManager] TerminateJobObject 失败: %1")
			.arg(qt_error_string(static_cast<int>(::GetLastError())));
		return false;
	}
	return true;
#else
	return false;
#endif
}

void ServerManager::closeExitJob()
{
#ifdef Q_OS_WIN
	if (!m_exitJob)
		return;

	::CloseHandle(static_cast<HANDLE>(m_exitJob));
	m_exitJob = nullptr;
#endif
}

void ServerManager::setTakenover(bool takenover)
{
	if (g_backendTakenover == takenover)
		return;

	g_backendTakenover = takenover;
	qInfo().noquote() << QStringLiteral("[ServerManager] 后端接管标记 ->")
		<< (takenover ? QStringLiteral("已接管（不再启动/重启内置 DSH 服务端）")
			: QStringLiteral("已复位（内置 DSH 服务端可再次启动/重启）"));
}

QProcess* ServerManager::takeProcess()
{
	QProcess* process = m_serverProcess;
	m_serverProcess = nullptr;
	if (process) {
		process->setParent(nullptr);

		// 移交出去之后这个实例就不能再关 job 了：关句柄 = KILL_ON_JOB_CLOSE 会把接手方要用的进程树杀掉。
		// （目前没有调用点，留着是为了不让 API 变成陷阱。）
		m_processHandedOff = true;
	}
	return process;
}

QString ServerManager::dshHome() const
{
	return m_dshHome;
}

bool ServerManager::isRestarting() const
{
	return m_restarting;
}

QString ServerManager::defaultWorkspacePath() const
{
	return QCoreApplication::applicationDirPath() + QStringLiteral("/resources/server/launch-root");
}

bool ServerManager::ensureFactorySettings(const QString& dshHome)
{
	if (dshHome.isEmpty())
		return false;

	const QString path = dshHome + QStringLiteral("/settings.yaml");
	if (QFile::exists(path))  // 已有就一个字都不动：可能是用户自己改过的
		return true;

	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
		qWarning().noquote() << QStringLiteral("[ServerManager] 出厂 settings.yaml 写不进去: %1").arg(path);
		return false;
	}
	file.write(kFactorySettingsYaml);
	if (!file.commit()) {
		qWarning().noquote() << QStringLiteral("[ServerManager] 出厂 settings.yaml 提交失败: %1").arg(path);
		return false;
	}

	qInfo().noquote() << QStringLiteral("[ServerManager] 已写入出厂 settings.yaml（不随附任何模型）: %1").arg(path);
	return true;
}

void ServerManager::startBundledServer()
{
	const QString appDir = QCoreApplication::applicationDirPath();

	QString nodePath = appDir + QStringLiteral("/resources/server/node");

	// 入口脚本在发布目录的 resources/node/ 下：该目录结构与 assets/resources/node/ 一一对应
	// 发布/打包时 resources 这棵树要照搬仓库里的分目录结构。
	QString entryPath = appDir + QStringLiteral("/resources/node/harness-node-entry.mjs");
	QString dshEntry = appDir + QStringLiteral("/resources/server/node_modules/@deepseek-ai/dsh/lib/bin.js");
	QString cwd = defaultWorkspacePath();
#ifdef Q_OS_LINUX
	QString dshHome = QDir::homePath() + QStringLiteral("/.local/share/ulinhub/harness");
	QDir().mkpath(dshHome);
	QFile::setPermissions(dshHome, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
#else
	QString dshHome = appDir + QStringLiteral("/resources/server/harness");
#endif

	qInfo().noquote() << QStringLiteral("[ServerManager] startBundledServer, dshHome=") << dshHome;
	m_dshHome = dshHome;

	if (!QFile::exists(nodePath) || !QFile::exists(entryPath) || !QFile::exists(dshEntry)) {
		// 捆绑服务端不完整：不猜地址兜底（猜了会发布 127.0.0.1:3080）。走到这里说明两个调用点
		// 都已先查过服务地址，故不发布 baseUrl 就让连接层停在未连接；缺哪个文件写日志，错误上屏走 errorLine
		const QString missing = !QFile::exists(nodePath) ? nodePath
			: !QFile::exists(entryPath) ? entryPath : dshEntry;
		qWarning().noquote() << QStringLiteral("[ServerManager] 捆绑服务端文件缺失，无法启动: %1").arg(missing);
		emit errorLine(qtTrId("server_bundled_server_missing"));
		return;
	}

	QDir().mkpath(cwd);
	QDir().mkpath(dshHome);

	ensureFactorySettings(dshHome);  // 必须在服务端起之前就位：DSH 起完就读 settings.yaml，晚了要等下次重启

	// profile：缺失就整份重建（manifest / cordis 模板），已存在则剪掉引用了
	// 不存在的插件包的 bundle，避免 DSH 无法启动
	{
		const QString profileDir = dshHome + QStringLiteral("/profiles/web");
		const QString manifestPath = profileDir + QStringLiteral("/package.json");

		if (!QFile::exists(manifestPath)) {
			QDir().mkpath(profileDir);

			QJsonObject root;
			root.insert(QStringLiteral("name"), QStringLiteral("dsh-profile-web"));
			root.insert(QStringLiteral("private"), true);
			root.insert(QStringLiteral("dependencies"), QJsonObject());

			QJsonArray bundles;
			bundles.append(QStringLiteral("@deepseek-ai/dsh-base"));

			const QString marketPkg = profileDir + QStringLiteral("/node_modules/dshmarket/package.json");
			if (QFile::exists(marketPkg))
				bundles.append(QStringLiteral("dshmarket"));

			QJsonObject profile;
			profile.insert(QStringLiteral("bundles"), bundles);

			QJsonObject dsh;
			dsh.insert(QStringLiteral("profile"), profile);

			root.insert(QStringLiteral("dsh"), dsh);

			QFile out(manifestPath);
			if (out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
				out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
				out.close();
			}

			// 整份 minimal profile 模板来自 qrc，而不是散落在 C++ 里的几十行 patch.write。
			// profiles 被删除后，这里一把 materialize；新增内置组件只改资源文件。
			QFile patch(profileDir + QStringLiteral("/cordis.patch.yml"));
			if (patch.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
				QFile tmpl(QStringLiteral(":/ULinHub/server/harness/profiles/web/cordis.patch.yml"));
				if (tmpl.open(QIODevice::ReadOnly)) {
					patch.write(tmpl.readAll());
					tmpl.close();
				} else {
					qWarning().noquote() << "[ServerManager] 缺少 minimal profile 模板资源";
				}
				patch.close();
			}

			QFile cordis(profileDir + QStringLiteral("/cordis.yml"));
			if (cordis.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
				cordis.write("[]\n");
				cordis.close();
			}

			QFile workspace(profileDir + QStringLiteral("/pnpm-workspace.yaml"));
			if (workspace.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
				workspace.write("packages:\n  - .\n\nnodeLinker: hoisted\nautoInstallPeers: false\n");
				workspace.close();
			}
		}
		else {
			QFile manifestFile(manifestPath);
			if (manifestFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
				const QJsonDocument doc = QJsonDocument::fromJson(manifestFile.readAll());
				manifestFile.close();
				if (doc.isObject()) {
					QJsonObject root = doc.object();
					QJsonObject dsh = root.value(QStringLiteral("dsh")).toObject();
					QJsonObject profile = dsh.value(QStringLiteral("profile")).toObject();
					QJsonArray bundles = profile.value(QStringLiteral("bundles")).toArray();
					QJsonArray validBundles;
					QJsonObject dependencies = root.value(QStringLiteral("dependencies")).toObject();
					bool changed = false;

					for (const auto& value : bundles) {
						const QString name = value.toString();

						if (name == QStringLiteral("@deepseek-ai/dsh-web-app")) {
							changed = true;
							dependencies.remove(name);
							continue;
						}

						const QString profilePkg = profileDir + QStringLiteral("/node_modules/") + name
							+ QStringLiteral("/package.json");
						const QString serverPkg = appDir + QStringLiteral("/resources/server/node_modules/") + name
							+ QStringLiteral("/package.json");
						if (QFile::exists(profilePkg) || QFile::exists(serverPkg)) {
							validBundles.append(value);
						}
						else {
							changed = true;
							dependencies.remove(name);
						}
					}

					if (changed) {
						profile.insert(QStringLiteral("bundles"), validBundles);
						dsh.insert(QStringLiteral("profile"), profile);
						root.insert(QStringLiteral("dsh"), dsh);
						root.insert(QStringLiteral("dependencies"), dependencies);

						QFile out(manifestPath);
						if (out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
							out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
							out.close();
						}
					}
				}
			}
		}

		// 统计小灰字读的是 `sessionStats` 会话投影，注册它的行只挂在官方 web bundle 里；
		// 本 profile 是精简 API-only，必须幂等补上（profile 生成后不再重写）
		{
			const QString statsName = QStringLiteral("@deepseek-ai/dsh-session-stats");
			const bool statsAvailable =
				QFile::exists(profileDir + QStringLiteral("/node_modules/") + statsName
					+ QStringLiteral("/package.json"))
				|| QFile::exists(appDir + QStringLiteral("/resources/server/node_modules/") + statsName
					+ QStringLiteral("/package.json"));

			if (!statsAvailable) {
				qWarning().noquote() << QStringLiteral("[ServerManager] 找不到 %1：输入区统计小灰字只会有 token 那一段").arg(statsName);
			}
			else {
				QString error;
				const ExtensionRegistry::PatchEntryResult row = ExtensionRegistry::ensurePatchEntry(profileDir,
					QStringLiteral("session-stats"), statsName,
					QStringLiteral("composer stats line: sessionStats projection "
						"(turns/steps + LLM/tool/ttft/decode times)"),
					&error);

				if (row == ExtensionRegistry::PatchEntryResult::Failed)
					qWarning().noquote() << QStringLiteral("[ServerManager] profile patch 补不上 %1: %2")
						.arg(statsName, error);
				else if (row == ExtensionRegistry::PatchEntryResult::Added)
					qInfo().noquote() << QStringLiteral("[ServerManager] profile patch: 已补上 %1").arg(statsName);
			}
		}

		// profile 里还缺几条内置控制器行（插件市场 / 终端 / 账号 / 后台作业）：缺行时对应路由全 404，
		// 界面只能静默降级。四条都走 ExtensionRegistry::ensurePatchEntry 幂等补行。
		{
			// 插件市场：dshmarket 是标准插件，自己注册 /dsh-market/* 那一整批路由
			// （registry / installed / install / uninstall / backup / restore / webdav …）。profile 里
			// 没有它的行时这些路由全 404，界面只能退回内置快照，与终端那条同样幂等补行。
			{
				const QString marketName = QStringLiteral("dshmarket");
				const bool marketAvailable =
					QFile::exists(profileDir + QStringLiteral("/node_modules/") + marketName
						+ QStringLiteral("/package.json"))
					|| QFile::exists(appDir + QStringLiteral("/resources/server/harness/profiles/web/node_modules/")
						+ marketName + QStringLiteral("/package.json"))
					|| QFile::exists(appDir + QStringLiteral("/resources/server/node_modules/") + marketName
						+ QStringLiteral("/package.json"));

				if (!marketAvailable) {
					qWarning().noquote() << QStringLiteral("[ServerManager] 找不到 %1：插件市场只能退到快照（/dsh-market/* 全 404）。")
						.arg(marketName);
				}
				else {
					QString marketError;
					const ExtensionRegistry::PatchEntryResult marketRow = ExtensionRegistry::ensurePatchEntry(profileDir,
						QStringLiteral("dshmarket"), marketName,
						QStringLiteral("plugin market: /dsh-market/registry|installed|install|uninstall|update|backup|restore"),
						&marketError);

					if (marketRow == ExtensionRegistry::PatchEntryResult::Failed)
						qWarning().noquote() << QStringLiteral("[ServerManager] profile patch 补不上 %1: %2")
							.arg(marketName, marketError);
					else if (marketRow == ExtensionRegistry::PatchEntryResult::Added)
						qInfo().noquote() << QStringLiteral("[ServerManager] profile patch: 已补上 %1").arg(marketName);
				}
			}

			// 面板栏「终端」块：交互式终端控制器（terminal/*）包在引擎自带 node_modules 里，
			// 但 profile 里没有挂它的行 —— 缺这一行时 /api/terminal/* 一律 404 not found。
			const QString terminalName = QStringLiteral("@deepseek-ai/dsh-api-terminal-controller");
			const bool terminalAvailable =
				QFile::exists(profileDir + QStringLiteral("/node_modules/") + terminalName
					+ QStringLiteral("/package.json"))
				|| QFile::exists(appDir + QStringLiteral("/resources/server/node_modules/") + terminalName
					+ QStringLiteral("/package.json"));

			if (!terminalAvailable) {
				qWarning().noquote() << QStringLiteral("[ServerManager] 找不到 %1：面板栏的终端块会打不开（terminal/* 全 404）")
					.arg(terminalName);
			}
			else {
				QString error;
				const ExtensionRegistry::PatchEntryResult row = ExtensionRegistry::ensurePatchEntry(profileDir,
					QStringLiteral("api-terminal-controller"), terminalName,
					QStringLiteral("panel bar terminal block: interactive terminals "
						"(terminal/list|shells|create|follow|write|resize|close)"),
					&error);

				if (row == ExtensionRegistry::PatchEntryResult::Failed)
					qWarning().noquote() << QStringLiteral("[ServerManager] profile patch 补不上 %1: %2")
						.arg(terminalName, error);
				else if (row == ExtensionRegistry::PatchEntryResult::Added)
					qInfo().noquote() << QStringLiteral("[ServerManager] profile patch: 已补上 %1").arg(terminalName);
			}

			// 顶栏"后台任务"入口：job 控制器（job/list 名册流、job/follow 输出、job/kill）。它只挂在
			// 官方 web bundle 里，缺行时名册流会收到 gateway/service-unavailable，顶栏计数恒为 0。
			const QString jobControllerName = QStringLiteral("@deepseek-ai/dsh-api-job-controller");
			const bool jobControllerAvailable =
				QFile::exists(profileDir + QStringLiteral("/node_modules/") + jobControllerName
					+ QStringLiteral("/package.json"))
				|| QFile::exists(appDir + QStringLiteral("/resources/server/node_modules/") + jobControllerName
					+ QStringLiteral("/package.json"));

			if (!jobControllerAvailable) {
				qWarning().noquote() << QStringLiteral("[ServerManager] 找不到 %1：顶栏的后台任务入口会一直空着"
					"（job/* 全 service-unavailable）").arg(jobControllerName);
			}
			else {
				QString error;
				const ExtensionRegistry::PatchEntryResult row = ExtensionRegistry::ensurePatchEntry(profileDir,
					QStringLiteral("job-controller"), jobControllerName,
					QStringLiteral("session header background jobs: job/list roster stream "
						"(job/list|follow|kill)"),
					&error);

				if (row == ExtensionRegistry::PatchEntryResult::Failed)
					qWarning().noquote() << QStringLiteral("[ServerManager] profile patch 补不上 %1: %2")
						.arg(jobControllerName, error);
				else if (row == ExtensionRegistry::PatchEntryResult::Added)
					qInfo().noquote() << QStringLiteral("[ServerManager] profile patch: 已补上 %1").arg(jobControllerName);
			}
		}
	}

	// 内置插件在服务端启动前装好（profile 生成或内置源码变更时装一次）；复用外部服务端时，
	// 新装的行要等它重启才被读到
	{
		const QString profileDir = dshHome + QStringLiteral("/profiles/web");
		migrateLegacyProfileRows(profileDir);
		ensureBuiltinPlugins(profileDir);
		ensureAgentPresets(profileDir);
	}

	reviveEmptyWorkspaceRegistry(dshHome);   // 必须在 node 起来之前改 workspace.json：引擎启动时才读它并决定是否 bootstrap

	launchBundledServer(nodePath, entryPath, dshEntry, cwd, dshHome);
}

void ServerManager::ensureAgentPresets(const QString& profileDir)
{
	if (profileDir.isEmpty())
		return;

	const QString appDir = QCoreApplication::applicationDirPath();
	const QString presetDir = appDir
		+ QStringLiteral("/resources/server/node_modules/@deepseek-ai/dsh-web-app/presets");
	const QString patchPath = profileDir + QStringLiteral("/cordis.patch.yml");

	if (!QFile::exists(patchPath))
		QFile::copy(QStringLiteral(":/ULinHub/server/harness/profiles/web/cordis.patch.yml"), patchPath);

	QFile patch(patchPath);
	if (!patch.open(QIODevice::ReadOnly)) {
		qWarning().noquote() << "[ServerManager] preset profile 不可读:" << patchPath;
		return;
	}
	QString content = QString::fromUtf8(patch.readAll());
	content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	patch.close();

	if (rewritePresetContent(content, presetDir, readWebAppVersion(appDir))) {
		QFile out(patchPath);
		if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			out.write(content.toUtf8());
			out.close();
			qInfo().noquote() << "[ServerManager] 已刷新内置 agent presets (standard/chat/ptc/minimal/cordis)";
		}
	}
}

bool ServerManager::migrateProfileForDsh03(const QString& profileDir, const QString& presetDir, const QString& revision)
{
	if (profileDir.isEmpty() || presetDir.isEmpty())
		return false;
	migrateLegacyProfileRows(profileDir);
	const QString patchPath = profileDir + QStringLiteral("/cordis.patch.yml");
	QFile patch(patchPath);
	if (!patch.open(QIODevice::ReadOnly))
		return false;
	QString content = QString::fromUtf8(patch.readAll());
	content.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
	patch.close();
	if (rewritePresetContent(content, presetDir, revision)) {
		QFile out(patchPath);
		if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate))
			return false;
		out.write(content.toUtf8());
		out.close();
	}
	return true;
}

void ServerManager::ensureBuiltinPlugins(const QString& profileDir)
{
	if (profileDir.isEmpty())
		return;

	// 内置插件清单：qrc 目录名 == node_modules 目录名 == patch 行的 id/name
	static const QStringList kBuiltinPlugins{ QStringLiteral("ulin-kit") };
	// 旧名字：ToolsFilterPlugin 是更早的目录名，tools-filter-plugin 是 v1 的名字。
	// 启动时清掉旧目录和旧 patch 行，避免同一个插件被加载两次。
	static const QStringList kLegacyBuiltinPlugins{
		QStringLiteral("ToolsFilterPlugin"),
		QStringLiteral("tools-filter-plugin") };

	const QString nodeModulesPath = profileDir + QStringLiteral("/node_modules");
	// 旧目录/旧 patch 行迁移到新名字，避免同一个插件被加载两次。
	for (const QString& legacyName : kLegacyBuiltinPlugins) {
		QDir legacyDir(nodeModulesPath + QLatin1Char('/') + legacyName);
		if (legacyDir.exists())
			legacyDir.removeRecursively();
		ExtensionRegistry::removePatchEntry(profileDir, legacyName);
	}
	for (const QString& pluginName : kBuiltinPlugins) {
		const QString sourceDir = QStringLiteral(":/ULinHub/") + pluginName;
		if (!QDir(sourceDir).exists()) {
			qWarning().noquote() << QStringLiteral("[ServerManager] 内置插件资源缺失（qrc 未包含？）: %1").arg(sourceDir);
			continue;
		}

		const QString revision = BuiltinMarker::sourceRevision(sourceDir);
		if (revision.isEmpty()) {
			qWarning().noquote() << QStringLiteral("[ServerManager] 内置插件内容不可读: %1").arg(sourceDir);
			continue;
		}

		const QString recorded = BuiltinMarker::recordedRevision(profileDir, pluginName);
		if (recorded == revision) {
			qDebug().noquote() << QStringLiteral("[ServerManager] 内置插件已装且未变更: %1 (rev %2)")
				.arg(pluginName, revision);
			continue;
		}

		QDir().mkpath(nodeModulesPath);

		QString error;
		if (!installBuiltinPlugin(profileDir, pluginName, &error)) {  // 装不上不阻断启动：插件缺席只是那项功能不可用
			qWarning().noquote() << QStringLiteral("[ServerManager] 内置插件安装失败 %1: %2").arg(pluginName, error);
			continue;
		}

		BuiltinMarker::recordRevision(profileDir, pluginName, revision);
		qInfo().noquote() << QStringLiteral("[ServerManager] 内置插件%1: %2 (rev %3)")
			.arg(recorded.isEmpty() ? QStringLiteral("已安装") : QStringLiteral("已更新")).arg(pluginName, revision);
	}
}

bool ServerManager::installBuiltinPlugin(const QString& profileDir, const QString& pluginName, QString* error)
{
	// 就地安装：qrc 插件目录进 node_modules 并补 patch 行（patch 统一走 ensurePatchEntry，它是行格式与判重的
	// 唯一所有者）。不走 ExtensionLoader —— 那是用户装 .ext 的通路（解归档 + 必须带 main.dll）
	const QString sourceDir = QStringLiteral(":/ULinHub/") + pluginName;
	const QString destDir = profileDir + QStringLiteral("/node_modules/") + pluginName;
	if (!materializePluginFiles(sourceDir, destDir, error))
		return false;

	return ExtensionRegistry::ensurePatchEntry(profileDir, pluginName, pluginName, QString(), error)
		!= ExtensionRegistry::PatchEntryResult::Failed;
}

void ServerManager::launchBundledServer(const QString& nodePath, const QString& entryPath, const QString& dshEntry, const QString& cwd, const QString& dshHome)
{
	// 不探测、不挑端口：进程以 --port 0 起随机端口；真正的 baseUrl 由 handleServerOutput() 从服务端
	// 打印的认证 URL 里解析出来再发布
	const QString appDir = QCoreApplication::applicationDirPath();

	m_serverProcess = new QProcess(this);
	m_serverProcess->setProcessChannelMode(QProcess::MergedChannels);

	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.insert(QStringLiteral("DSH_HOME"), dshHome);

	// 让 server 进程内也能解析 pnpm：GUI 启动的进程没有 shell PATH —— 用内嵌 node 跑 pnpm，
	// 建一个本地 shim 并加进 PATH（已存在则覆盖成当前入口）。
	{
		const QString nodeExe = QDir::toNativeSeparators(nodePath);

		// ⚠️ pnpm 包里 dist/pnpm.mjs 是坏 stub（SyntaxError: Unexpected end of input）；
		// 真正能跑的完整 bundle 在 artifacts/exe/dist/pnpm.mjs（--version = 11.21.0）。
		// 这里给 server 进程的 PATH shim 必须指向完整 bundle，否则 dshmarket 的 /install
		// 会在 pnpm 探测阶段直接 502。PluginMarketInstaller 已用同一个路径。
		QString pnpmEntryPath = appDir
			+ QStringLiteral("/resources/server/node_modules/pnpm/artifacts/exe/dist/pnpm.mjs");
		if (!QFile::exists(pnpmEntryPath))
			pnpmEntryPath = appDir + QStringLiteral("/resources/server/node_modules/pnpm/bin/pnpm.cjs");
		const QString pnpmEntry = QDir::toNativeSeparators(pnpmEntryPath);
		const QString binDir = QDir::toNativeSeparators(dshHome + QStringLiteral("/.desktop-bin"));
		QDir().mkpath(binDir);
		const QString pnpmPath = binDir + QStringLiteral("/pnpm");
		const QString shimText = QStringLiteral("#!/bin/sh\nexec \"%1\" \"%2\" \"$@\"\n")
			.arg(nodeExe, pnpmEntry);

		bool shimNeedsWrite = true;
		QFile oldShim(pnpmPath);
		if (oldShim.open(QIODevice::ReadOnly)) {
			shimNeedsWrite = QString::fromUtf8(oldShim.readAll()).trimmed()
				!= shimText.trimmed();
			oldShim.close();
		}
		if (shimNeedsWrite) {
			QFile shim(pnpmPath);
			if (shim.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
				shim.write(shimText.toUtf8());
				shim.close();
			}
			QFile::setPermissions(pnpmPath,
				QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
				| QFile::ReadGroup | QFile::ExeGroup
				| QFile::ReadOther | QFile::ExeOther);
		}

		QString path = env.value(QStringLiteral("PATH"));
		const QString nodeDir = QDir::toNativeSeparators(appDir + QStringLiteral("/resources/server"));
		if (!path.isEmpty())
			path = nodeDir + QLatin1Char(':') + binDir + QLatin1Char(':') + path;
		else
			path = nodeDir + QLatin1Char(':') + binDir;
		env.insert(QStringLiteral("PATH"), path);
	}

	// 服务端进程必须有**可写的 TEMP**：本机上 %LOCALAPPDATA%\Temp 对捆绑的 node 会 EPERM（dsh-spill-local
	// 的 mkdtemp 失败 → "plugin tree failed to load" → 进程 code=1 秒退，表现为"服务端起不来 / baseUrl 为空 /
	// Protocol \"\" is unknown"）；故把 TEMP/TMP 指到应用目录下自建目录，绕开机器 Temp 策略、不依赖用户环境
	{
		const QString tempDir = appDir + QStringLiteral("/temp");
		QDir().mkpath(tempDir);
		const QString nativeTemp = QDir::toNativeSeparators(tempDir);
		env.insert(QStringLiteral("TEMP"), nativeTemp);
		env.insert(QStringLiteral("TMP"), nativeTemp);
		env.insert(QStringLiteral("TMPDIR"), nativeTemp);
	}

	m_serverProcess->setProcessEnvironment(env);
	m_serverProcess->setWorkingDirectory(cwd);

	// 连接登记走 dshRegister：id 固定（ServerManager.NNN），扩展接管时可凭 id 取回并断开这些连接
	dshRegister("ServerManager.001", m_serverProcess, &QProcess::readyReadStandardOutput, this, &ServerManager::handleServerOutput);
	dshRegister("ServerManager.002", m_serverProcess, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
		this, &ServerManager::handleServerFinished);
	dshRegister("ServerManager.003", m_serverProcess, &QProcess::errorOccurred,
		this, [this](QProcess::ProcessError error) {
			if (error != QProcess::FailedToStart)  // FailedToStart 不伴随 finished，不接这条初始化遮罩会永远挂着
				return;
			qWarning().noquote() << QStringLiteral("[ServerManager] 服务端进程启动失败:")
				<< m_serverProcess->errorString();
			emit errorLine(qtTrId("server_proc_start_failed"));   // errorString 已在上一条 qWarning 里
		});
	dshRegister("ServerManager.004", m_serverProcess, &QProcess::readyReadStandardError, this, &ServerManager::handleServerErrorOutput);

#ifdef Q_OS_LINUX
	// 独立进程组：退出时对 -pgid 发信号，node 自己起的终端 shell / MCP 子进程一起收掉。
	// PDEATHSIG 兜底父进程被强杀的情况（内核在父线程退出时给 node 发 SIGTERM）。
	m_serverProcess->setChildProcessModifier([]() {
		::setsid();
		::prctl(PR_SET_PDEATHSIG, SIGTERM);
	});
#endif

	m_serverProcess->start(nodePath, QStringList{ entryPath, dshEntry, QStringLiteral("web"),
		QStringLiteral("--port"), QStringLiteral("0") });

#ifdef Q_OS_LINUX
	m_processGroup = m_serverProcess->processId();
#endif

	// Windows 上这里把 node 拉进 Job Object；Linux 用上面的 setsid 进程组替代。
	adoptIntoExitJob(m_serverProcess->processId());
	qInfo().noquote() << QStringLiteral("[ServerManager] bundled server process started");
}

void ServerManager::handleServerOutput()
{
	if (!m_serverProcess)
		return;

	while (m_serverProcess->canReadLine()) {
		const QString line = QString::fromUtf8(m_serverProcess->readLine()).trimmed();
		emit outputLine(line);

		// dsh web 打印的认证 URL 带启动令牌，客户端必须整段抓下来换认证 cookie（0.1.5 起 /api 需要它，
		// 缺了 401）；裸地址说明服务端不是 0.1.5，明确报错
		QRegularExpression re(QStringLiteral("dsh web:\\s*(http://127\\.0\\.0\\.1:\\d+)(/\\?token=)?([^\\s]*)"));
		const QRegularExpressionMatch match = re.match(line);

		if (match.hasMatch()) {
			const QString printed = match.captured(1) + match.captured(2) + match.captured(3);
			const QUrl parsed(printed);
			const int port = parsed.port();
			const bool hasToken = QUrlQuery(parsed).hasQueryItem(QStringLiteral("token"));

			if (!hasToken) {
				qWarning().noquote() << QStringLiteral("[ServerManager] 服务端未提供认证令牌（不是 dsh 0.1.5？）: %1").arg(printed);
				emit errorLine(qtTrId("server_auth_token_missing"));
				return;
			}

			qDebug().noquote() << QStringLiteral("[ServerManager] 服务端端口: %1（认证令牌: 有）").arg(port);
			publishBaseUrl(parsed);
			continue;
		}

		if (line.contains(QStringLiteral("error"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("failed"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("uncaught"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("exception"), Qt::CaseInsensitive)) {
			emit errorLine(line);
		}
	}
}

void ServerManager::handleServerFinished(int exitCode, QProcess::ExitStatus exitStatus)
{
	// 只负责转发：是"启动失败"还是"重启 / 接管 / 退出"引起的，由 ClientRuntime 判断
	qInfo().noquote() << QStringLiteral("[ServerManager] server finished, code=") << exitCode;
	emit finished(exitCode, exitStatus);
}

void ServerManager::handleServerErrorOutput()
{
	if (!m_serverProcess)
		return;

	while (m_serverProcess->canReadLine()) {
		const QString line = QString::fromUtf8(m_serverProcess->readLine()).trimmed();
		if (line.isEmpty())
			continue;
		qWarning().noquote() << QStringLiteral("[DSH Server][stderr]") << line;
		emit outputLine(line);

		// 初始化期（baseUrl 还没发布）stderr 出现任何内容都算启动失败信号，转 errorLine 收掉初始化遮罩；
		// 跑起来之后只有错误关键词行才上报，免得正常 warning 刷系统消息
		if (m_baseUrl.isEmpty()
			|| line.contains(QStringLiteral("error"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("failed"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("uncaught"), Qt::CaseInsensitive)
			|| line.contains(QStringLiteral("exception"), Qt::CaseInsensitive))
			emit errorLine(line);
	}
}
