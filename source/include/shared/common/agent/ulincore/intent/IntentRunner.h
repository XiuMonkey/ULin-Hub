#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"
#include "common/agent/ulincore/intent/Intent.h"

#include <functional>

namespace UlinCore
{
// 调用一棵 Intent（Native 或 Chain）。call 是 Intent 语义，不是原生 execute。
class UlinCoreIntentRunner
{
public:
	using IntentResolver = std::function<Intent(const QString&)>;
	using VariableFiller = std::function<bool(const QJsonObject& request,
		const QJsonObject& context, QJsonValue* value, QString* error)>;

	UlinCoreIntentRunner(Intent intent, UlinCoreNativeRegistry* executors,
		IntentResolver resolver, VariableFiller filler = {});

	IntentResult call(const QJsonObject& arguments, const ExecutorContext& context);

private:
	Intent m_intent;
	UlinCoreNativeRegistry* m_executors = nullptr;
	IntentResolver m_resolve;
	VariableFiller m_fillVariable;
};
} // namespace UlinCore
