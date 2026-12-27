#pragma once

// ------------------------------------------------------------------
// TestUlinCoreStorage.h
// ------------------------------------------------------------------
// 两处落盘：IntentStore（定义库，JSON 数组）与 Journal（JSONL 账本）。
// 都是"坏了就没法回放"的数据，重点验损坏输入与原子写。
// ------------------------------------------------------------------

#include <QObject>
#include <QTemporaryDir>

class TestUlinCoreStorage : public QObject
{
	Q_OBJECT

public:
	TestUlinCoreStorage();

private:
	QTemporaryDir m_tempDir;

private slots:
	void initTestCase();

	void storeEmptyPathIsNoOp();
	void storeSaveCreatesDirectoryAndReloads();
	void storeDuplicateNameLastWins();
	void storeInvalidJsonReportsError();
	void storeRejectsInvalidJumpGraph();
	void storeIgnoresEmptyName();
	void storeCatalogTextListsCapabilities();
	void storeStripsDefVarSamplesInMemory();

	void journalAppendsJsonLines();
	void journalSkipsBrokenLines();
	void journalClearRemovesFile();
	void journalEmptyPathIsNoOp();
	void settingsToolFailureLimitRoundTrip();
	void settingsAdvancedSchemaRoundTrip();
};
