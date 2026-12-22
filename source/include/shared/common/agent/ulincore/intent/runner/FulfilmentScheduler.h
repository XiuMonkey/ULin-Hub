#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"
#include "common/agent/ulincore/intent/Intent.h"
#include "common/agent/ulincore/types/Types.h"

#include <QJsonObject>
#include <QString>

#include <functional>
#include <memory>

class QThreadPool;

namespace UlinCore
{
// 只负责执行一棵 Intent（Native / Chain）：不持有 Kernel、不碰会话、不发信号。
// 完成回调在工作线程触发，调用方自行切回自己的线程。
class UlinCoreFulfilmentScheduler
{
public:
	using IntentResolver = std::function<Intent(const QString&)>;
	using VariableFiller = std::function<bool(const QJsonObject& request,
		const QJsonObject& context, QJsonValue* value, QString* error)>;
	using Completion = std::function<void(const IntentResult&)>;

	UlinCoreFulfilmentScheduler(UlinCoreNativeRegistry* registry, int threads);
	~UlinCoreFulfilmentScheduler();

	void setThreadCount(int threads);
	void clear();

	void execute(const Intent& intent, const QJsonObject& arguments,
		const ExecutorContext& context,
		IntentResolver resolver, VariableFiller filler,
		Completion completion);

private:
	UlinCoreNativeRegistry* m_registry = nullptr;
	std::unique_ptr<QThreadPool> m_pool;
};
} // namespace UlinCore
