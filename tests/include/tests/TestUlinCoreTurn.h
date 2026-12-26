#pragma once

#include <QObject>

class TestUlinCoreTurn : public QObject
{
	Q_OBJECT
private slots:
	void synchronousRoutes();
	void persistentReplacement();
	void failedSaveSkipsExecution();
	void authoringUsageAndRetry();
	void skillGenerationAndExecution();
	void generationSaveFailure();
	void generatedChainWritesEntryBranch();
	void toolSaveFailure();
	void cancelAndDiscardLateReply();
};
