#pragma once

#include "common/agent/ulincore/intent/IntentInvocation.h"

#include <QString>

namespace UlinCore
{
class IntentInvocationParser
{
public:
	// 解析 /it 入口；普通文本返回 Prompt。只做结构拆分，不校验语义。
	static IntentInvocation parse(const QString& rawText);
};
} // namespace UlinCore
