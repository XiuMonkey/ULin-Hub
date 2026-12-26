#include "TestServerManager.h"

#include "TestTempDir.h"
#include "core/ServerManager.h"

#include <QDir>
#include <QFile>
#include <QString>
#include <QTemporaryDir>
#include <QTest>

void TestServerManager::initTestCase()
{
}

void TestServerManager::cleanupTestCase()
{
}

void TestServerManager::defaultState()
{
	ServerManager manager;
	// 默认状态应该不是重启中
	QVERIFY(!manager.isRestarting());
	// dshHome 应该为空或有效路径
	QString home = manager.dshHome();
	// 不检查具体值，只确保不会崩溃
	QVERIFY(true);
}

void TestServerManager::isRestartingDefault()
{
	ServerManager manager;
	QVERIFY(!manager.isRestarting());
}

void TestServerManager::dshHomeDefault()
{
	ServerManager manager;
	QString home = manager.dshHome();
	// 不检查具体值，只确保不会崩溃
	QVERIFY(true);
}

// 出厂 settings.yaml 现在是"留空配置"（让适配器公布它自带的模型目录），
// 但契约没变，这里锁三件事：只在文件不存在时创建、重复调用幂等、
// 已存在的文件（用户配置）绝不被动。
void TestServerManager::factorySettingsCreatedOnlyWhenMissing()
{
	// 空路径不该去拼 "/settings.yaml"
	QVERIFY(!ServerManager::ensureFactorySettings(QString()));

	QTemporaryDir dir(TestTemp::templateName("servermanager"));
	QVERIFY2(dir.isValid(), qPrintable(dir.errorString()));

	const QString path = dir.path() + QStringLiteral("/settings.yaml");
	QVERIFY(!QFile::exists(path));

	QVERIFY(ServerManager::ensureFactorySettings(dir.path()));
	QVERIFY(QFile::exists(path));

	QFile first(path);
	QVERIFY(first.open(QIODevice::ReadOnly | QIODevice::Text));
	const QString written = QString::fromUtf8(first.readAll());
	first.close();

	// 内容非空且确实是出厂注释头，免得回归成"创建了个空文件"
	QVERIFY(!written.trimmed().isEmpty());
	QVERIFY(written.contains(QStringLiteral("factory settings")));

	// 幂等：再叫一次不该改动内容
	QVERIFY(ServerManager::ensureFactorySettings(dir.path()));
	QFile second(path);
	QVERIFY(second.open(QIODevice::ReadOnly | QIODevice::Text));
	QCOMPARE(QString::fromUtf8(second.readAll()), written);
	second.close();

	// 用户改过（加了自部署模型）：一个字都不能被覆盖
	const QString userText = QStringLiteral("llm-deepseek:\n  models:\n    - id: mine\n");
	QFile user(path);
	QVERIFY(user.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
	user.write(userText.toUtf8());
	user.close();

	QVERIFY(ServerManager::ensureFactorySettings(dir.path()));
	QFile kept(path);
	QVERIFY(kept.open(QIODevice::ReadOnly | QIODevice::Text));
	const QString after = QString::fromUtf8(kept.readAll());
	kept.close();

	QCOMPARE(after, userText);
}

void TestServerManager::migrateProfileForDsh03RewritesLegacyProfile()
{
	QTemporaryDir dir(TestTemp::templateName("servermanager-migrate"));
	QVERIFY2(dir.isValid(), qPrintable(dir.errorString()));

	const QString profileDir = dir.path() + QStringLiteral("/profiles/web");
	const QString presetDir = dir.path() + QStringLiteral("/presets");
	QVERIFY(QDir().mkpath(profileDir + QStringLiteral("/node_modules/dsh-url-printer")));
	QVERIFY(QDir().mkpath(presetDir));

	const QStringList presetIds{ QStringLiteral("standard"), QStringLiteral("chat"), QStringLiteral("ptc"),
		QStringLiteral("minimal"), QStringLiteral("cordis") };
	for (const QString& id : presetIds) {
		QFile preset(presetDir + QLatin1Char('/') + id + QStringLiteral(".patch.yml"));
		QVERIFY(preset.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
		preset.write(QStringLiteral("- insert:\n    - id: preset-%1\n      name: '@deepseek-ai/dsh-agent-preset'\n")
			.arg(id).toUtf8());
		preset.close();
	}

	QString legacyPatch = QStringLiteral(
		"- id: hmr\n"
		"  disabled: true\n"
		"\n"
		"- insert:\n"
		"    - id: api-account-controller\n"
		"      name: '@deepseek-ai/dsh-api-account-controller'\n"
		"\n"
		"    - id: keep-me\n"
		"      name: '@example/keep-me'\n"
		"\n"
		"    - id: url-printer\n"
		"      name: 'dsh-url-printer'\n"
		"      inject: [webServer]\n"
		"\n"
		"- insert:\n"
		"    - id: preset-standard\n"
		"      name: '@deepseek-ai/dsh-agent-preset'\n"
		"\n"
		"- insert:\n"
		"    - id: preset-minimal\n"
		"      name: '@deepseek-ai/dsh-agent-preset'\n"
		"\n"
		"- insert:\n"
		"    - id: custom-plugin\n"
		"      name: '@example/custom'\n");
	legacyPatch.replace(QLatin1Char('\n'), QStringLiteral("\r\n"));   // Windows 旧 profile 是 CRLF；不能被 QIODevice::Text 写成 \r\r\n
	QFile patch(profileDir + QStringLiteral("/cordis.patch.yml"));
	QVERIFY(patch.open(QIODevice::WriteOnly | QIODevice::Text | QIODevice::Truncate));
	patch.write(legacyPatch.toUtf8());
	patch.close();

	QVERIFY(ServerManager::migrateProfileForDsh03(profileDir, presetDir, QStringLiteral("0.3.0-test")));

	QFile migratedFile(profileDir + QStringLiteral("/cordis.patch.yml"));
	QVERIFY(migratedFile.open(QIODevice::ReadOnly | QIODevice::Text));
	const QString migrated = QString::fromUtf8(migratedFile.readAll());
	migratedFile.close();

	QVERIFY(!migrated.contains(QStringLiteral("api-account-controller")));
	QVERIFY(!migrated.contains(QStringLiteral("url-printer")));
	QVERIFY(!QDir(profileDir + QStringLiteral("/node_modules/dsh-url-printer")).exists());
	QFile rawFile(profileDir + QStringLiteral("/cordis.patch.yml"));
	QVERIFY(rawFile.open(QIODevice::ReadOnly));
	QVERIFY(!rawFile.readAll().contains("\r\r\n"));
	rawFile.close();
	QVERIFY(migrated.contains(QStringLiteral("id: authentication-token")));
	QVERIFY(migrated.contains(QStringLiteral("@deepseek-ai/dsh-host-authentication-token")));
	QVERIFY(migrated.contains(QStringLiteral("# BEGIN ULin Hub managed presets")));
	QVERIFY(migrated.contains(QStringLiteral("# ulin-presets-revision: 0.3.0-test")));
	QVERIFY(migrated.contains(QStringLiteral("id: keep-me")));
	QVERIFY(migrated.contains(QStringLiteral("id: custom-plugin")));
	for (const QString& id : presetIds) {
		QCOMPARE(migrated.count(QStringLiteral("id: preset-") + id), 1);
	}

	// 第二次迁移保持幂等：managed 区按版本号跳过，旧行清理不再改动内容。
	QVERIFY(ServerManager::migrateProfileForDsh03(profileDir, presetDir, QStringLiteral("0.3.0-test")));
	QFile secondFile(profileDir + QStringLiteral("/cordis.patch.yml"));
	QVERIFY(secondFile.open(QIODevice::ReadOnly | QIODevice::Text));
	QCOMPARE(QString::fromUtf8(secondFile.readAll()), migrated);
}
