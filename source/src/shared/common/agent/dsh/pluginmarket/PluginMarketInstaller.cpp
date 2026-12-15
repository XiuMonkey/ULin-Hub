#include "common/agent/dsh/pluginmarket/PluginMarketInstaller.h"

#include "common/agent/dsh/pluginmarket/PnpmStore.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>

namespace
{
	const char* const kMarketPackage = "dshmarket";   // 自动安装的市场包版本（与 registry 快照保持一致）
	const char* const kMarketVersion = "1.66.32";   // 显式钉住具体版本以控制分发，升级时只改这一行
	const char* const kMarketPackageJson =
		"/resources/server/harness/profiles/web/node_modules/dshmarket/package.json";
	const char* const kNodeRelativePath = "/resources/server/node.exe";
	const char* const kHarnessRelativePath = "/resources/server/harness";

	// dist/pnpm.mjs 是坏 stub（跑 --version 直接抛异常），真正可运行的是 artifacts/exe/dist/pnpm.mjs
	// （验证过 11.21.0，exit 0），因此优先使用它，传统入口作为回退。
	const char* const kPnpmEntryRelativePath = "/resources/server/node_modules/pnpm/artifacts/exe/dist/pnpm.mjs";
	const char* const kPnpmEntryFallbackRelativePath = "/resources/server/node_modules/pnpm/bin/pnpm.cjs";
}

PluginMarketInstaller::PluginMarketInstaller(QObject* parent)
	: QObject(parent)
{
}

bool PluginMarketInstaller::isRunning() const
{
	return m_installer != nullptr;
}

bool PluginMarketInstaller::ensureInstalled(const QString& appDir)
{
	if (isRunning())
		return false;

	const QString dshHome = appDir + QLatin1String(kHarnessRelativePath);
	PnpmStore::ensureProfile(dshHome);   // 兜底：即便没走 ServerManager 启动流程，也先把 store 位置对齐

	const QString marketPkg = appDir + QLatin1String(kMarketPackageJson);
	if (QFile::exists(marketPkg))  // 已经装过就直接返回，避免每次打开插件市场都跑一次 pnpm
		return false;

	const QString nodePath = appDir + QLatin1String(kNodeRelativePath);

	QString pnpmEntryPath = appDir + QLatin1String(kPnpmEntryRelativePath);
	if (!QFile::exists(pnpmEntryPath))
		pnpmEntryPath = appDir + QLatin1String(kPnpmEntryFallbackRelativePath);
	const QString pnpmEntry = QDir::toNativeSeparators(pnpmEntryPath);
	const QString binDir = QDir::toNativeSeparators(dshHome + QStringLiteral("/.desktop-bin"));
	QDir().mkpath(binDir);
	const QString pnpmCmdPath = binDir + QStringLiteral("/pnpm.cmd");
	// PATH 里没有 pnpm 时，用本地 shim 把它转发到随包分发的 pnpm 入口。
	if (!QFile::exists(pnpmCmdPath)) {
		QFile shim(pnpmCmdPath);
		if (shim.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
			shim.write(QStringLiteral("@echo off\r\n\"%1\" \"%2\" %*\r\n").arg(QDir::toNativeSeparators(nodePath), pnpmEntry).toUtf8());
			shim.close();
		}
	}

	m_installer = new QProcess(this);
	m_installer->setProcessChannelMode(QProcess::MergedChannels);

	QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
	env.insert(QStringLiteral("DSH_HOME"), dshHome);

	QString path = env.value(QStringLiteral("Path"));  // 把本地 pnpm shim 目录加入 PATH
	if (!path.isEmpty())
		path = binDir + QLatin1Char(';') + path;
	else
		path = binDir;
	env.insert(QStringLiteral("Path"), path);
	env.insert(QStringLiteral("PATH"), path);

	m_installer->setProcessEnvironment(env);

	connect(m_installer, &QProcess::readyReadStandardOutput, this, [this]() {   // m_installer 每次安装新建、完成即销毁，不进登记表
		while (m_installer->canReadLine()) {
			const QString line = QString::fromUtf8(m_installer->readLine()).trimmed();
			if (line.isEmpty())
				continue;
			qInfo().noquote() << QStringLiteral("[market-installer]") << line;
			emit installOutput(line);
		}
	});

	const QString profileDir = QDir::toNativeSeparators(dshHome + QStringLiteral("/profiles/web"));

	connect(m_installer, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this, [this, profileDir](int exitCode, QProcess::ExitStatus exitStatus) {
		Q_UNUSED(exitStatus)
		m_installer->deleteLater();
		m_installer = nullptr;

		qInfo().noquote() << QStringLiteral("[market-installer] finished, exitCode=") << exitCode;

		if (exitCode == 0) {
			patchProfileManifest(profileDir);
			emit installFinished(true);
		}
		else {
			emit installFinished(false);
		}
	});

	m_installer->setWorkingDirectory(profileDir);

	qInfo().noquote() << QStringLiteral("[market-installer] starting pnpm install for %1@%2").arg(QLatin1String(kMarketPackage), QLatin1String(kMarketVersion));

	emit installStarted();

	// 用 node 直接运行 pnpm，不依赖系统 PATH 中的 pnpm
	m_installer->start(nodePath, QStringList{ pnpmEntry, QStringLiteral("add"), QStringLiteral("--save-exact"), QStringLiteral("%1@%2").arg(QLatin1String(kMarketPackage), QLatin1String(kMarketVersion)) });

	return true;
}

// 把 dshmarket 补写进 profile 的 dependencies 与 dsh.profile.bundles。
void PluginMarketInstaller::patchProfileManifest(const QString& profileDir) const
{
	const QString manifestPath = profileDir + QStringLiteral("/package.json");   // pnpm 只写 dependencies，需要手动把 dshmarket 加入 profile bundles
	QFile manifestFile(manifestPath);
	if (!manifestFile.open(QIODevice::ReadOnly | QIODevice::Text))
		return;

	const QJsonDocument doc = QJsonDocument::fromJson(manifestFile.readAll());
	manifestFile.close();
	if (!doc.isObject())
		return;

	QJsonObject root = doc.object();

	QJsonObject dependencies = root.value(QStringLiteral("dependencies")).toObject();
	dependencies.insert(QLatin1String(kMarketPackage), QLatin1String(kMarketVersion));
	root.insert(QStringLiteral("dependencies"), dependencies);

	QJsonObject dsh = root.value(QStringLiteral("dsh")).toObject();
	QJsonObject profile = dsh.value(QStringLiteral("profile")).toObject();
	QJsonArray bundles = profile.value(QStringLiteral("bundles")).toArray();

	bool found = false;
	for (const auto& value : bundles) {
		if (value.toString() == QLatin1String(kMarketPackage)) {
			found = true;
			break;
		}
	}
	if (!found)
		bundles.append(QLatin1String(kMarketPackage));

	profile.insert(QStringLiteral("bundles"), bundles);
	dsh.insert(QStringLiteral("profile"), profile);
	root.insert(QStringLiteral("dsh"), dsh);

	QFile out(manifestPath);
	if (out.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate)) {
		out.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		out.close();
	}
}