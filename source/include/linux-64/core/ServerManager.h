#pragma once

// 内置 DSH 服务端进程的生命周期：拉起 / 重启 / 移交给下一个窗口。
// 退出保证：Windows 侧把 node 进程拉进带 JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE 的 Job Object，
// 本进程无论怎么没了（正常退出 / 崩溃 / 被强杀）内核都会连带杀掉它；Linux 侧用 setsid 独立
// 进程组，退出时对 -pgid 发 SIGTERM/SIGKILL。正常退出那条另走 aboutToQuit → stopForExit。

#include <QObject>
#include <QProcess>
#include <QString>
#include <QUrl>

class ServerManager : public QObject
{
	Q_OBJECT

public:
	explicit ServerManager(QObject* parent = nullptr);
	~ServerManager() override;

	void start(const QUrl& initialBaseUrl = QUrl(), QProcess* initialServerProcess = nullptr);  // 传入已有 baseUrl/进程则复用
	void restart();

	// 后端接管：停掉内置进程并置接管标记；幂等，重复接管是常态
	void stopForTakeover();

	// 正常退出（aboutToQuit）调用：结束内置引擎并关掉 Job Object 句柄。幂等，重复调用是常态。
	// 只动本进程自己起的那个 PID / 那个 job 里的进程，绝不按镜像名去杀 node。
	void stopForExit();

	// 接管态跨窗口存活，故标记做进程级静态；接管态下 start/restart 为 no-op
	static void setTakenover(bool takenover);

	QProcess* takeProcess();
	QString dshHome() const;
	bool isRestarting() const;

	// 内置进程的 cwd，也是默认工作区 `<exe>/resources/server/launch-root`；会话不带 workspaceId 时也落到这里，
	// 客户端补建"默认工作区"必须用同一个路径。
	QString defaultWorkspacePath() const;

	// 出厂 settings.yaml：只在缺失时写；留空配置以使用服务端适配器自带的模型目录
	static bool ensureFactorySettings(const QString& dshHome);

	// 按给定的 preset 目录和 DSH 版本迁移 profile（旧行清理、Token Provider、managed presets）。
	// 单独抽出来便于单元测试，不依赖 applicationDirPath。
	static bool migrateProfileForDsh03(const QString& profileDir, const QString& presetDir, const QString& revision);

signals:
	void baseUrlReady(const QUrl& url);
	void outputLine(const QString& line);
	void errorLine(const QString& line);
	void finished(int exitCode, QProcess::ExitStatus exitStatus);

private:
	void startBundledServer();

	// m_restarting 须先于 emit 落地，否则重启后界面一直转圈
	void publishBaseUrl(const QUrl& url);

	// 台账记 revision：只首次装，源码变了才重装
	void ensureBuiltinPlugins(const QString& profileDir);
	void ensureAgentPresets(const QString& profileDir);
	bool installBuiltinPlugin(const QString& profileDir, const QString& pluginName, QString* error);
	void launchBundledServer(const QString& nodePath, const QString& entryPath, const QString& dshEntry, const QString& cwd, const QString& dshHome);
	void handleServerOutput();

	// 服务端致命错误大多打 stderr；不接这条，启动失败时客户端毫无感知，初始化遮罩会一直挂着
	void handleServerErrorOutput();
	void handleServerFinished(int exitCode, QProcess::ExitStatus exitStatus);

	void stopBundledServer(const QString& reason);

	// 建 KillOnJobClose 的 Job Object（只建一次；建失败不致命，日志里会记一条，退出时只剩 aboutToQuit 兜底）
	bool ensureExitJob();

	// 把刚起的 node 拉进 job：它之后自己起的子进程（终端 shell / MCP 服务…）会自动继承同一条规则
	void adoptIntoExitJob(qint64 pid);

	// TerminateJobObject：job 里所有进程一起结束；没有 job 时返回 false 交给 taskkill /T
	bool terminateExitJob();

	// 关句柄 ⇒ KILL_ON_JOB_CLOSE 触发，把还活着的（比如 TerminateJobObject 之后又冒出来的）一并带走
	void closeExitJob();

	QProcess* m_serverProcess = nullptr;

	// Linux：内置 node 的进程组 id（setsid 后 = node pid）；退出时对 -pgid 发信号，连带终端 shell / MCP 子进程。
	qint64 m_processGroup = -1;
	QString m_dshHome;
	bool m_restarting = false;
	QUrl m_baseUrl;

	// Windows：Job Object 句柄（关句柄触发 KILL_ON_JOB_CLOSE）；Linux 走上面的进程组，这里恒为空
	void* m_exitJob = nullptr;

	// takeProcess 把进程移交出去后就不能关 job 了（关句柄会连带杀掉别人接手的那棵进程树）
	bool m_processHandedOff = false;
};
