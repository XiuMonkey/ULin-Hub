#pragma once

// pnpm store 自愈。
//
// profile 的 `node_modules/.modules.yaml` 会把 pnpm store 的**绝对路径**记下来，而 store 本身是
// 机器级缓存：会被清理、会随盘符或目录迁移而变。两者一旦不一致，pnpm 就拒掉这个 profile 的
// 全部 add / remove（ERR_PNPM_UNEXPECTED_STORE），用户侧只看到"插件市场什么都装不上"。
// 这里在启动时把三方对齐：pnpm-workspace.yaml 的 storeDir 设置、.modules.yaml 里的记录、
// 以及磁盘上真实存在的目录。

#include <QString>

namespace PnpmStore
{
	// 把 <dshHome>/profiles/web 的 store 钉到 <dshHome>/.pnpm-store，并修掉已经失配的记录。
	// 幂等：一致时只读几个文件，不写盘；profile 还没首次运行过时直接返回。
	void ensureProfile(const QString& dshHome);
}
