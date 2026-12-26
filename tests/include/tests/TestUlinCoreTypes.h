#pragma once

// ------------------------------------------------------------------
// TestUlinCoreTypes.h
// ------------------------------------------------------------------
// 内核基础类型的 JSON 形态：这是会话快照 / 落盘 / 回灌模型的公共契约，
// 字段名或默认值一改，历史会话就读不回来了。
// ------------------------------------------------------------------

#include <QObject>

class TestUlinCoreTypes : public QObject
{
	Q_OBJECT

private slots:
	void roleNameRoundTrip();
	void intentCallJsonRoundTrip();
	void stepIdProtocolRoundTrip();
	void stepIdLegacyAndConflicts();
	void stepIdBusinessParameter();
	void constraintProtocolRoundTrip();
	void workflowSkillPrompt();
	void sharedGenerationMetadata();
	void messageJsonRoundTrip();
	void messageFactories();

	void usageAccumulates();
	void executeResultFailureText();
	void intentResultSuccessFallsBackToText();
	void intentResultFailureEnvelope();
	void intentResultKeepsDisplay();
	void intentResultTruncatesLargeData();

	void intentJsonRoundTrip();
	void chainStepStripsDefVarValue();
	void chainFillsDefaultStepIds();
	void chainBranchesJsonContract();
	void chainStepOnFalseRoundTrip();
	void chainShapeErrorsReported();
	void isTemplateEmptyCoversShapes();
};
