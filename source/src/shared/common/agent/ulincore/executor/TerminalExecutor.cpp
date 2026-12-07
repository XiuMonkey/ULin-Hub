#include "common/agent/ulincore/executor/TerminalExecutor.h"

#include "common/agent/ulincore/executor/NativeExecutor.h"

#include <QByteArray>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QStringList>

#include <memory>

namespace UlinCore
{
namespace
{
	constexpr int kStartTimeoutMs = 5000;
	constexpr int kKillWaitMs = 2000;
	constexpr int kDefaultTimeoutMs = 30000;
	constexpr int kMaxTimeoutMs = 300000;
	constexpr int kMinTimeoutMs = 1000;
	constexpr int kDefaultMaxOutputBytes = 262144;
	constexpr int kMinOutputBytes = 4096;
	constexpr int kMaxOutputBytes = 1048576;

	// 工作区根目录取 canonical 路径，失败时退化为 clean 后的绝对路径。
	QString cleanRoot(const QString& root)
	{
		if (root.trimmed().isEmpty())
			return QDir::currentPath();
		const QString canonical = QFileInfo(root).canonicalFilePath();
		return canonical.isEmpty() ? QDir::cleanPath(QDir(root).absolutePath()) : canonical;
	}

	// 默认把路径钉死在 workspaceRoot 里；完全权限下允许工作区外路径。
	QString resolveInside(const QString& root, const QString& raw, bool allowFullAccess, QString* error)
	{
		const QString value = raw.trimmed().isEmpty() ? QStringLiteral(".") : raw.trimmed();
		const QDir rootDir(root);
		const QString candidate = QDir::isAbsolutePath(value)
			? QDir::cleanPath(value)
			: rootDir.absoluteFilePath(value);

		const QFileInfo info(candidate);
		QString canonical = info.canonicalFilePath();
		if (canonical.isEmpty()) {
			// 路径还不存在：用父目录的 canonical 路径拼回来。
			const QDir parent(info.absolutePath());
			QString parentCanonical = parent.canonicalPath();
			if (parentCanonical.isEmpty())
				parentCanonical = QDir::cleanPath(parent.absolutePath());
			canonical = QDir(parentCanonical).absoluteFilePath(info.fileName());
		}

		if (allowFullAccess)
			return canonical;

		// 统一用 '/' 比较；Windows 下大小写不敏感，且兼容根目录 / 盘符根。
		const QString normalizedRoot = QDir::fromNativeSeparators(cleanRoot(root));
		const QString normalizedCandidate = QDir::fromNativeSeparators(canonical);
		QString rootPrefix = normalizedRoot;
		if (!rootPrefix.endsWith(QLatin1Char('/')))
			rootPrefix += QLatin1Char('/');
#ifdef Q_OS_WIN
		const Qt::CaseSensitivity cs = Qt::CaseInsensitive;   // Windows 路径
#else
		const Qt::CaseSensitivity cs = Qt::CaseSensitive;
#endif
		const bool inside = normalizedCandidate.compare(normalizedRoot, cs) == 0
			|| normalizedCandidate.startsWith(rootPrefix, cs);
		if (!inside) {
			if (error)
				*error = QStringLiteral("path escapes workspace: ") + raw;
			return QString();
		}
		return canonical;
	}

	// 边等边读：每个通道最多保留 limit 字节，多余数据丢弃但标记截断，
	// 避免子进程大量输出把进程内存撑爆。
	void drainChannel(QProcess& process, QProcess::ProcessChannel channel, qint64 limit,
		QByteArray* sink, bool* truncated)
	{
		const QByteArray chunk = channel == QProcess::StandardOutput
			? process.readAllStandardOutput()
			: process.readAllStandardError();
		if (chunk.isEmpty())
			return;

		if (sink->size() >= limit) {
			*truncated = true;
			return;
		}
		const qint64 room = limit - sink->size();
		if (chunk.size() > room) {
			sink->append(chunk.constData(), static_cast<int>(room));
			*truncated = true;
		} else {
			sink->append(chunk);
		}
	}

	void drainProcess(QProcess& process, qint64 limit,
		QByteArray* stdoutBytes, bool* stdoutTruncated,
		QByteArray* stderrBytes, bool* stderrTruncated)
	{
		drainChannel(process, QProcess::StandardOutput, limit, stdoutBytes, stdoutTruncated);
		drainChannel(process, QProcess::StandardError, limit, stderrBytes, stderrTruncated);
	}

	QString decodeOutput(const QByteArray& bytes)
	{
#ifdef Q_OS_WIN
		return QString::fromLocal8Bit(bytes);
#else
		return QString::fromUtf8(bytes);
#endif
	}

	QString truncationMarker(bool truncated)
	{
		return truncated ? QStringLiteral("\n... (truncated)") : QString();
	}

	QString outputSection(const QString& stdoutText, bool stdoutTruncated,
		const QString& stderrText, bool stderrTruncated)
	{
		QString text = QStringLiteral("stdout:\n");
		text += stdoutText;
		text += truncationMarker(stdoutTruncated);
		text += QStringLiteral("\nstderr:\n");
		text += stderrText;
		text += truncationMarker(stderrTruncated);
		return text;
	}

	QJsonObject terminalData(int exitCode, const QString& stdoutText, bool stdoutTruncated,
		const QString& stderrText, bool stderrTruncated, bool timedOut, qint64 durationMs)
	{
		return QJsonObject{
			{ QStringLiteral("exitCode"), exitCode },
			{ QStringLiteral("stdout"), stdoutText },
			{ QStringLiteral("stderr"), stderrText },
			{ QStringLiteral("timedOut"), timedOut },
			{ QStringLiteral("durationMs"), static_cast<double>(durationMs) },
			{ QStringLiteral("truncated"), stdoutTruncated || stderrTruncated },
			{ QStringLiteral("stdoutTruncated"), stdoutTruncated },
			{ QStringLiteral("stderrTruncated"), stderrTruncated }
		};
	}

	ExecuteResult terminalFailure(const QString& error)
	{
		ExecuteResult result = ExecuteResult::failure(error);
		result.kind = QStringLiteral("terminal");
		return result;
	}
} // namespace

ExecuteResult UlinCoreTerminalExecutor::execute(const QJsonObject& args, const ExecutorContext& ctx)
{
	if (!ctx.allowShell)
		return terminalFailure(QStringLiteral("terminal is disabled (allowShell=false)"));

	const QString command = args.value(QStringLiteral("command")).toString();
	if (command.trimmed().isEmpty())
		return terminalFailure(QStringLiteral("command is empty"));

	const QString rawCwd = args.value(QStringLiteral("cwd")).toString(QStringLiteral("."));
	const QString root = cleanRoot(ctx.workspaceRoot);
	QString pathError;
	const QString cwd = resolveInside(root, rawCwd, ctx.allowFullAccess, &pathError);
	if (cwd.isEmpty())
		return terminalFailure(pathError);

	const QFileInfo cwdInfo(cwd);
	if (!cwdInfo.exists() || !cwdInfo.isDir())
		return terminalFailure(QStringLiteral("working directory does not exist or is not a directory: ") + rawCwd);

	const int timeoutMs = qBound(kMinTimeoutMs,
		args.value(QStringLiteral("timeoutMs")).toInt(kDefaultTimeoutMs), kMaxTimeoutMs);
	const int maxOutputBytes = qBound(kMinOutputBytes,
		args.value(QStringLiteral("maxOutputBytes")).toInt(kDefaultMaxOutputBytes), kMaxOutputBytes);

	QProcess process;
	process.setProcessChannelMode(QProcess::SeparateChannels);
	process.setWorkingDirectory(cwd);
	process.setProcessEnvironment(QProcessEnvironment::systemEnvironment());

#ifdef Q_OS_WIN

	// cmd.exe 对命令行的解析方式不标准；用 native arguments 原样传入，
	// 避免 Qt 的通用参数引用/转义破坏引号、重定向和 & 等 shell 语法。
	process.setProgram(QStringLiteral("cmd.exe"));
	process.setNativeArguments(QStringLiteral("/D /S /C ") + command);
	process.start();
#else
	process.start(QStringLiteral("/bin/sh"), QStringList{
		QStringLiteral("-lc"),
		command
	});
#endif

	if (!process.waitForStarted(kStartTimeoutMs))
		return terminalFailure(QStringLiteral("failed to start terminal command: ") + process.errorString());

	// 不向命令提供 stdin，避免交互式命令一直等输入直到超时。
	process.closeWriteChannel();

	QElapsedTimer timer;
	timer.start();

	QByteArray stdoutBytes;
	QByteArray stderrBytes;
	bool stdoutTruncated = false;
	bool stderrTruncated = false;
	bool timedOut = false;

	while (process.state() != QProcess::NotRunning) {
		drainProcess(process, maxOutputBytes, &stdoutBytes, &stdoutTruncated, &stderrBytes, &stderrTruncated);

		const qint64 remaining = static_cast<qint64>(timeoutMs) - timer.elapsed();
		if (remaining <= 0) {
			timedOut = true;
			break;
		}
		// 最多等 100ms，保证超时判断及时，也保持输出持续被读走。
		if (!process.waitForReadyRead(static_cast<int>(qMin<qint64>(remaining, 100))))
			process.waitForFinished(0);
	}

	if (timedOut) {
		process.kill();
		process.waitForFinished(kKillWaitMs);
	} else {
		process.waitForFinished(0);
	}
	drainProcess(process, maxOutputBytes, &stdoutBytes, &stdoutTruncated, &stderrBytes, &stderrTruncated);

	const qint64 durationMs = timer.elapsed();
	const QString stdoutText = decodeOutput(stdoutBytes);
	const QString stderrText = decodeOutput(stderrBytes);

	if (timedOut) {
		QString message = QStringLiteral("terminal command timeout after %1 ms").arg(timeoutMs);
		if (!stdoutText.isEmpty() || !stderrText.isEmpty()) {
			message += QLatin1Char('\n');
			message += outputSection(stdoutText, stdoutTruncated, stderrText, stderrTruncated);
		}
		ExecuteResult result = terminalFailure(message);
		result.data = terminalData(process.exitCode(), stdoutText, stdoutTruncated,
			stderrText, stderrTruncated, true, durationMs);
		return result;
	}

	if (process.exitStatus() != QProcess::NormalExit) {
		QString message = QStringLiteral("terminal process crashed (exit code %1)").arg(process.exitCode());
		if (!stdoutText.isEmpty() || !stderrText.isEmpty()) {
			message += QLatin1Char('\n');
			message += outputSection(stdoutText, stdoutTruncated, stderrText, stderrTruncated);
		}
		ExecuteResult result = terminalFailure(message);
		result.data = terminalData(process.exitCode(), stdoutText, stdoutTruncated,
			stderrText, stderrTruncated, false, durationMs);
		return result;
	}

	// 退出码非 0 仍然是“命令跑完了”：由调用方（模型/链路）自行判断。
	QString content = QStringLiteral("exitCode: ");
	content += QString::number(process.exitCode());
	content += QLatin1Char('\n');
	content += outputSection(stdoutText, stdoutTruncated, stderrText, stderrTruncated);
	return ExecuteResult::success(content,
		terminalData(process.exitCode(), stdoutText, stdoutTruncated,
			stderrText, stderrTruncated, false, durationMs),
		QStringLiteral("terminal"));
}

void registerTerminalExecutor(UlinCoreNativeRegistry& registry)
{
	registry.add(QStringLiteral("builtin.terminal"), std::make_shared<UlinCoreTerminalExecutor>());
}
} // namespace UlinCore
