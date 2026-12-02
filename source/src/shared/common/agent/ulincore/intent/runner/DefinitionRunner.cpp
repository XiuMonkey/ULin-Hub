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
void UlinCoreDefinitionRunner::add(const Intent& intent, bool persist)
{
	m_kernel->addIntent(intent, persist);
}

UlinCoreShapeRunner::UlinCoreShapeRunner(UlinCoreKernel* kernel,
	UlinCoreNativeRegistry* registry, int threads)
	: m_kernel(kernel)
	, m_scheduler(registry, threads)
{
}

} // namespace UlinCore
