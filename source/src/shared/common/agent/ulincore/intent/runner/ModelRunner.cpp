#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"

#include <QEventLoop>
#include <QJsonDocument>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreModelRunner::prompt(const QString& promptText)
{
	m_kernel->m_turnFulfiller->runPromptText(promptText);
}

void UlinCoreModelRunner::definition(const QString& rawText, const QJsonObject& definition)
{
	m_kernel->m_turnFulfiller->respond(rawText, QString::fromUtf8(QJsonDocument(definition).toJson(QJsonDocument::Indented)), true);
}

void UlinCoreModelRunner::fail(const QString& error)
{
	m_kernel->m_turnFulfiller->fail(error);
}

} // namespace UlinCore
