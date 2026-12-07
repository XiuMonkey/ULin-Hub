#pragma once

// 补全「DSH 插件 → 命名管道 → DllCaller」的调用链：GUI 线程调度，工作线程只调 callTool，结果回投 GUI 写 socket。
// 停止/重载顺序：停收 → 清队列 → 等在途 → 卸 DLL；QLocalSocket 与 HostExports 均要求 GUI 线程。

#include "ExtensionSystem/DllCaller.h"

#include <QAtomicInt>
#include <QJsonObject>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QStringList>

class DshNamedPipeBridge;
class QLocalSocket;
class QThreadPool;

class ExtensionToolHost : public QObject
{
	Q_OBJECT

public:
	explicit ExtensionToolHost(QObject* parent = nullptr);
	~ExtensionToolHost() override;

	// profileDir = <DSH_HOME>/profiles/web（extensions/ 与 node_modules/ 都在它下面）。
	// 先装载已安装扩展的描述/DLL，再启动管道监听。失败返回 false，原因见 errorString。
	// 幂等：已运行则直接返回 true。
	bool start(const QString& profileDir, const QString& pipeName = QStringLiteral("ulinhub-bridge"));

	void stop();  // 停收 + 清队列 + 等在执行的任务（上限 kDrainTimeoutMs）→ 关管道。幂等。

	void reload();  // 扩展安装/移除后重扫 profile：暂停收新请求 → 等在途 → 卸全部 → 重新装载 → 恢复。 会短暂阻塞 GUI 线程（卸载本身还要等在途调用归零，见 DllCaller::unloadLibrary）。

	// 移除某个扩展前调用：卸载它的 DLL 并释放文件占用（Windows 不释放就删不掉目录）。
	// 返回 false = 该扩展本来就没被装载（不算错误，调用方照常删目录即可）。
	bool unloadExtension(const QString& name);

	bool isRunning() const { return m_running; }
	QString errorString() const { return m_error; }

	QStringList loadedTools() const;  // 当前已装载扩展暴露的工具名（诊断/测试用；加锁读）

	int inFlight() const;  // 已提交、还没回包的请求数（诊断用）

private:
	void onRequestReceived(int id, const QString& tool, const QJsonObject& args, QLocalSocket* socket);
	void respond(int id, bool ok, const QJsonObject& result, const QString& error, const QPointer<QLocalSocket>& socket);

	bool drainPending();  // 清掉还没开始的、等在执行的；返回是否在时限内排空

	static constexpr int kDrainTimeoutMs = 3000;

	static constexpr int kMaxThreads = 6;  // 专用池上限：不同 DLL/COM 之间并行；同一个 DLL 仍由 DllCaller 的 runMutex 串行。

	DshNamedPipeBridge* m_bridge = nullptr;
	DllCaller m_caller;
	QThreadPool* m_pool = nullptr;
	QString m_profileDir;
	QString m_error;
	bool m_running = false;
	bool m_draining = false;   // true = 暂停收新请求（stop()/reload() 期间），onRequestReceived 直接回错
	QAtomicInt m_inFlight;     // 已提交、还没回包的请求数
};
