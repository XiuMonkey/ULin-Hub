#include "common/agent/ulincore/intent/runner/FulfilmentScheduler.h"

#include "common/agent/ulincore/intent/IntentRunner.h"

#include <QRunnable>
#include <QScopeGuard>
#include <QThreadPool>

#include <utility>

namespace UlinCore
{
namespace
{
class FulfilmentRunnable : public QRunnable
{
public:
	explicit FulfilmentRunnable(std::function<void()> fn)
		: m_fn(std::move(fn))
	{
		setAutoDelete(true);
	}

	void run() override { m_fn(); }

private:
	std::function<void()> m_fn;
};
} // namespace

UlinCoreFulfilmentScheduler::UlinCoreFulfilmentScheduler(UlinCoreNativeRegistry* registry, int threads)
	: m_registry(registry)
	, m_pool(std::make_unique<QThreadPool>())
{
	setThreadCount(threads);
}

UlinCoreFulfilmentScheduler::~UlinCoreFulfilmentScheduler()
{
	if (m_pool)
		m_pool->clear();
}

void UlinCoreFulfilmentScheduler::setThreadCount(int threads)
{
	if (m_pool)
		m_pool->setMaxThreadCount(qBound(1, threads, 16));
}

void UlinCoreFulfilmentScheduler::clear()
{
	if (m_pool)
		m_pool->clear();
}

void UlinCoreFulfilmentScheduler::execute(const Intent& intent, const QJsonObject& arguments,
	const ExecutorContext& context, IntentResolver resolver, VariableFiller filler,
	Completion completion)
{
	if (filler) {
		// 外层链同步等待模型时让出线程额度，单线程配置也能调度调查工具。
		filler = [pool = m_pool.get(), fill = std::move(filler)](const QJsonObject& request,
			const QJsonObject& evidence, QJsonValue* value, QString* error) {
			pool->releaseThread();
			const auto restore = qScopeGuard([pool] { pool->reserveThread(); });
			return fill(request, evidence, value, error);
		};
	}
	auto runner = std::make_shared<UlinCoreIntentRunner>(
		intent, m_registry, std::move(resolver), std::move(filler));
	m_pool->start(new FulfilmentRunnable([runner, arguments, context, completion = std::move(completion)]() {
		const IntentResult result = runner->fulfil(arguments, context);
		if (completion)
			completion(result);
	}));
}
} // namespace UlinCore
