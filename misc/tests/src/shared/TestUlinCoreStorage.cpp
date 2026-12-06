#include "TestUlinCoreStorage.h"

#include "TestTempDir.h"
#include "common/agent/ulincore/intent/IntentStore.h"
#include "common/agent/ulincore/core/Journal.h"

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

void TestUlinCoreStorage::storeIgnoresEmptyName()
{
	UlinCoreIntentStore store;
	store.add(makeIntent(QString()));
	store.add(makeIntent(QStringLiteral("   ")));

	QCOMPARE(store.size(), 0);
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
