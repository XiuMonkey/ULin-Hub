#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"

namespace UlinCore
{
// 注册内置执行器：read_file / list_dir / write_file / search_text / output /
// js / terminal / web_search（均带 builtin. 前缀）。
void registerBuiltinExecutors(UlinCoreNativeRegistry& registry);
} // namespace UlinCore
