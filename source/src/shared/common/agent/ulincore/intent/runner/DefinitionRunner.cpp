#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"

#include <QEventLoop>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
bool UlinCoreDefinitionRunner::add(const Intent& intent, const IntentFulfilmentRequest& fulfilment)
{
	QString error;
	if (!m_kernel->addIntent(intent, fulfilment.save(), &error)) {
		m_kernel->m_turnFulfiller->fail(error);
		return false;
	}
	if (fulfilment.defineOnly())
		m_kernel->m_turnFulfiller->respond(fulfilment.rawText, QStringLiteral("intent %1 saved").arg(intent.name));
	return true;
}

UlinCoreShapeRunner::UlinCoreShapeRunner(UlinCoreKernel* kernel,
	UlinCoreNativeRegistry* registry, int threads)
	: m_kernel(kernel)
	, m_scheduler(registry, threads)
{
}

} // namespace UlinCore
