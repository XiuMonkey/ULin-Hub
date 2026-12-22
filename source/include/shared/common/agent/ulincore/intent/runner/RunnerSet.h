#pragma once

#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/intent/IntentFulfilmentRequest.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/runner/FulfilmentScheduler.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/model/Model.h"

#include <QMetaObject>
#include <QString>
#include <QVector>

class QEventLoop;

namespace UlinCore
{
class UlinCoreKernel;

// Runner 声明汇总；实现分散在 intent/runner/*.cpp。
class UlinCoreModelRunner
{
public:
	explicit UlinCoreModelRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void prompt(const QString& promptText);
	void definition(const QString& rawText, const QJsonObject& definition);
	void fail(const QString& error);

private:
	UlinCoreKernel* m_kernel = nullptr;
};

class UlinCoreGenerationRunner
{
public:
	explicit UlinCoreGenerationRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	void run(const IntentFulfilmentRequest& fulfilment);
	QString finishPendingGeneration(bool ok);

private:
	friend class UlinCoreTurnFulfiller;

	void runGeneration(const IntentFulfilmentRequest& fulfilment);
	void startAuthoring(int generation, const ModelRequest& request, const ModelCallbacks& callbacks);
	void runAgentAuthoring(const IntentFulfilmentRequest& fulfilment);
	void runRawAuthoring(const IntentFulfilmentRequest& fulfilment, const QString& feedback, int attempt);
	void beginRawExecution(const IntentFulfilmentRequest& fulfilment, const Intent& intent, const QJsonObject& args, const QString& rawText, int attempt);
	bool storeGenerated(const Intent& intent, bool persist);
	void executeAuthoredIntent(const Intent& intent, const QJsonObject& args,
		const QString& rawText);
	void runSkillAuthoring(const IntentFulfilmentRequest& fulfilment);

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
	QJsonObject m_pendingConstants;   // 逐个调用，成功后才提交本步 defConst
	int m_generationWorkSteps = 0;
	int m_generationStepCounter = 0;
	QList<IntentCall> m_generationCalls;
};

class UlinCoreDefinitionRunner
{
public:
	explicit UlinCoreDefinitionRunner(UlinCoreKernel* kernel) : m_kernel(kernel) {}
	bool add(const Intent& intent, const IntentFulfilmentRequest& fulfilment);

private:
	UlinCoreKernel* m_kernel = nullptr;
};

class UlinCoreShapeRunner
{public:
	UlinCoreShapeRunner(UlinCoreKernel* kernel, UlinCoreNativeRegistry* registry, int threads);
	void run(const ExecutionPlan& plan, const Intent& intent,
		const IntentFulfilmentRequest& fulfilment);

	void executeTool(const ExecutionPlan& plan, const Intent& intent, const QJsonObject& arguments,
		FulfilmentSource source, UlinCoreFulfilmentScheduler::Completion completion);
	void execute(const Intent& intent, const QJsonObject& arguments, const ExecutorContext& context,
		FulfilmentSource source,
		UlinCoreFulfilmentScheduler::Completion completion);
	void setThreadCount(int threads);
	void clear();

private:
	UlinCoreKernel* m_kernel = nullptr;
	UlinCoreFulfilmentScheduler m_scheduler;
};

// /it 直接执行：跑一次 Intent，收结果并交给回合统一收尾。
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
	void startFillStep();
	void handleFillComplete(const QList<IntentCall>& calls, const QString& text);
	void investigate(const QList<IntentCall>& calls, int index);
	void finish(const QString& error, const QJsonValue& value = {});
	bool active(quint64 round) const;

	UlinCoreKernel* m_kernel = nullptr;
	ModelRequest m_request;
	QJsonObject m_target;
	QJsonValue m_fillBlockingValue;
	QString m_fillBlockingError;
	QEventLoop* m_fillLoop = nullptr;
	int m_generation = 0;
	quint64 m_round = 0;
};

struct UlinCoreRunnerSet
{
	UlinCoreModelRunner* model;
	UlinCoreGenerationRunner* generation;
	UlinCoreDefinitionRunner* definition;
	UlinCoreShapeRunner* shape;
};} // namespace UlinCore
