#pragma once

#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/intent/IntentInvocation.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/runner/CallScheduler.h"

#include <QHash>
#include <QMetaObject>
#include <QSet>
#include <QString>
#include <QVector>

class QEventLoop;

namespace UlinCore
{
class UlinCoreKernel;
struct ExecutionPlan;

// Runner 声明汇总；实现分散在 intent/runner/*.cpp。
class UlinCoreModelRunner
{
public:
	explicit UlinCoreModelRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void prompt(const QString& rawText, const QString& promptText);
	void definition(const QString& rawText, const QJsonObject& definition);
	void fail(const QString& error);

private:
	UlinCoreKernel* m_kernel = nullptr;
};

class UlinCoreGenerationRunner
{
public:
	explicit UlinCoreGenerationRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void run(const IntentInvocation& invocation);
	void finishGeneratedTurn(const QString& rawText, const QString& text);
	void finishPendingGeneration(bool ok);

private:
	friend class UlinCoreTurnInvoker;

	void runGeneration(const IntentInvocation& invocation);
	void runAgentAuthoring(const IntentInvocation& invocation);
	void runRawAuthoring(const IntentInvocation& invocation, const QString& feedback, int attempt);
	void beginRawExecution(const IntentInvocation& invocation, const Intent& intent, const QJsonObject& args, const QString& rawText, int attempt);
	void finishRawExecution(const IntentInvocation& invocation, int attempt, const QString& error);
	void executeAuthoredIntent(const Intent& intent, const QJsonObject& args,
		const QString& rawText);
	void runSkillAuthoring(const IntentInvocation& invocation);

	UlinCoreKernel* m_kernel = nullptr;

	bool m_generationPending = false;
	bool m_generationSave = false;
	QString m_generationName;
	QJsonValue m_generationPrompt;
	QJsonValue m_generationSkill;
	QJsonObject m_generationRules;
	QString m_generationMode;
	QVector<IntentParameter> m_generationParameters;
	QJsonObject m_generationInputs;
	UlinCoreScope m_generationScope;
	int m_generationWorkSteps = 0;
	QHash<QString, QString> m_generationStepIds;
	QSet<QString> m_generationUsedStepIds;
	int m_generationStepCounter = 0;
	int m_generationBatchStart = 0;
	QString m_generationActiveCallKey;
	QList<IntentCall> m_generationCalls;
	bool m_rawAwaitingResult = false;
	QMetaObject::Connection m_rawTurnConnection;
};

class UlinCoreDefinitionRunner
{
public:
	explicit UlinCoreDefinitionRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void add(const Intent& intent, bool persist);

private:
	UlinCoreKernel* m_kernel = nullptr;
};

class UlinCoreShapeRunner
{public:
	UlinCoreShapeRunner(UlinCoreKernel* kernel, UlinCoreNativeRegistry* registry, int threads);
	void run(const ExecutionPlan& plan, const Intent& intent,
		const IntentInvocation& invocation);

	void execute(const Intent& intent, const QJsonObject& arguments,
		const ExecutorContext& context,
		UlinCoreCallScheduler::IntentResolver resolver,
		UlinCoreCallScheduler::VariableFiller filler,
		UlinCoreCallScheduler::Completion completion);
	void setThreadCount(int threads);
	void clear();

private:
	UlinCoreKernel* m_kernel = nullptr;
	UlinCoreCallScheduler m_scheduler;
};

// /it 直接执行：开回合、跑一次 Intent、收结果、结束回合。
class UlinCoreDirectExecutionRunner
{
public:
	explicit UlinCoreDirectExecutionRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void run(const Intent& intent, const QJsonObject& args, const QString& rawText,
		const QJsonObject& bindings = QJsonObject());
	void finish(int generation, const QString& callId, const Intent& intent,
		const QJsonObject& args, const IntentResult& result);

private:
	UlinCoreKernel* m_kernel = nullptr;
};

// defVar 缺值时的变量填充回合。
class UlinCoreFillRunner
{
public:
	explicit UlinCoreFillRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	bool runFillBlocking(const QJsonObject& request, const QJsonObject& context,
		QJsonValue* value, QString* error);
	void cancel();

private:
	void startFillStep(int generation);
	void handleFillComplete(int generation, const QList<IntentCall>& calls);
	void finishFillSuccess();
	void finishFillFailure(const QString& error);

	UlinCoreKernel* m_kernel = nullptr;
	bool m_fillPending = false;
	QJsonArray m_fillRequests;
	QJsonObject m_fillEvidence;
	QJsonObject m_fillValues;
	QString m_fillReminder;
	QJsonValue m_fillBlockingValue;
	QString m_fillBlockingError;
	QEventLoop* m_fillLoop = nullptr;
	int m_fillRounds = 0;
	int m_fillIdleRounds = 0;
};

struct UlinCoreRunnerSet
{
	UlinCoreModelRunner* model;
	UlinCoreGenerationRunner* generation;
	UlinCoreDefinitionRunner* definition;
	UlinCoreShapeRunner* shape;
};} // namespace UlinCore
