#include "common/agent/ulincore/intent/runner/FillerRunner.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include <QMetaObject>
#include <QThread>

namespace UlinCore
{
bool UlinCoreFillerRunner::fill(const QJsonObject& request, const QJsonObject& context,
	QJsonValue* value, QString* error)
{
	bool filled = false;
	if (QThread::currentThread() == m_kernel->thread()) {
		filled = m_kernel->m_fillRunner->runFillBlocking(request, context, value, error);
	} else {
		QMetaObject::invokeMethod(m_kernel, [this, &request, &context, &filled, value, error]() {
			filled = m_kernel->m_fillRunner->runFillBlocking(request, context, value, error);
		}, Qt::BlockingQueuedConnection);
	}
	return filled;
}
} // namespace UlinCore
