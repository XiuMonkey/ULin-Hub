#include "common/agent/ulincore/intent/runner/CallScheduler.h"

#include "common/agent/ulincore/intent/IntentRunner.h"

#include <QRunnable>
#include <QThreadPool>

#include <utility>

namespace UlinCore
{
namespace
{
class CallRunnable : public QRunnable
{
public:
	explicit CallRunnable(std::function<void()> fn)
		: m_fn(std::move(fn))
	{
		setAutoDelete(true);
	}

	void run() override { m_fn(); }

private:
	std::function<void()> m_fn;
};
} // namespace

UlinCoreCallScheduler::UlinCoreCallScheduler(UlinCoreNativeRegistry* registry, int threads)
	: m_registry(registry)
	, m_pool(std::make_unique<QThreadPool>())
{
	setThreadCount(threads);
}

UlinCoreCallScheduler::~UlinCoreCallScheduler()
{
	if (m_pool)
		m_pool->clear();
}

void UlinCoreCallScheduler::setThreadCount(int threads)
{
	if (m_pool)
		m_pool->setMaxThreadCount(qBound(1, threads, 16));
}

void UlinCoreCallScheduler::clear()
{
	if (m_pool)
		m_pool->clear();
}

void UlinCoreCallScheduler::execute(const Intent& intent, const QJsonObject& arguments,
	const ExecutorContext& context, IntentResolver resolver, VariableFiller filler,
	Completion completion)
{
	auto caller = std::make_shared<UlinCoreIntentRunner>(
		intent, m_registry, std::move(resolver), std::move(filler));
	m_pool->start(new CallRunnable([caller, arguments, context, completion = std::move(completion)]() {
		const IntentResult result = caller->call(arguments, context);
		if (completion)
			completion(result);
	}));
}
} // namespace UlinCore
