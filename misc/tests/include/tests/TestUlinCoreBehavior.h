#pragma once

// ------------------------------------------------------------------
// TestUlinCoreBehavior.h
// ------------------------------------------------------------------
// ULinCore 端到端行为测试：通过 UlinCoreKernel + 脚本化模型 + 临时工作区，
// 覆盖真实回合、定义、链、约束、填充、生成与持久化，而不是只测单个函数。
// ------------------------------------------------------------------

#include <QObject>

class TestUlinCoreBehavior : public QObject
{
	Q_OBJECT

private slots:
	void chatRoundTrip();
	void nativeWorkspaceSafety();
	void chainDefinitionReuse();
	void conditionalStepStop();
	void multiBranchAndLegacy();
	void fillerReasoningValue();
	void ruleDependentGenerationReuse();
	void rawGenAuthoringSave();
	void invalidDefinitionRejected();
	void cancelDropsLateReply();
};
