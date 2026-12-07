#include "common/session/SessionService.h"

#include "common/agent/dsh/DshApiClient.h"
#include "network/SessionCommands.h"
#include "common/util/Logger.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QHash>
#include <QJsonObject>
#include <memory>

namespace
{
	const char* const kSessionListMethod = "session/list";
	const char* const kSessionCreateMethod = "session/create";
}

void SessionService::refreshSessions(DshApiClient* api, SessionCatalog* catalog, const std::function<void(const QString& autoSelectSessionId)>& onReady, const std::function<void(const DshApiClient::RpcError& error)>& onError)
{
	if (!api || !catalog)
		return;

	auto state = std::make_shared<SessionListSnapshot>();

	auto applySnapshot = [api, catalog, state, onReady, onError]() {
		catalog->applySnapshot(*state);
		if (!state->sessionsOk) {
			if (onError)
				onError(DshApiClient::RpcError{ state->errorCode, state->errorMessage });
			return;
		}

		const QString autoSelectId = catalog->autoSelectSessionId();

		TimingLogger::mark(QStringLiteral("session/list loaded (%1 items)").arg(state->sessions.size()));
		if (onReady)
			onReady(autoSelectId);
		};

	api->callMethod(QLatin1String(kSessionListMethod), SessionCommands::sessionList(),
		[state, applySnapshot](const QJsonObject& value) {
			const QJsonArray items = value.value(QStringLiteral("items")).toArray();
			state->sessions = items;
			state->sessionsOk = true;
			state->workspacesOk = false;   // 保持 false：让 catalog 保留 workspace/follow 给的基线分组
			applySnapshot();
		},
		[state, applySnapshot](const DshApiClient::RpcError& error) {
			state->errorCode = error.code;
			state->errorMessage = error.message;
			state->sessionsOk = false;
			applySnapshot();
		});
}

void SessionService::createSession(DshApiClient* api, const QString& workspaceId, const std::function<void(const QString& sessionId)>& onCreated, const std::function<void(const DshApiClient::RpcError& error)>& onError)
{
	if (!api)
		return;

	api->callMethod(QLatin1String(kSessionCreateMethod), SessionCommands::sessionCreate(workspaceId),
		[onCreated](const QJsonObject& value) {
			const QString sid = value.value(QStringLiteral("sessionId")).toString();
			if (sid.isEmpty())
				return;
			if (onCreated)
				onCreated(sid);
		},
		[onError](const DshApiClient::RpcError& error) {
			if (onError)
				onError(error);
		});
}

void SessionService::refreshTitles(DshApiClient* api, const std::function<void(const QString& sessionId, const QString& title)>& onTitle)
{
	if (!api)
		return;

	api->callMethod(QLatin1String(kSessionListMethod), SessionCommands::sessionList(),
		[onTitle](const QJsonObject& value) {
			const QJsonArray items = value.value(QStringLiteral("items")).toArray();
			for (const auto& item : items) {
				const QJsonObject session = item.toObject();
				const QString sid = session.value(QStringLiteral("sessionId")).toString();
				if (sid.isEmpty())
					continue;

				const QString label = SessionCatalog::projectionTitle(session);
				if (label.isEmpty())
					continue;
				if (onTitle)
					onTitle(sid, label);
			}
		},
		[](const DshApiClient::RpcError&) {});
}

void SessionService::refreshRunningStates(DshApiClient* api, SessionCatalog* catalog, const std::function<void(bool changed)>& onChanged)
{
	if (!api || !catalog)
		return;

	api->callMethod(QLatin1String(kSessionListMethod), SessionCommands::sessionList(),
		[catalog, onChanged](const QJsonObject& value) {
			const QJsonArray items = value.value(QStringLiteral("items")).toArray();
			const bool changed = catalog->applyRunningStates(items);
			if (onChanged)
				onChanged(changed);
		},
		[](const DshApiClient::RpcError&) {
			// 轻量刷新失败不打扰用户：顶栏状态保持旧值，等下一次触发。
		});
}

void SessionService::deleteSessionData(const QString& dshHome, const QString& sessionId)
{
	if (dshHome.isEmpty() || sessionId.isEmpty())
		return;

	// 会话目录形如 dshHome/sessions/<encoded-cwd>/session-<id>，按目录名精确匹配，
	// 避免误删同前缀的其他会话。
	const QString root = dshHome + QStringLiteral("/sessions");
	QDirIterator it(root, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString path = it.next();
		if (QFileInfo(path).fileName() == sessionId) {
			QDir(path).removeRecursively();
			return;
		}
	}
}

void SessionService::clearAllSessionData(const QString& dshHome)
{
	if (dshHome.isEmpty())
		return;

	QDir sessionsDir(dshHome + QStringLiteral("/sessions"));
	if (sessionsDir.exists()) {
		sessionsDir.removeRecursively();
		sessionsDir.mkpath(QStringLiteral("."));
	}

	// 本次运行内的分组不受影响 —— 注册表活在服务端进程内存里，每次变更都会重新写盘
	// （dsh-storage-json 的 putRecord → publish），所以"连当前运行的工作区一起清"要走 workspace/delete。
	// 默认工作区不在这里补，由 ClientRuntime::resolveSessionWorkspace() 在缺分组时补建。
	QFile::remove(dshHome + QStringLiteral("/storages/workspace.json"));
}
