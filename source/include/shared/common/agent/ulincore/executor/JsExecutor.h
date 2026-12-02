#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"

namespace UlinCore
{
// 在隔离的 QJSEngine 中执行纯计算型 JavaScript。
// 不暴露 QFile / QProcess / QObject 等原生能力，脚本只能访问 args 与 context。
class UlinCoreJsExecutor final : public UlinCoreNativeExecutor
{
public:
	ExecuteResult execute(const QJsonObject& arguments, const ExecutorContext& context) override;
};

// 注册到 "builtin.js"；注册本身不依赖任何 Intent。
void registerJsExecutor(UlinCoreNativeRegistry& registry);
} // namespace UlinCore
