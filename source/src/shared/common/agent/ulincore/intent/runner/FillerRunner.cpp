#include "common/agent/ulincore/intent/runner/FillerRunner.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"

#include <QMetaObject>
#include <QThread>

namespace UlinCore
{
bool UlinCoreFillerRunner::fill(int generation, const QJsonObject& request, const QJsonObject& context,
	QJsonValue* value, QString* error)
{
	bool filled = false;
	auto run = [&]() {
		if (generation != m_kernel->m_turnFulfiller->m_generation) {
			if (error)
				*error = QStringLiteral("variable filling cancelled");
			return;
		}
		filled = m_kernel->m_fillRunner->runFillBlocking(request, context, value, error);
	};
	if (QThread::currentThread() == m_kernel->thread())
		run();
	else
		QMetaObject::invokeMethod(m_kernel, run, Qt::BlockingQueuedConnection);
	return filled;
}
} // namespace UlinCore
