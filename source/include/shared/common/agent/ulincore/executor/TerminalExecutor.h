#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"

namespace UlinCore
{
// builtin.terminal：在工作区内执行 shell 命令。
// 是否允许执行由 ExecutorContext::allowShell 控制，工作目录由 allowFullAccess 控制。
class UlinCoreTerminalExecutor final : public UlinCoreNativeExecutor
{
public:
	ExecuteResult execute(const QJsonObject& arguments, const ExecutorContext& context) override;
};

void registerTerminalExecutor(UlinCoreNativeRegistry& registry);
} // namespace UlinCore
