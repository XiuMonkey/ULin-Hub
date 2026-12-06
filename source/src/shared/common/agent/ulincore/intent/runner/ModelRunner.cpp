#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnInvoker.h"

#include <QEventLoop>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreModelRunner::prompt(const QString& rawText, const QString& promptText)
{
	m_kernel->m_turnInvoker->runPromptText(rawText, promptText);
}

void UlinCoreModelRunner::definition(const QString& rawText, const QJsonObject& definition)
{
	m_kernel->m_turnInvoker->runDefinitionResponse(rawText, definition);
}

void UlinCoreModelRunner::fail(const QString& error)
{
	emit m_kernel->errorOccurred(error);
}

} // namespace UlinCore
