#include "common/agent/ulincore/executor/BuiltinExecutors.h"

#include "common/agent/ulincore/executor/JsExecutor.h"
#include "common/agent/ulincore/executor/NativeExecutor.h"
#include "common/agent/ulincore/executor/TerminalExecutor.h"
#include "common/agent/ulincore/core/Kernel.h"

#include <QDir>
#include <QDirIterator>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QThread>
#include <QMetaObject>
#include <QUrlQuery>
#include <QXmlStreamReader>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QStringList>

#include <memory>

namespace UlinCore
{
namespace
{
	constexpr qint64 kMaxReadBytes = 1024 * 1024;
	constexpr qint64 kMaxSearchFileBytes = 1024 * 1024;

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
			// 文件还不存在（write_file）：用父目录的 canonical 路径拼回来。
			const QDir parent(info.absolutePath());
			QString parentCanonical = parent.canonicalPath();
			if (parentCanonical.isEmpty())
				parentCanonical = QDir::cleanPath(parent.absolutePath());
			canonical = QDir(parentCanonical).absoluteFilePath(info.fileName());
		}

		if (allowFullAccess)
			return canonical;

		const QString normalizedRoot = cleanRoot(root);
#ifdef Q_OS_WIN
		constexpr auto cs = Qt::CaseInsensitive;
#else
		constexpr auto cs = Qt::CaseSensitive;
#endif
		// Qt 的 canonical 路径在 Windows 上也以 '/' 分隔。
		const QString prefix = normalizedRoot.endsWith('/') ? normalizedRoot : normalizedRoot + '/';
		const bool inside = canonical.compare(normalizedRoot, cs) == 0 || canonical.startsWith(prefix, cs);
		if (!inside) {
			if (error)
				*error = QStringLiteral("path escapes workspace: ") + raw;
			return QString();
		}
		return canonical;
	}

	QString relativeToRoot(const QString& root, const QString& path)
	{
		return QDir(root).relativeFilePath(path);
	}

	// 搜索时跳过版本库、依赖与构建目录，减少无关命中。
	bool isInsideSkippedDir(const QString& path)
	{
		const QString normalized = QDir::fromNativeSeparators(path);
		static const QStringList skipped{
			QStringLiteral("/.git/"),
			QStringLiteral("/node_modules/"),
			QStringLiteral("/x64/"),
			QStringLiteral("/build/"),
			QStringLiteral("/.vs/")
		};
		for (const QString& marker : skipped) {
			if (normalized.contains(marker))
				return true;
		}
		return false;
	}

	// read_file：只读文本，二进制文件直接拒绝。
	class ReadFileExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext& ctx) override
		{
			const QString root = cleanRoot(ctx.workspaceRoot);
			QString error;
			const QString path = resolveInside(root, args.value(QStringLiteral("path")).toString(),
				ctx.allowFullAccess, &error);
			if (path.isEmpty())
				return ExecuteResult::failure(error);

			QFile file(path);
			if (!file.open(QIODevice::ReadOnly))
				return ExecuteResult::failure(QStringLiteral("cannot open %1: %2").arg(args.value(QStringLiteral("path")).toString(), file.errorString()));

			const qint64 requested = static_cast<qint64>(args.value(QStringLiteral("maxBytes")).toInt(65536));
			const qint64 limit = qBound<qint64>(1, requested, kMaxReadBytes);
			const QByteArray raw = file.read(limit);
			if (raw.contains('\0'))
				return ExecuteResult::failure(QStringLiteral("binary file, use a dedicated viewer"));
			return ExecuteResult::success(QString::fromUtf8(raw), {}, QStringLiteral("file"));
		}
	};

	// list_dir：目录名带 / 后缀，条目超出上限时追加截断标记。
	class ListDirExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext& ctx) override
		{
			const QString root = cleanRoot(ctx.workspaceRoot);
			QString error;
			const QString path = resolveInside(root, args.value(QStringLiteral("path")).toString(QStringLiteral(".")),
				ctx.allowFullAccess, &error);
			if (path.isEmpty())
				return ExecuteResult::failure(error);

			const QDir dir(path);
			if (!dir.exists())
				return ExecuteResult::failure(QStringLiteral("not a directory: ") + args.value(QStringLiteral("path")).toString());

			const int maxEntries = qBound(1, args.value(QStringLiteral("maxEntries")).toInt(200), 2000);
			const QFileInfoList entries = dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot, QDir::DirsFirst | QDir::Name);

			QStringList lines;
			int count = 0;
			for (const QFileInfo& info : entries) {
				if (count++ >= maxEntries) {
					lines.append(QStringLiteral("... (truncated)"));
					break;
				}
				const QString rel = dir.relativeFilePath(info.absoluteFilePath());
				lines.append(info.isDir()
					? rel + QLatin1Char('/')
					: QStringLiteral("%1 (%2 bytes)").arg(rel).arg(info.size()));
			}
			return ExecuteResult::success(lines.join(QLatin1Char('\n')), {}, QStringLiteral("list"));
		}
	};

	// write_file：受 allowWrites 控制，写入前自动建父目录。
	class WriteFileExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext& ctx) override
		{
			if (!ctx.allowWrites)
				return ExecuteResult::failure(QStringLiteral("write_file is disabled (allowWrites=false)"));

			const QString root = cleanRoot(ctx.workspaceRoot);
			QString error;
			const QString path = resolveInside(root, args.value(QStringLiteral("path")).toString(),
				ctx.allowFullAccess, &error);
			if (path.isEmpty())
				return ExecuteResult::failure(error);

			QDir().mkpath(QFileInfo(path).absolutePath());
			const QByteArray bytes = args.value(QStringLiteral("content")).toString().toUtf8();
			QFile file(path);
			if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
				return ExecuteResult::failure(QStringLiteral("cannot write %1: %2").arg(args.value(QStringLiteral("path")).toString(), file.errorString()));

			const qint64 written = file.write(bytes);
			file.close();
			if (written != bytes.size())
				return ExecuteResult::failure(QStringLiteral("short write: %1/%2").arg(written).arg(bytes.size()));

			const QString relative = relativeToRoot(root, path);
			return ExecuteResult::success(QStringLiteral("wrote %1 bytes to %2").arg(written).arg(relative),
				QJsonObject{
					{ QStringLiteral("path"), relative },
					{ QStringLiteral("bytes"), written }
				}, QStringLiteral("write"));
		}
	};

	// search_text：按字面量搜索，跳过 .git/node_modules 等目录与二进制文件。
	class SearchTextExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext& ctx) override
		{
			const QString query = args.value(QStringLiteral("query")).toString();
			if (query.isEmpty())
				return ExecuteResult::failure(QStringLiteral("query is empty"));

			const QString root = cleanRoot(ctx.workspaceRoot);
			QString error;
			const QString base = resolveInside(root, args.value(QStringLiteral("path")).toString(QStringLiteral(".")),
				ctx.allowFullAccess, &error);
			if (base.isEmpty())
				return ExecuteResult::failure(error);

			const bool caseSensitive = args.value(QStringLiteral("caseSensitive")).toBool(false);
			const int maxResults = qBound(1, args.value(QStringLiteral("maxResults")).toInt(50), 500);
			const Qt::CaseSensitivity cs = caseSensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;

			QStringList hits;
			QDirIterator it(base, QDirIterator::Subdirectories);
			while (it.hasNext() && hits.size() < maxResults) {
				const QString path = it.next();
				const QFileInfo info = it.fileInfo();
				if (!info.isFile() || isInsideSkippedDir(path) || info.size() > kMaxSearchFileBytes)
					continue;
				if (!ctx.allowFullAccess && info.isSymLink() && resolveInside(root, path, false, nullptr).isEmpty())
					continue;

				QFile file(path);
				if (!file.open(QIODevice::ReadOnly))
					continue;
				const QByteArray raw = file.read(kMaxSearchFileBytes);
				if (raw.contains('\0'))
					continue;

				const QStringList lines = QString::fromUtf8(raw).split(QLatin1Char('\n'));
				for (int i = 0; i < lines.size() && hits.size() < maxResults; ++i) {
					if (lines.at(i).contains(query, cs)) {
						hits.append(QStringLiteral("%1:%2: %3").arg(relativeToRoot(root, path)).arg(i + 1).arg(lines.at(i).trimmed()));
					}
				}
			}

			return ExecuteResult::success(hits.isEmpty() ? QStringLiteral("no matches")
				: hits.join(QLatin1Char('\n')), {}, QStringLiteral("search"));
		}
	};

	// web_search：用 Bing 的无登录 RSS 入口做搜索；返回标题/URL/摘要，供 agent 再 web_fetch。
	class WebSearchExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext&) override
		{
			const QString query = args.value(QStringLiteral("query")).toString().trimmed();
			if (query.isEmpty())
				return ExecuteResult::failure(QStringLiteral("query is required"));
			const int maxResults = qBound(1, args.value(QStringLiteral("maxResults")).toInt(5), 10);

			QUrl url(QStringLiteral("https://www.bing.com/search"));
			QUrlQuery params;
			params.addQueryItem(QStringLiteral("format"), QStringLiteral("rss"));
			params.addQueryItem(QStringLiteral("q"), query);
			params.addQueryItem(QStringLiteral("cc"), QStringLiteral("US"));
			params.addQueryItem(QStringLiteral("setlang"), QStringLiteral("en-US"));
			params.addQueryItem(QStringLiteral("mkt"), QStringLiteral("en-US"));
			url.setQuery(params);

			QNetworkAccessManager nam;
			QNetworkRequest request(url);
			request.setHeader(QNetworkRequest::UserAgentHeader,
				QStringLiteral("Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/120 Safari/537.36"));
			request.setRawHeader("Accept", "application/rss+xml, application/xml;q=0.9, */*;q=0.8");
			QNetworkReply* reply = nam.get(request);
			QEventLoop loop;
			QTimer timer;
			timer.setSingleShot(true);
			QObject::connect(&timer, &QTimer::timeout, &loop, [reply, &loop]() {
				reply->abort();
				loop.quit();
			});
			QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
			timer.start(15000);
			loop.exec();
			timer.stop();

			const QByteArray body = reply->readAll();
			const QNetworkReply::NetworkError networkError = reply->error();
			const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const QString networkMessage = reply->errorString();
			reply->deleteLater();

			if (networkError != QNetworkReply::NoError)
				return ExecuteResult::failure(QStringLiteral("web search network error: %1").arg(networkMessage));
			if (httpStatus != 200)
				return ExecuteResult::failure(QStringLiteral("web search HTTP %1").arg(httpStatus));

			struct Hit {
				QString title;
				QString link;
				QString snippet;
				QString publishedAt;
			};
			QList<Hit> hits;
			QXmlStreamReader xml(body);
			Hit current;
			QString field;
			while (!xml.atEnd()) {
				xml.readNext();
				if (xml.isStartElement()) {
					const QString name = xml.name().toString();
					if (name == QStringLiteral("item")) {
						current = Hit();
					} else if (name == QStringLiteral("title") || name == QStringLiteral("link")
						|| name == QStringLiteral("description") || name == QStringLiteral("pubDate")) {
						field = name;
					}
				} else if (xml.isCharacters() && !xml.isWhitespace() && !field.isEmpty()) {
					const QString text = xml.text().toString();
					if (field == QStringLiteral("title"))
						current.title += text;
					else if (field == QStringLiteral("link"))
						current.link += text;
					else if (field == QStringLiteral("description"))
						current.snippet += text;
					else if (field == QStringLiteral("pubDate"))
						current.publishedAt += text;
				} else if (xml.isEndElement()) {
					const QString name = xml.name().toString();
					if (name == QStringLiteral("item")) {
						if (!current.link.trimmed().isEmpty() && hits.size() < maxResults)
							hits.append(current);
					} else if (name == field) {
						field.clear();
					}
				}
			}
			if (xml.hasError() && hits.isEmpty())
				return ExecuteResult::failure(QStringLiteral("web search returned unreadable XML: %1").arg(xml.errorString()));

			QJsonArray results;
			QStringList content;
			for (int i = 0; i < hits.size(); ++i) {
				Hit hit = hits.at(i);
				hit.title = hit.title.simplified();
				hit.snippet = hit.snippet;
				hit.snippet.remove(QRegularExpression(QStringLiteral("<[^>]*>")));
				hit.snippet = hit.snippet.simplified();
				if (hit.title.isEmpty())
					hit.title = hit.link;
				QJsonObject result{
					{ QStringLiteral("title"), hit.title },
					{ QStringLiteral("url"), hit.link.trimmed() },
					{ QStringLiteral("snippet"), hit.snippet.left(600) }
				};
				if (!hit.publishedAt.trimmed().isEmpty())
					result.insert(QStringLiteral("publishedAt"), hit.publishedAt.trimmed());
				results.append(result);
				content.append(QStringLiteral("%1. %2\n%3\n%4")
					.arg(i + 1)
					.arg(hit.title, hit.link.trimmed(), hit.snippet.left(600)));
			}

			QJsonObject data{
				{ QStringLiteral("query"), query },
				{ QStringLiteral("engine"), QStringLiteral("bing-rss") },
				{ QStringLiteral("results"), results }
			};
			if (hits.isEmpty())
				return ExecuteResult::success(QStringLiteral("no web results for: ") + query, data, QStringLiteral("search"));
			return ExecuteResult::success(content.join(QStringLiteral("\n\n")), data, QStringLiteral("search"));
		}
	};

	// ask：最简的一次性模型问答。独立上下文、无工具、阻塞模式。
	class AskExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext& ctx) override
		{
			const QString prompt = args.value(QStringLiteral("prompt")).toString();
			if (prompt.trimmed().isEmpty())
				return ExecuteResult::failure(QStringLiteral("prompt is required"));
			if (!args.value(QStringLiteral("blocking")).toBool(true))
				return ExecuteResult::failure(QStringLiteral("ask currently supports blocking=true only"));
			if (!ctx.kernel)
				return ExecuteResult::failure(QStringLiteral("ask has no kernel"));

			const QString skill = args.value(QStringLiteral("skill")).toString();
			QString answer;
			QString error;
			auto ask = [&]() {
				answer = ctx.kernel->askModel(skill, prompt, &error);
			};
			if (QThread::currentThread() == ctx.kernel->thread())
				ask();
			else
				QMetaObject::invokeMethod(ctx.kernel, ask, Qt::BlockingQueuedConnection);

			if (!error.isEmpty())
				return ExecuteResult::failure(QStringLiteral("ask failed: %1").arg(error));
			if (answer.trimmed().isEmpty())
				return ExecuteResult::failure(QStringLiteral("ask returned an empty answer"));
			return ExecuteResult::success(answer, QJsonObject{
				{ QStringLiteral("answer"), answer },
				{ QStringLiteral("blocking"), true }
			}, QStringLiteral("text"));
		}
	};

	// output：把模板里的字符串、标量和池引用拼成最终 content。
	// 它不做副作用；只是让 chain 的最后一个步骤有明确的输出形态。
	class OutputExecutor : public UlinCoreNativeExecutor
	{
	public:
		ExecuteResult execute(const QJsonObject& args, const ExecutorContext&) override
		{
			QString text;
			auto append = [&text](const QJsonValue& value) {
				if (value.isString()) {
					text += value.toString();
				} else if (value.isBool()) {
					text += value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
				} else if (value.isDouble()) {
					text += QString::number(value.toDouble(), 'g', 15);
				} else if (value.isObject()) {
					text += QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Compact));
				} else if (value.isArray()) {
					text += QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
				}
				// null / undefined 视为空串，方便可选步骤结果。
			};

			const QJsonValue templateValue = args.value(QStringLiteral("template"));
			if (templateValue.isArray()) {
				for (const QJsonValue& part : templateValue.toArray())
					append(part);
			} else {
				append(templateValue);
			}

			return ExecuteResult::success(text, QJsonObject{ { QStringLiteral("text"), text } }, QStringLiteral("output"));
		}
	};
} // namespace

void registerBuiltinExecutors(UlinCoreNativeRegistry& registry)
{
	registry.add(QStringLiteral("builtin.read_file"), std::make_shared<ReadFileExecutor>());
	registry.add(QStringLiteral("builtin.list_dir"), std::make_shared<ListDirExecutor>());
	registry.add(QStringLiteral("builtin.write_file"), std::make_shared<WriteFileExecutor>());
	registry.add(QStringLiteral("builtin.search_text"), std::make_shared<SearchTextExecutor>());
	registry.add(QStringLiteral("builtin.output"), std::make_shared<OutputExecutor>());
	registry.add(QStringLiteral("builtin.web_search"), std::make_shared<WebSearchExecutor>());
	registry.add(QStringLiteral("builtin.ask"), std::make_shared<AskExecutor>());
	registerJsExecutor(registry);
	registerTerminalExecutor(registry);
}
} // namespace UlinCore
