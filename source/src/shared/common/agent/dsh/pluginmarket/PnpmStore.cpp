#include "common/agent/dsh/pluginmarket/PnpmStore.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStringList>

namespace
{
	const char kWorkspaceFile[] = "pnpm-workspace.yaml";
	const char kModulesFile[] = "node_modules/.modules.yaml";
	const char kStoreKey[] = "storeDir";
	const char kManagedRoot[] = "/.pnpm-store";   // 我们自己的 store 根（不含 vN 版本段）
	const char kDefaultStoreVersion[] = "v11";   // pnpm 11 的 store 布局；记录里带 vN 时以记录为准

	QString toYamlPath(const QString& path)
	{
		// YAML 双引号里反斜杠是转义符，路径统一用正斜杠，省掉转义问题
		return QDir::toNativeSeparators(path).replace(QLatin1Char('\\'), QLatin1Char('/'));
	}

	QString unquote(const QString& value)
	{
		QString out = value.trimmed();
		if (out.size() >= 2 && ((out.startsWith(QLatin1Char('"')) && out.endsWith(QLatin1Char('"')))
				|| (out.startsWith(QLatin1Char('\'')) && out.endsWith(QLatin1Char('\'')))))
			out = out.mid(1, out.size() - 2);
		return out;
	}

	// 记录里的最后一段是 store 布局版本（v11）；pnpm 会在配置的 storeDir 后面自己接回这一段。
	QString storeVersionOf(const QString& recorded)
	{
		const QString last = QFileInfo(recorded).fileName();
		static const QRegularExpression layoutVersion(QStringLiteral("^v\\d+$"));
		return layoutVersion.match(last).hasMatch() ? last : QString::fromLatin1(kDefaultStoreVersion);
	}

	bool writeText(const QString& path, const QByteArray& data)
	{
		QSaveFile out(path);
		if (!out.open(QIODevice::WriteOnly))
			return false;
		out.write(data);
		return out.commit();
	}
}

void PnpmStore::ensureProfile(const QString& dshHome)
{
	if (dshHome.isEmpty())
		return;

	const QString profileDir = dshHome + QStringLiteral("/profiles/web");
	if (!QFileInfo(profileDir).isDir())
		return;   // 还没首次运行过：没有 profile，也就没有可修的记录

	const QString modulesPath = profileDir + QLatin1Char('/') + QLatin1String(kModulesFile);
	const QString workspacePath = profileDir + QLatin1Char('/') + QLatin1String(kWorkspaceFile);

	// 没有 pnpm-workspace.yaml 就说明这不是 pnpm 建的 profile（或首次运行还没跑完）：
	// 这时候既钉不了 storeDir、也不该去改记录 —— 改了反而制造新的不一致。
	if (!QFileInfo(workspacePath).isFile())
		return;

	// ① 记录里怎么说（.modules.yaml 是 JSON 文本；解析不动就只修配置，不碰它）
	QString recorded;
	QJsonObject modules;
	bool modulesValid = false;
	{
		QFile file(modulesPath);
		if (file.open(QIODevice::ReadOnly)) {
			const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
			if (doc.isObject()) {
				modules = doc.object();
				recorded = modules.value(QLatin1String(kStoreKey)).toString();
				modulesValid = true;
			}
		}
	}

	// ② 定目标：记录指向的 store 还在就沿用（别平白丢缓存），不在就改指我们自己的位置
	const QString managedRoot = dshHome + QLatin1String(kManagedRoot);
	QString targetStore;   // .modules.yaml 里应该记的值（含 vN）
	QString configStore;   // pnpm-workspace.yaml 里 storeDir 应该写的值（不含 vN，pnpm 自己接 vN）
	const bool recordedAlive = !recorded.isEmpty() && QFileInfo(recorded).isDir();
	if (recordedAlive) {
		targetStore = recorded;
		configStore = QFileInfo(recorded).absolutePath();
	}
	else {
		targetStore = managedRoot + QLatin1Char('/') + storeVersionOf(recorded);
		configStore = managedRoot;
	}
	QDir().mkpath(targetStore);

	// ③ 对齐 pnpm-workspace.yaml 的 storeDir（pnpm 11 只认这里的设置，.npmrc 已经不生效）
	const QString yamlValue = toYamlPath(configStore);
	QStringList lines;
	{
		QFile file(workspacePath);
		if (file.open(QIODevice::ReadOnly))
			lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
	}

	static const QRegularExpression storeLine(QStringLiteral("^\\s*storeDir\\s*:(.*)$"));
	bool replaced = false;
	bool changed = false;
	for (QString& line : lines) {
		const auto match = storeLine.match(line);
		if (!match.hasMatch())
			continue;
		if (unquote(match.captured(1)) == configStore) {
			replaced = true;
			break;
		}
		line = QStringLiteral("storeDir: \"%1\"").arg(yamlValue);
		replaced = true;
		changed = true;
		break;
	}
	if (!replaced) {
		while (!lines.isEmpty() && lines.last().trimmed().isEmpty())
			lines.removeLast();
		lines.append(QStringLiteral("storeDir: \"%1\"").arg(yamlValue));
		changed = true;
	}
	if (changed) {
		if (writeText(workspacePath, (lines.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8()))
			qInfo().noquote() << QStringLiteral("[Pnpm] profile 的 store 位置已写进 pnpm-workspace.yaml：") << configStore;
		else
			qWarning().noquote() << QStringLiteral("[Pnpm] 写不进 pnpm-workspace.yaml：") << workspacePath;
	}

	// ④ 记录和现实对不上 ⇒ 改记录（不改就是 ERR_PNPM_UNEXPECTED_STORE，整个 profile 装不了也卸不了）
	if (modulesValid && recorded != targetStore) {
		modules.insert(QLatin1String(kStoreKey), targetStore);
		if (writeText(modulesPath, QJsonDocument(modules).toJson(QJsonDocument::Indented))) {
			if (recorded.isEmpty())
				qInfo().noquote() << QStringLiteral("[Pnpm] .modules.yaml 没有 store 记录，已补上：") << targetStore;
			else
				qInfo().noquote() << QStringLiteral("[Pnpm] store 记录已失效（%1 不存在），改指：").arg(recorded) << targetStore;
		}
		else {
			qWarning().noquote() << QStringLiteral("[Pnpm] 写不进 .modules.yaml：") << modulesPath;
		}
	}
}
