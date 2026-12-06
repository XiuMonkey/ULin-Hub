#pragma once

#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/types/Types.h"

#include <QList>
#include <QString>

namespace UlinCore
{
class UlinCoreKernel;

// 模型回合：发起一步、接回包、记账、决定继续工具还是结束。
class UlinCoreTurnInvoker
{
public:
	explicit UlinCoreTurnInvoker(UlinCoreKernel* kernel) : m_kernel(kernel) {}

	void runPromptText(const QString& rawText, const QString& promptText);
	void startStep(int generation);
	void finishTurn(int generation, bool ok, const QString& error,
		const QString& finalText, bool cancelled);
	void cancelTurn(const QString& reason);
	void runEmpty(const QString& rawText);
	void runDefinitionResponse(const QString& rawText, const QJsonObject& definition);
	bool running() const { return m_running; }

private:
	friend class UlinCoreKernel;
	friend class UlinCoreDirectExecutionRunner;
	friend class UlinCoreFillRunner;
	friend class UlinCoreGenerationRunner;

	ModelCallbacks makeCallbacks(int generation);
	void handleComplete(int generation, const QList<IntentCall>& calls,
		const QString& text, const QString& thinking, const Usage& usage,
		const QString& finishReason);
	void callIntent(int generation, const QList<IntentCall>& calls, int index);
	void completeIntentCall(int generation, const QList<IntentCall>& calls, int index,
		const IntentCall& call, const IntentResult& result);
	void emitTurnFinished(bool ok, const QString& error, const QString& finalText,
		bool cancelled);

	UlinCoreKernel* m_kernel = nullptr;

	bool m_running = false;
	bool m_cancelled = false;
	int m_generation = 0;
	QString m_turnId;
	int m_steps = 0;
	QString m_pendingText;
	QString m_pendingThinking;
	QString m_lastToolError;
	int m_toolErrorRepeats = 0;
	int m_toolErrorTotal = 0;
	Usage m_turnUsage;
};
} // namespace UlinCore
