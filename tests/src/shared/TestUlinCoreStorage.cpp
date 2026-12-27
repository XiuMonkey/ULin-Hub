#include "TestUlinCoreStorage.h"

#include "TestTempDir.h"
#include "common/agent/ulincore/intent/IntentStore.h"
#include "common/agent/ulincore/core/Journal.h"
#include "common/agent/ulincore/settings/Settings.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

using namespace UlinCore;

namespace
{
Intent makeIntent(const QString& name, const QString& prompt = QString())
{
	Intent intent;
	intent.name = name;
	if (!prompt.isEmpty())
		intent.prompt = prompt;
	return intent;
}

bool writeFile(const QString& path, const QByteArray& bytes)
{
	QFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		return false;
	file.write(bytes);
	return true;
}
} // namespace

TestUlinCoreStorage::TestUlinCoreStorage()
	: m_tempDir(TestTemp::templateName("ulincorestorage"))
{
}

void TestUlinCoreStorage::initTestCase()
{
	QVERIFY2(m_tempDir.isValid(), qPrintable(m_tempDir.errorString()));
}

void TestUlinCoreStorage::storeEmptyPathIsNoOp()
{
	// 没配路径时是内存存储：读写都成功，但不碰磁盘。
	UlinCoreIntentStore store;
	QVERIFY(store.load());
	QVERIFY(store.save());
	QCOMPARE(store.size(), 0);
}

void TestUlinCoreStorage::storeSaveCreatesDirectoryAndReloads()
{
	const QString path = m_tempDir.path() + QStringLiteral("/nested/dir/intents.json");

	UlinCoreIntentStore store(path);
	store.add(makeIntent(QStringLiteral("beta"), QStringLiteral("b")));
	store.add(makeIntent(QStringLiteral("alpha"), QStringLiteral("a")));
	QVERIFY2(store.save(), qPrintable(path));
	QVERIFY(QFile::exists(path));

	UlinCoreIntentStore reloaded(path);
	QString error;
	QVERIFY2(reloaded.load(&error), qPrintable(error));
	QCOMPARE(reloaded.size(), 2);

	// all() 按名字排序，保证落盘与回读顺序稳定。
	const QList<Intent> all = reloaded.all();
	QCOMPARE(all.at(0).name, QStringLiteral("alpha"));
	QCOMPARE(all.at(0).prompt.toString(), QStringLiteral("a"));
	QCOMPARE(all.at(1).name, QStringLiteral("beta"));
}

void TestUlinCoreStorage::storeDuplicateNameLastWins()
{
	const QString path = m_tempDir.path() + QStringLiteral("/duplicate.json");
	const QJsonArray array{
		QJsonObject{ { QStringLiteral("name"), QStringLiteral("a") }, { QStringLiteral("prompt"), QStringLiteral("first") } },
		QJsonObject{ { QStringLiteral("name"), QStringLiteral("b") }, { QStringLiteral("prompt"), QStringLiteral("only") } },
		QJsonObject{ { QStringLiteral("name"), QStringLiteral("a") }, { QStringLiteral("prompt"), QStringLiteral("last") } }
	};
	QVERIFY(writeFile(path, QJsonDocument(array).toJson()));

	UlinCoreIntentStore store(path);
	QVERIFY(store.load());
	QCOMPARE(store.size(), 2);
	QCOMPARE(store.find(QStringLiteral("a")).prompt.toString(), QStringLiteral("last"));
	QVERIFY(store.contains(QStringLiteral("b")));
}

void TestUlinCoreStorage::storeInvalidJsonReportsError()
{
	const QString path = m_tempDir.path() + QStringLiteral("/broken.json");
	QVERIFY(writeFile(path, QByteArray("{ this is not an array")));

	UlinCoreIntentStore store(path);
	store.add(makeIntent(QStringLiteral("stale")));

	QString error;
	QVERIFY(!store.load(&error));
	QVERIFY2(error.contains(QStringLiteral("invalid intent store")), qPrintable(error));
	// 读失败要清空内存，不能留上次的残影。
	QCOMPARE(store.size(), 0);
}

void TestUlinCoreStorage::storeRejectsInvalidJumpGraph()
{
	// Store 加载与 Planner/生成共用校验：坏分支/环型定义不能静默进目录。
	const QString path = m_tempDir.path() + QStringLiteral("/invalid-jump.json");
	const QJsonArray array{
		QJsonObject{
			{ QStringLiteral("name"), QStringLiteral("unreachable_branch") },
			{ QStringLiteral("chain"), QJsonArray{
				QJsonArray{ QJsonObject{{QStringLiteral("id"), QStringLiteral("s1")},
					{QStringLiteral("intent"), QStringLiteral("output")}} },
				QJsonArray{ QJsonObject{{QStringLiteral("id"), QStringLiteral("s2")},
					{QStringLiteral("intent"), QStringLiteral("output")}} }
			} }
		}
	};
	QVERIFY(writeFile(path, QJsonDocument(array).toJson()));

	UlinCoreIntentStore store(path);
	QString error;
	QVERIFY(!store.load(&error));
	QVERIFY2(error.contains(QStringLiteral("unreachable_branch")), qPrintable(error));
	QVERIFY2(error.contains(QStringLiteral("unreachable")), qPrintable(error));
	QCOMPARE(store.size(), 0);

	// 合法跳转定义仍可加载。
	const QJsonArray valid{
		QJsonObject{
			{ QStringLiteral("name"), QStringLiteral("jump_ok") },
			{ QStringLiteral("chain"), QJsonArray{
				QJsonArray{ QJsonObject{
					{QStringLiteral("id"), QStringLiteral("s1")},
					{QStringLiteral("intent"), QStringLiteral("output")},
					{QStringLiteral("onFalse"), 1},
					{QStringLiteral("metadata"), QJsonObject{{QStringLiteral("constraints"), QJsonArray{
						QJsonObject{{QStringLiteral("when"), QJsonObject{{QStringLiteral("left"), 1},
							{QStringLiteral("op"), QStringLiteral("==")}, {QStringLiteral("right"), 2}}}}}}}}
				} },
				QJsonArray{ QJsonObject{{QStringLiteral("id"), QStringLiteral("s2")},
					{QStringLiteral("intent"), QStringLiteral("output")}} }
			} }
		}
	};
	const QString validPath = m_tempDir.path() + QStringLiteral("/valid-jump.json");
	QVERIFY(writeFile(validPath, QJsonDocument(valid).toJson()));
	UlinCoreIntentStore loaded(validPath);
	QVERIFY2(loaded.load(&error), qPrintable(error));
	QCOMPARE(loaded.find(QStringLiteral("jump_ok")).chain.branches.at(0).steps.at(0).onFalse.toInt(), 1);
}

void TestUlinCoreStorage::storeIgnoresEmptyName()
{
	UlinCoreIntentStore store;
	store.add(makeIntent(QString()));
	store.add(makeIntent(QStringLiteral("   ")));

	QCOMPARE(store.size(), 0);
}

void TestUlinCoreStorage::storeStripsDefVarSamplesInMemory()
{
	// defVar.value 是样例，不是定义；Store 的内存副本也必须和写盘副本一致。
	Intent intent;
	intent.name = QStringLiteral("sample_stripped");
	ChainBranch branch;
	ChainStep step;
	step.id = QStringLiteral("step");
	step.intent = QStringLiteral("null");
	step.metadata = QJsonObject{
		{ QStringLiteral("caller"), QStringLiteral("chain") },
		{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
			{ QStringLiteral("name"), QStringLiteral("v") },
			{ QStringLiteral("type"), QStringLiteral("string") },
			{ QStringLiteral("description"), QStringLiteral("sample only") },
			{ QStringLiteral("value"), QStringLiteral("SAMPLE") }
		} } }
	};
	const QJsonObject innerStep{
		{ QStringLiteral("id"), QStringLiteral("inner") },
		{ QStringLiteral("intent"), QStringLiteral("null") },
		{ QStringLiteral("metadata"), QJsonObject{
			{ QStringLiteral("caller"), QStringLiteral("chain") },
			{ QStringLiteral("defVar"), QJsonArray{ QJsonObject{
				{ QStringLiteral("name"), QStringLiteral("nestedVar") },
				{ QStringLiteral("value"), QStringLiteral("SAMPLE") }
			} } }
		} }
	};
	QJsonArray innerSteps;
	innerSteps.append(innerStep);
	QJsonArray innerBranches;
	innerBranches.append(innerSteps);
	step.metadata.insert(QStringLiteral("Intent"), QJsonObject{
		{ QStringLiteral("name"), QStringLiteral("nested") },
		{ QStringLiteral("chain"), innerBranches }
	});
	branch.steps.append(step);
	intent.chain.branches.append(branch);

	UlinCoreIntentStore store;
	store.add(intent);
	const Intent stored = store.find(QStringLiteral("sample_stripped"));
	QCOMPARE(stored.chain.branches.size(), 1);
	QCOMPARE(stored.chain.branches.at(0).steps.size(), 1);
	QVERIFY(!stored.chain.branches.at(0).steps.at(0).metadata
		.value(QStringLiteral("defVar")).toArray().at(0).toObject().contains(QStringLiteral("value")));
	const Intent nested = Intent::fromJson(stored.chain.branches.at(0).steps.at(0).metadata
		.value(QStringLiteral("Intent")).toObject());
	QCOMPARE(nested.chain.branches.size(), 1);
	QCOMPARE(nested.chain.branches.at(0).steps.size(), 1);
	QVERIFY(!nested.chain.branches.at(0).steps.at(0).metadata
		.value(QStringLiteral("defVar")).toArray().at(0).toObject().contains(QStringLiteral("value")));
	// 入参 Intent 是调用方的对象，Store 不改原对象。
	QCOMPARE(intent.chain.branches.at(0).steps.at(0).metadata
		.value(QStringLiteral("defVar")).toArray().at(0).toObject()
		.value(QStringLiteral("value")).toString(), QStringLiteral("SAMPLE"));
}

void TestUlinCoreStorage::storeCatalogTextListsCapabilities()
{
	UlinCoreIntentStore store;

	Intent alpha;
	alpha.name = QStringLiteral("alpha");
	alpha.description = QStringLiteral("描述");
	alpha.prompt = QStringLiteral("hi");
	IntentParameter parameter;
	parameter.name = QStringLiteral("q");
	parameter.type = QStringLiteral("string");
	alpha.parameters.append(parameter);
	store.add(alpha);

	Intent nullIntent;
	nullIntent.name = QStringLiteral("null");
	nullIntent.executor = QStringLiteral("native.echo");
	store.add(nullIntent);

	const QStringList lines = store.catalogText().split(QLatin1Char('\n'));
	QCOMPARE(lines.size(), 2);
	QCOMPARE(lines.at(0), QStringLiteral("alpha - 描述 (q:string) [prompt]"));
	QCOMPARE(lines.at(1), QStringLiteral("null [native] [null]"));
}

void TestUlinCoreStorage::journalAppendsJsonLines()
{
	const QString path = m_tempDir.path() + QStringLiteral("/journal.jsonl");

	UlinCoreJournal journal(path);
	journal.append(QStringLiteral("turn/start"), QJsonObject{ { QStringLiteral("n"), 1 } });
	journal.append(QStringLiteral("turn/end"));

	QFile file(path);
	QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
	const QList<QByteArray> lines = file.readAll().split('\n');
	file.close();

	// 两条记录 = 两行内容 + 末尾换行留下的空段。
	QCOMPARE(lines.size(), 3);
	QVERIFY(lines.at(2).isEmpty());

	const QList<QJsonObject> entries = journal.readAll();
	QCOMPARE(entries.size(), 2);
	QCOMPARE(entries.at(0).value(QStringLiteral("type")).toString(), QStringLiteral("turn/start"));
	QCOMPARE(entries.at(0).value(QStringLiteral("n")).toInt(), 1);
	QVERIFY(entries.at(0).value(QStringLiteral("ts")).toDouble() > 0);
	QCOMPARE(entries.at(1).value(QStringLiteral("type")).toString(), QStringLiteral("turn/end"));
}

void TestUlinCoreStorage::journalSkipsBrokenLines()
{
	const QString path = m_tempDir.path() + QStringLiteral("/broken.jsonl");
	QVERIFY(writeFile(path, QByteArray(
		"{\"type\":\"a\"}\n"
		"not json\n"
		"\n"
		"{\"type\":\"b\"}\n")));

	UlinCoreJournal journal(path);
	const QList<QJsonObject> entries = journal.readAll();

	QCOMPARE(entries.size(), 2);
	QCOMPARE(entries.at(0).value(QStringLiteral("type")).toString(), QStringLiteral("a"));
	QCOMPARE(entries.at(1).value(QStringLiteral("type")).toString(), QStringLiteral("b"));
}

void TestUlinCoreStorage::journalClearRemovesFile()
{
	const QString path = m_tempDir.path() + QStringLiteral("/clear.jsonl");

	UlinCoreJournal journal(path);
	journal.append(QStringLiteral("x"));
	QVERIFY(QFile::exists(path));

	journal.clear();
	QVERIFY(!QFile::exists(path));
	QVERIFY(journal.readAll().isEmpty());
}

void TestUlinCoreStorage::journalEmptyPathIsNoOp()
{
	UlinCoreJournal journal;
	journal.append(QStringLiteral("x"), QJsonObject{ { QStringLiteral("a"), 1 } });

	QVERIFY(journal.readAll().isEmpty());
	journal.clear();
}

void TestUlinCoreStorage::settingsToolFailureLimitRoundTrip()
{
	UlinCoreSettings& settings = UlinCoreSettings::instance();
	settings.setDataDir(m_tempDir.path() + QStringLiteral("/settings-roundtrip"));
	QCOMPARE(settings.maxToolFailures(), 0);
	settings.setMaxToolFailures(7);
	settings.save();
	QFile file(settings.settingsPath());
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QJsonObject stored = QJsonDocument::fromJson(file.readAll()).object();
	QCOMPARE(stored.value(QStringLiteral("maxToolFailures")).toInt(), 7);
	file.close();
	settings.reload();
	QCOMPARE(settings.maxToolFailures(), 7);
	settings.setMaxToolFailures(0);
	settings.save();
	settings.reload();
	QCOMPARE(settings.maxToolFailures(), 0);
}

void TestUlinCoreStorage::settingsAdvancedSchemaRoundTrip()
{
	UlinCoreSettings& settings = UlinCoreSettings::instance();
	settings.setDataDir(m_tempDir.path() + QStringLiteral("/settings-advanced-schema"));
	QCOMPARE(settings.familiarityStrength(), 1.0);
	QCOMPARE(settings.intentReordering(), true);
	settings.setFamiliarityStrength(0.63);
	settings.setIntentReordering(false);
	settings.save();
	QFile file(settings.settingsPath());
	QVERIFY(file.open(QIODevice::ReadOnly));
	const QJsonObject stored = QJsonDocument::fromJson(file.readAll()).object();
	QCOMPARE(stored.value(QStringLiteral("familiarityStrength")).toDouble(), 0.63);
	QCOMPARE(stored.value(QStringLiteral("intentReordering")).toBool(), false);
	QVERIFY(!stored.contains(QStringLiteral("schemaIntuitionWeightedEnabled")));
	file.close();
	settings.reload();
	QCOMPARE(settings.familiarityStrength(), 0.63);
	QCOMPARE(settings.intentReordering(), false);

	settings.setFamiliarityStrength(3.0);
	QCOMPARE(settings.familiarityStrength(), 1.0);
	settings.setFamiliarityStrength(-2.0);
	QCOMPARE(settings.familiarityStrength(), 0.0);
	settings.resetToDefaults();
	QCOMPARE(settings.familiarityStrength(), 1.0);
	QCOMPARE(settings.intentReordering(), true);
}
