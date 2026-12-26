#include "TestPluginMarketBehavior.h"

// TestPluginMarketBehavior.cpp 覆盖插件市场“从加载市场数据到操作收尾”的行为链：
// 认证握手 → registry/installed 刷新 → 安装任务 → 构建脚本批准重试 →
// 重启服务加载 → 升级/卸载，以及失败回执和 pnpm store 自愈。
// 这里刻意不做真实 pnpm 下载：网络、pnpm、dshmarket 服务端依赖都不稳定，
// 但客户端发出的 URL、query token、Origin、JSON body 和状态机都必须真实执行。
// LocalMarketServer 用 QTcpServer 实现 /dsh-market/* 的最小协议子集：
// registry 返回 source=live，install 成功把 name 写进 installed，restart 才写 loadedPlugins，
// ignoredBuilds 会走 approval 分支，500 响应用来校验错误任务与诊断日志。
// DshApiClient 的 mux 连接也按 RFC 6455 完成一次真实握手，避免它不断重连干扰断言。
// 每个测试都使用独立的临时端口与内存状态，不读取正式 intents、sessions 或 profile。
// 断言尽量同时检查“控制器可观察状态”和“服务端收到的请求”，防止只在 UI 层假成功。
// 用例名与 TestPluginMarketBehavior.h 的 slot 一一对应，控制台会自动发现并列出。

#include "TestTempDir.h"
#include "common/agent/dsh/DshApiClient.h"
#include "common/agent/dsh/pluginmarket/PluginMarketController.h"
#include "common/agent/dsh/pluginmarket/PluginMarketModel.h"
#include "common/agent/dsh/pluginmarket/PnpmStore.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkProxy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QUrl>
#include <QUrlQuery>
#include <QSet>

#include <functional>

namespace
{
// 插件市场行为测试的网络边界：
// - 不访问公网、不运行真实 pnpm，也不读写正式 profile；测试用 DshApiClient 指向本机
//   QTcpServer，真实发出与正式版本相同的 HTTP 请求。
// - LocalMarketServer 按 dshmarket 的 /dsh-market/* 契约返回 JSON，并在内存中维护
//   installed / loadedPlugins / blockedBuilds 状态，用来模拟“安装成功”“服务重启后
//   新插件才被加载”“构建脚本被拦下，批准后才安装”等服务端行为。
// - 握手成功后才创建 PluginMarketController，因此控制器构造时看到的 authenticated()
//   为真，不会进入 400ms 重试 refresh() 的路径。
// - 测试用例检查控制器的 Q_PROPERTY/Q_INVOKABLE 可观察结果（marketItems、
//   installedItems、installTasks、status、busy、blockedBuilds），同时核对服务端实际收到的
//   method/path/query/header/body；不依赖 UI 文案翻译是否加载。
// - 每个用例创建独立的 LocalMarketServer 与 DshApiClient，退出作用域时先销毁控制器，
//   再关闭 DshApiClient 的 QWebSocket，最后 LocalMarketServer 断开残余 socket。
// - 测试只在本机回环端口通信；失败时依靠 QTest 的断言行号与 QINFO 日志定位。
// 测试里真正发给本机模拟服务的 HTTP 请求；记录原始 target/header 以验证协议细节。
// query 保留原始字节，供断言 launch token 确实随每个市场请求发出。
struct MarketRequest
{
	QByteArray method;
	QString path;
	QByteArray rawTarget;
	QByteArray query;
	QMap<QByteArray, QByteArray> headers;
	QByteArray body;

	QJsonObject json() const
	{
		return QJsonDocument::fromJson(body).object();
	}
};

// 等待异步网络回路推进；QTest::qWait 会处理该线程的事件队列。
bool waitFor(const std::function<bool()>& predicate, int timeoutMs = 5000)
{
	QElapsedTimer timer;
	timer.start();
	while (!predicate()) {
		if (timer.elapsed() >= timeoutMs)
			return false;
		QTest::qWait(10);
	}
	return true;
}

// 本机模拟的 dshmarket 服务：支持宿主启动令牌握手、WebSocket 升级（供 DshApiClient 打开 mux）
// 以及 /dsh-market/* 的 registry、installed、status、install、update、uninstall、restart、
// approve-builds、logs。安装会更新内存中的 installed 集合，restart 才把它标成已加载。
// 这样测试不需要真实网络、pnpm 或用户正式 profile，也能走完整 HTTP/控制器路径。
class LocalMarketServer : public QObject
{
public:
	explicit LocalMarketServer(QObject* parent = nullptr)
		: QObject(parent)
	{
		connect(&m_server, &QTcpServer::newConnection, this, [this] { acceptConnections(); });
		m_listening = m_server.listen(QHostAddress::LocalHost, 0);
	}

	~LocalMarketServer() override
	{
		// 先断开仍在跟踪的 socket，避免成员析构后 disconnected 回调再访问 m_buffers。
		m_server.close();
		const QList<QTcpSocket*> sockets = m_buffers.keys();
		for (QTcpSocket* socket : sockets) {
			QObject::disconnect(socket, nullptr, this, nullptr);
			socket->abort();
		}
	}

	bool isListening() const { return m_listening; }
	QUrl baseUrl() const
	{
		return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort()));
	}
	QByteArray origin() const
	{
		QUrl url = baseUrl();
		url.setPath(QString());
		url.setQuery(QString());
		url.setFragment(QString());
		return url.toString().toUtf8();
	}

	int countRequests(const QByteArray& method, const QString& path) const
	{
		int count = 0;
		for (const MarketRequest& request : requests) {
			if (request.method == method && request.path == path)
				++count;
		}
		return count;
	}

	QJsonArray registryPlugins;
	QJsonObject installed;
	QJsonObject marketStatus;
	QStringList blockedBuilds;
	QStringList approvedBuilds;
	QStringList loadedPlugins;
	bool failInstall = false;
	QString installError = QStringLiteral("simulated install failure");
	QList<MarketRequest> requests;

private:
	// 接受 QTcpServer 的连接：每个连接独立累计 HTTP 缓冲，disconnected 时删掉。
	void acceptConnections()
	{
		while (m_server.hasPendingConnections()) {
			QTcpSocket* socket = m_server.nextPendingConnection();
			m_buffers.insert(socket, QByteArray());
			connect(socket, &QTcpSocket::readyRead, this, [this, socket] { readSocket(socket); });
			connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
				m_buffers.remove(socket);
				m_webSockets.remove(socket);
				socket->deleteLater();
			});
		}
	}

	// 从 QTcpSocket 缓冲中拼出完整 HTTP 请求；WebSocket 升级后不再解析应用帧。
	void readSocket(QTcpSocket* socket)
	{
		// WebSocket 建好后的应用帧对本测试无意义，只需要把接收缓冲读掉。
		if (!m_buffers.contains(socket))
			return;
		if (m_webSockets.contains(socket)) {
			socket->readAll();
			return;
		}
		QByteArray& buffer = m_buffers[socket];
		buffer.append(socket->readAll());
		const int headerEnd = buffer.indexOf("\r\n\r\n");
		if (headerEnd < 0)
			return;
		const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
		if (lines.isEmpty()) {
			socket->abort();
			return;
		}
		const QList<QByteArray> first = lines.first().trimmed().split(' ');
		if (first.size() < 2) {
			socket->abort();
			return;
		}

		MarketRequest request;
		request.method = first.at(0);
		request.rawTarget = first.at(1);
		QByteArray pathBytes = request.rawTarget;
		const int question = pathBytes.indexOf('?');
		if (question >= 0) {
			request.query = pathBytes.mid(question + 1);
			pathBytes = pathBytes.left(question);
		}
		request.path = QString::fromLatin1(pathBytes);
		for (int i = 1; i < lines.size(); ++i) {
			const QByteArray line = lines.at(i).trimmed();
			const int colon = line.indexOf(':');
			if (colon <= 0)
				continue;
			request.headers.insert(line.left(colon).trimmed().toLower(), line.mid(colon + 1).trimmed());
		}
		const int contentLength = request.headers.value("content-length", "0").toInt();
		const int bodyStart = headerEnd + 4;
		if (buffer.size() < bodyStart + contentLength)
			return;
		request.body = buffer.mid(bodyStart, contentLength);
		buffer.remove(0, bodyStart + contentLength);
		requests.append(request);

		if (request.headers.value("upgrade").toLower() == "websocket"
			&& request.path == QStringLiteral("/api/remote.mux")) {
			acceptWebSocket(socket, request.headers.value("sec-websocket-key"));
			return;
		}
		handleRequest(socket, request);
	}

	// 按 method + path 路由到模拟的 dshmarket 端点；业务状态都保存在本对象字段里。
	void handleRequest(QTcpSocket* socket, const MarketRequest& request)
	{
		if (request.method == "GET" && request.path == QStringLiteral("/")) {
			// DshApiClient 的启动令牌握手：手动重定向策略下必须拿到 Set-Cookie。
			writeResponse(socket, 303, "See Other", QByteArray(),
				"Location: /\r\nSet-Cookie: ulin_market_test=ok; Path=/\r\n");
			return;
		}
		if (request.method == "GET" && request.path == QStringLiteral("/dsh-market/registry")) {
			respondJson(socket, 200, QJsonObject{
				{ QStringLiteral("source"), QStringLiteral("live") },
				{ QStringLiteral("registry"), QJsonObject{ { QStringLiteral("plugins"), registryPlugins } } }
			});
			return;
		}
		if (request.method == "GET" && request.path == QStringLiteral("/dsh-market/installed")) {
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("installed"), installed } });
			return;
		}
		if (request.method == "GET" && request.path == QStringLiteral("/dsh-market/status")) {
			respondJson(socket, 200, marketStatus);
			return;
		}
		if (request.method == "GET" && request.path == QStringLiteral("/dsh-market/logs")) {
			writeResponse(socket, 200, "OK", "simulated dshmarket diagnostic log\n", QByteArray(),
				"text/plain; charset=utf-8");
			return;
		}
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/install")) {
			const QString url = request.json().value(QStringLiteral("url")).toString();
			if (failInstall) {
				respondJson(socket, 500, QJsonObject{ { QStringLiteral("error"), installError } });
				return;
			}
			if (!blockedBuilds.isEmpty()) {
				QJsonArray ignored;
				for (const QString& package : blockedBuilds)
					ignored.append(package);
				respondJson(socket, 200, QJsonObject{
					{ QStringLiteral("ok"), true },
					{ QStringLiteral("ignoredBuilds"), ignored }
				});
				return;
			}
			installed.insert(packageNameForUrl(url), QStringLiteral("1.0.0"));
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("ok"), true } });
			return;
		}
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/update")) {
			const QString name = request.json().value(QStringLiteral("name")).toString();
			if (!installed.contains(name)) {
				respondJson(socket, 404, QJsonObject{ { QStringLiteral("error"), QStringLiteral("not installed") } });
				return;
			}
			installed.insert(name, QStringLiteral("2.0.0"));
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("ok"), true } });
			return;
		}
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/uninstall")) {
			const QString name = request.json().value(QStringLiteral("name")).toString();
			installed.remove(name);
			loadedPlugins.removeAll(name);
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("ok"), true } });
			return;
		}
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/restart")) {
			loadedPlugins.clear();
			for (auto it = installed.constBegin(); it != installed.constEnd(); ++it)
				loadedPlugins.append(it.key());
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("ok"), true } });
			return;
		}
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/approve-builds")) {
			const QJsonArray packages = request.json().value(QStringLiteral("packages")).toArray();
			approvedBuilds.clear();
			for (const QJsonValue& value : packages)
				approvedBuilds.append(value.toString());
			blockedBuilds.clear();
			respondJson(socket, 200, QJsonObject{ { QStringLiteral("approved"), packages } });
			return;
		}
		respondJson(socket, 404, QJsonObject{ { QStringLiteral("error"), QStringLiteral("unknown route") } });
	}

	// 从市场 URL 的最后一段推导安装名，模拟 dshmarket 的安装结果。
	static QString packageNameForUrl(const QString& url)
	{
		QString name = QUrl(url).fileName();
		for (const QString& suffix : { QStringLiteral(".zip"), QStringLiteral(".tgz"), QStringLiteral(".git") }) {
			if (name.endsWith(suffix)) {
				name.chop(suffix.size());
				break;
			}
		}
		return name.isEmpty() ? QStringLiteral("unknown-plugin") : name;
	}

	// 按 RFC 6455 计算 Sec-WebSocket-Accept，让 DshApiClient 的 mux 连接能完成握手。
	void acceptWebSocket(QTcpSocket* socket, const QByteArray& key)
	{
		const QByteArray source = key + QByteArrayLiteral("258EAFA5-E914-47DA-95CA-C5AB0DC85B11");
		const QByteArray accept = QCryptographicHash::hash(source, QCryptographicHash::Sha1).toBase64();
		QByteArray response = "HTTP/1.1 101 Switching Protocols\r\n"
			"Upgrade: websocket\r\n"
			"Connection: Upgrade\r\n"
			"Sec-WebSocket-Accept: " + accept + "\r\n\r\n";
		socket->write(response);
		socket->flush();
		m_webSockets.insert(socket);
	}

	// 返回 JSON 响应；错误场景也沿用 dshmarket 的 {"error": "..."} 形状。
	void respondJson(QTcpSocket* socket, int status, const QJsonObject& object)
	{
		writeResponse(socket, status, statusText(status),
			QJsonDocument(object).toJson(QJsonDocument::Compact), QByteArray(),
			"application/json; charset=utf-8");
	}

	static const char* statusText(int status)
	{
		if (status == 200)
			return "OK";
		if (status == 303)
			return "See Other";
		if (status == 404)
			return "Not Found";
		return "Internal Server Error";
	}

	// 写完响应就 close：测试不需要 keep-alive，QNetworkAccessManager 会按 Connection: close 重连。
	void writeResponse(QTcpSocket* socket, int status, const QByteArray& reason, const QByteArray& body,
		const QByteArray& extraHeaders = QByteArray(),
		const QByteArray& contentType = QByteArrayLiteral("text/plain; charset=utf-8"))
	{
		QByteArray response = "HTTP/1.1 " + QByteArray::number(status) + " " + reason + "\r\n";
		response += "Content-Type: " + contentType + "\r\n";
		response += "Content-Length: " + QByteArray::number(body.size()) + "\r\n";
		response += extraHeaders;
		response += "Connection: close\r\n\r\n";
		response += body;
		socket->write(response);
		socket->flush();
		socket->disconnectFromHost();
	}

	QTcpServer m_server;
	bool m_listening = false;
	QHash<QTcpSocket*, QByteArray> m_buffers;
	QSet<QTcpSocket*> m_webSockets;
};

// 用启动令牌完成 DshApiClient 的握手后，PluginMarketController 才会进入正常刷新路径。
// 这里关闭系统代理，确保本机 QTcpServer 不会被环境 HTTP_PROXY 劫走。
bool authenticate(LocalMarketServer& server, DshApiClient& api)
{
	api.networkAccessManager()->setProxy(QNetworkProxy(QNetworkProxy::NoProxy));
	QUrl auth = server.baseUrl();
	QUrlQuery query;
	query.addQueryItem(QStringLiteral("token"), QStringLiteral("market-test-token"));
	auth.setQuery(query);
	api.setBaseUrl(auth);
	api.openStreams();
	return waitFor([&api] { return api.authenticated(); }, 3000);
}

// 构造市场 registry 中一条插件记录的固定形状（name/category/url/description）。
QJsonObject registryPlugin(const QString& name, const QString& descriptionZh = QString())
{
	return QJsonObject{
		{ QStringLiteral("name"), name },
		{ QStringLiteral("category"), QStringLiteral("tools") },
		{ QStringLiteral("url"), QStringLiteral("https://market.test/packages/") + name },
		{ QStringLiteral("description"), QJsonObject{
			{ QStringLiteral("zh"), descriptionZh },
			{ QStringLiteral("en"), QStringLiteral("description of ") + name }
		} }
	};
}

// 在控制器的 installedItems（QVariantList 的 {name,version} 行）里查目标。
bool hasInstalled(const PluginMarketController& controller, const QString& name,
	const QString& version = QString())
{
	for (const QVariant& value : controller.installedItems()) {
		const QVariantMap row = value.toMap();
		if (row.value(QStringLiteral("name")).toString() == name
			&& (version.isEmpty() || row.value(QStringLiteral("version")).toString() == version)) {
			return true;
		}
	}
	return false;
}

// 安装任务列表是新任务在前；按 action + state 查，不依赖具体顺序或任务总数。
bool hasTaskState(const PluginMarketController& controller, const QString& action, const QString& state)
{
	for (const QVariant& value : controller.installTasks()) {
		const QVariantMap row = value.toMap();
		if (row.value(QStringLiteral("action")).toString() == action
			&& row.value(QStringLiteral("state")).toString() == state) {
			return true;
		}
	}
	return false;
}

// 取某条任务的中文/错误消息，用于断言安装失败正文没有被吞掉。
QString findTaskMessage(const PluginMarketController& controller, const QString& action, const QString& state)
{
	for (const QVariant& value : controller.installTasks()) {
		const QVariantMap row = value.toMap();
		if (row.value(QStringLiteral("action")).toString() == action
			&& row.value(QStringLiteral("state")).toString() == state) {
			return row.value(QStringLiteral("message")).toString();
		}
	}
	return {};
}

// PnpmStore 用例读写临时文件的小工具。
QString readText(const QString& path)
{
	QFile file(path);
	if (!file.open(QIODevice::ReadOnly))
		return {};
	return QString::fromUtf8(file.readAll());
}

bool writeText(const QString& path, const QString& text)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;
	const QByteArray bytes = text.toUtf8();
	return file.write(bytes) == bytes.size();
}
}

// 行为：认证握手后刷新市场，registry 与 installed 同时进入控制器。
// 验证：20 条分页、next/prev、搜索重置页码、中文描述优先与已安装版本显示。
// 失败模式：请求未带启动令牌、列表不进 UI、分页越界或已安装列表丢失。
void TestPluginMarketBehavior::marketLoadsRegistryAndInstalled()
{
	LocalMarketServer server;
	QVERIFY(server.isListening());
	for (int i = 0; i < 25; ++i) {
		const QString name = QStringLiteral("plugin-%1").arg(i, 2, 10, QLatin1Char('0'));
		server.registryPlugins.append(registryPlugin(name,
			i == 0 ? QStringLiteral("中文描述") : QString()));
	}
	server.installed.insert(QStringLiteral("base-plugin"), QStringLiteral("0.9.0"));
	DshApiClient api;
	QVERIFY2(authenticate(server, api), "DshApiClient auth handshake failed");
	PluginMarketController controller(&api);
	controller.refresh();
	QVERIFY2(waitFor([&] {
		return !controller.busy() && controller.marketItems().size() == 20
			&& controller.installedItems().size() == 1;
	}), "market data was not loaded");
	QCOMPARE(controller.marketItems().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("plugin-00"));
	QCOMPARE(controller.marketItems().at(0).toMap().value(QStringLiteral("description")).toString(), QStringLiteral("中文描述"));
	QCOMPARE(controller.installedItems().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("base-plugin"));
	QCOMPARE(controller.installedItems().at(0).toMap().value(QStringLiteral("version")).toString(), QStringLiteral("0.9.0"));
	QVERIFY(controller.canNext());
	QVERIFY(!controller.canPrev());
	controller.nextPage();
	QCOMPARE(controller.marketItems().size(), 5);
	QCOMPARE(controller.marketItems().last().toMap().value(QStringLiteral("name")).toString(), QStringLiteral("plugin-24"));
	QVERIFY(controller.canPrev());
	QVERIFY(!controller.canNext());
	controller.setSearch(QStringLiteral("中文描述"));
	QCOMPARE(controller.marketItems().size(), 1);
	QCOMPARE(controller.marketItems().at(0).toMap().value(QStringLiteral("name")).toString(), QStringLiteral("plugin-00"));
	bool sawRegistry = false;
	bool sawInstalled = false;
	for (const MarketRequest& request : server.requests) {
		if (request.method != "GET")
			continue;
		if (request.path == QStringLiteral("/dsh-market/registry")) {
			sawRegistry = true;
			QVERIFY(request.rawTarget.contains("token=market-test-token"));
		}
		if (request.path == QStringLiteral("/dsh-market/installed"))
			sawInstalled = true;
	}
	QVERIFY(sawRegistry);
	QVERIFY(sawInstalled);
}

// 行为：从市场安装一个插件，然后按 UI 的“重启服务”让服务端重新加载插件。
// 验证：POST body/Origin/token、任务 ok、刷新后 installed 出现 1.0.0、重启后加载集合包含插件。
// 失败模式：安装请求或参数错误、任务不结束、已安装列表不刷新、重启请求未发送或未加载。
void TestPluginMarketBehavior::installPluginThenRestartLoadsIt()
{
	LocalMarketServer server;
	server.registryPlugins.append(registryPlugin(QStringLiteral("alpha-plugin")));
	DshApiClient api;
	QVERIFY2(authenticate(server, api), "DshApiClient auth handshake failed");
	PluginMarketController controller(&api);
	controller.refresh();
	QVERIFY2(waitFor([&] {
		return !controller.busy() && controller.marketItems().size() == 1;
	}), "registry was not loaded");

	const QString url = QStringLiteral("https://market.test/packages/alpha-plugin");
	controller.install(url);
	QVERIFY2(waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"), QStringLiteral("1.0.0"))
			&& controller.activeTaskCount() == 0 && !controller.busy();
	}), "plugin was not installed");
	QVERIFY(hasTaskState(controller, QStringLiteral("install"), QStringLiteral("ok")));
	QVERIFY(!server.loadedPlugins.contains(QStringLiteral("alpha-plugin")));
	bool sawInstall = false;
	for (const MarketRequest& request : server.requests) {
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/install")) {
			sawInstall = true;
			QCOMPARE(request.json().value(QStringLiteral("url")).toString(), url);
			QVERIFY(request.rawTarget.contains("token=market-test-token"));
			QVERIFY(request.headers.value("content-type").toLower().contains("application/json"));
			QCOMPARE(request.headers.value("origin"), server.origin());
		}
	}
	QVERIFY(sawInstall);

	controller.restartServer();
	QVERIFY2(waitFor([&] {
		return server.loadedPlugins.contains(QStringLiteral("alpha-plugin"))
			&& hasTaskState(controller, QStringLiteral("restart"), QStringLiteral("ok"))
			&& controller.activeTaskCount() == 0 && !controller.busy();
	}), "plugin was not loaded after server restart");
	QVERIFY(server.countRequests("POST", QStringLiteral("/dsh-market/restart")) == 1);

	controller.refresh();
	QVERIFY(waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"))
			&& controller.marketItems().size() == 1 && !controller.busy();
	}));
}

// 行为：服务端以 ignoredBuilds 拦截构建脚本，用户批准后再重试安装。
// 验证：任务先 blocked、busy 收尾、已安装列表仍空；approve 请求带包名；自动重试后安装成功。
// 失败模式：blocked 提示丢失、批准没有携带包名、批准后不重试或重试后仍不刷新。
void TestPluginMarketBehavior::blockedBuildsApproveAndRetry()
{
	LocalMarketServer server;
	server.registryPlugins.append(registryPlugin(QStringLiteral("alpha-plugin")));
	server.blockedBuilds = { QStringLiteral("esbuild"), QStringLiteral("sharp") };
	DshApiClient api;
	QVERIFY2(authenticate(server, api), "DshApiClient auth handshake failed");
	PluginMarketController controller(&api);
	controller.refresh();
	QVERIFY(waitFor([&] { return !controller.busy() && controller.marketItems().size() == 1; }));

	const QString url = QStringLiteral("https://market.test/packages/alpha-plugin");
	controller.install(url);
	QVERIFY2(waitFor([&] {
		return controller.blockedBuilds().size() == 2 && controller.activeTaskCount() == 0
			&& !controller.busy()
			&& server.countRequests("GET", QStringLiteral("/dsh-market/installed")) >= 2;
	}), "blocked builds were not reported");
	QCOMPARE(controller.blockedBuilds(), QStringList({ QStringLiteral("esbuild"), QStringLiteral("sharp") }));
	QVERIFY(hasTaskState(controller, QStringLiteral("install"), QStringLiteral("blocked")));
	QVERIFY(!hasInstalled(controller, QStringLiteral("alpha-plugin")));
	QVERIFY(!server.installed.contains(QStringLiteral("alpha-plugin")));

	controller.approveBuilds();
	QVERIFY2(waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"), QStringLiteral("1.0.0"))
			&& controller.blockedBuilds().isEmpty() && controller.activeTaskCount() == 0
			&& !controller.busy();
	}), "approved install did not succeed");
	QCOMPARE(server.approvedBuilds, QStringList({ QStringLiteral("esbuild"), QStringLiteral("sharp") }));
	QVERIFY(controller.installTasks().size() >= 3);
	QCOMPARE(server.countRequests("POST", QStringLiteral("/dsh-market/approve-builds")), 1);
	QCOMPARE(server.countRequests("POST", QStringLiteral("/dsh-market/install")), 2);
	QVERIFY(hasTaskState(controller, QStringLiteral("install"), QStringLiteral("blocked")));
	QVERIFY(hasTaskState(controller, QStringLiteral("install"), QStringLiteral("ok")));
	QVERIFY(hasTaskState(controller, QStringLiteral("approve"), QStringLiteral("ok")));
}

// 行为：安装请求返回 5xx 和错误正文。
// 验证：任务转 failed、错误文本进入任务消息、不出现假安装、诊断日志被拉取，之后重试仍可用。
// 失败模式：失败任务仍显示 ok、错误被吞、busy 永远不收尾、或服务恢复后无法重试。
void TestPluginMarketBehavior::installFailureKeepsFailedTask()
{
	LocalMarketServer server;
	server.registryPlugins.append(registryPlugin(QStringLiteral("alpha-plugin")));
	server.failInstall = true;
	DshApiClient api;
	QVERIFY2(authenticate(server, api), "DshApiClient auth handshake failed");
	PluginMarketController controller(&api);
	controller.refresh();
	QVERIFY(waitFor([&] { return !controller.busy() && controller.marketItems().size() == 1; }));

	const QString url = QStringLiteral("https://market.test/packages/alpha-plugin");
	controller.install(url);
	QVERIFY2(waitFor([&] {
		return hasTaskState(controller, QStringLiteral("install"), QStringLiteral("failed"))
			&& controller.activeTaskCount() == 0 && !controller.busy();
	}), "install failure was not surfaced");
	QVERIFY(findTaskMessage(controller, QStringLiteral("install"), QStringLiteral("failed"))
		.contains(QStringLiteral("simulated install failure")));
	QVERIFY(!hasInstalled(controller, QStringLiteral("alpha-plugin")));
	QVERIFY(!server.installed.contains(QStringLiteral("alpha-plugin")));
	QVERIFY(waitFor([&] {
		return server.countRequests("GET", QStringLiteral("/dsh-market/logs")) >= 1;
	}, 3000));

	server.failInstall = false;
	controller.install(url);
	QVERIFY2(waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"), QStringLiteral("1.0.0"))
			&& controller.activeTaskCount() == 0 && !controller.busy();
	}), "retry after failure did not succeed");
}

// 行为：已安装插件升级到新版本，再卸载。
// 验证：update body 带 name，刷新后版本 2.0.0；uninstall 后已安装列表和服务端状态都清空。
// 失败模式：升级不刷新版本、卸载只清 UI 不请求服务端、任务状态缺失。
void TestPluginMarketBehavior::updateAndUninstallInstalledPlugin()
{
	LocalMarketServer server;
	server.registryPlugins.append(registryPlugin(QStringLiteral("alpha-plugin")));
	server.installed.insert(QStringLiteral("alpha-plugin"), QStringLiteral("1.0.0"));
	DshApiClient api;
	QVERIFY2(authenticate(server, api), "DshApiClient auth handshake failed");
	PluginMarketController controller(&api);
	controller.refresh();
	QVERIFY(waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"), QStringLiteral("1.0.0"))
			&& controller.marketItems().size() == 1 && !controller.busy();
	}));

	controller.update(QStringLiteral("alpha-plugin"));
	const bool updated = waitFor([&] {
		return hasInstalled(controller, QStringLiteral("alpha-plugin"), QStringLiteral("2.0.0"))
			&& controller.activeTaskCount() == 0 && !controller.busy();
	});
	if (!updated)
		QFAIL("update was not reflected");
	QVERIFY(hasTaskState(controller, QStringLiteral("update"), QStringLiteral("ok")));
	bool sawUpdate = false;
	for (const MarketRequest& request : server.requests) {
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/update")) {
			sawUpdate = true;
			QCOMPARE(request.json().value(QStringLiteral("name")).toString(), QStringLiteral("alpha-plugin"));
		}
	}
	QVERIFY(sawUpdate);

	controller.uninstall(QStringLiteral("alpha-plugin"));
	QVERIFY2(waitFor([&] {
		return controller.installedItems().isEmpty() && server.installed.isEmpty()
			&& controller.activeTaskCount() == 0 && !controller.busy();
	}), "uninstall was not reflected");
	QVERIFY(hasTaskState(controller, QStringLiteral("uninstall"), QStringLiteral("ok")));
	bool sawUninstall = false;
	for (const MarketRequest& request : server.requests) {
		if (request.method == "POST" && request.path == QStringLiteral("/dsh-market/uninstall")) {
			sawUninstall = true;
			QCOMPARE(request.json().value(QStringLiteral("name")).toString(), QStringLiteral("alpha-plugin"));
		}
	}
	QVERIFY(sawUninstall);
	QVERIFY(controller.marketItems().size() == 1);
}

// 行为：pnpm profile 的 storeDir 绝对路径失效后，启动前的自愈逻辑修正配置与 .modules.yaml。
// 验证：失效路径改到 <dshHome>/.pnpm-store/v11；仍存在的记录路径被保留；workspace 的 storeDir 对齐。
// 失败模式：store 记录不更新导致 ERR_PNPM_UNEXPECTED_STORE（表现为市场什么都装不上）。
void TestPluginMarketBehavior::pnpmStoreRealignsMismatchedStore()
{
	QTemporaryDir dir(TestTemp::templateName("pluginmarket-store"));
	QVERIFY2(dir.isValid(), qPrintable(dir.errorString()));
	const QString dshHome = QDir(dir.path()).filePath(QStringLiteral("dsh-home"));
	const QString profileDir = QDir(dshHome).filePath(QStringLiteral("profiles/web"));
	QVERIFY(QDir().mkpath(profileDir));
	const QString workspacePath = QDir(profileDir).filePath(QStringLiteral("pnpm-workspace.yaml"));
	const QString modulesPath = QDir(profileDir).filePath(QStringLiteral("node_modules/.modules.yaml"));
	QVERIFY(writeText(workspacePath, QStringLiteral("packages:\n  - .\nstoreDir: \"/stale/store\"\n")));
	QVERIFY(writeText(modulesPath, QStringLiteral(R"({"storeDir":"/does/not/exist/v11","layoutVersion":1})")));

	PnpmStore::ensureProfile(dshHome);
	const QString expectedStore = QDir::cleanPath(QDir(dshHome).filePath(QStringLiteral(".pnpm-store/v11")));
	QCOMPARE(QDir::cleanPath(QJsonDocument::fromJson(readText(modulesPath).toUtf8()).object()
		.value(QStringLiteral("storeDir")).toString()), expectedStore);
	const QString expectedYaml = QDir::toNativeSeparators(QDir(dshHome).filePath(QStringLiteral(".pnpm-store")))
		.replace(QLatin1Char('\\'), QLatin1Char('/'));
	QVERIFY(readText(workspacePath).contains(QStringLiteral("storeDir: \"") + expectedYaml + QLatin1Char('"')));

	// 已有 store 目录仍在时保留原记录，不无谓丢弃机器级缓存。
	const QString liveStore = QDir(dshHome).filePath(QStringLiteral("live-store/v11"));
	QVERIFY(QDir().mkpath(liveStore));
	QVERIFY(writeText(modulesPath, QStringLiteral(R"({"storeDir":"%1","layoutVersion":1})")
		.arg(QDir::toNativeSeparators(liveStore).replace(QLatin1Char('\\'), QLatin1Char('/')))));
	QVERIFY(writeText(workspacePath, QStringLiteral("packages:\n  - .\nstoreDir: \"/stale/store\"\n")));
	PnpmStore::ensureProfile(dshHome);
	QCOMPARE(QDir::cleanPath(QJsonDocument::fromJson(readText(modulesPath).toUtf8()).object()
		.value(QStringLiteral("storeDir")).toString()), QDir::cleanPath(liveStore));
	const QString liveYaml = QDir::toNativeSeparators(QFileInfo(liveStore).absolutePath())
		.replace(QLatin1Char('\\'), QLatin1Char('/'));
	QVERIFY(readText(workspacePath).contains(QStringLiteral("storeDir: \"") + liveYaml + QLatin1Char('"')));
}
