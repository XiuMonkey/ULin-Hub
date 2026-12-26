#pragma once

#include "common/agent/ulincore/types/Types.h"

#include <QList>
#include <QString>
#include <QtGlobal>

namespace UlinCore
{
class UlinCoreSession;
}

namespace UlinCore::Intuition
{
using ContextInjectionId = quint64;
inline constexpr ContextInjectionId InvalidContextInjectionId = 0;

// 模型上下文覆盖层：把内部生成的 Message 插进已有会话上下文，不写入会话账本、
// 不触发 UI 消息，也不获得任何执行权限。注入项保留到调用方 remove/clear，
// 因而在下一轮及后续模型请求中仍处于同一逻辑位置。
//
// 线程约束：与它绑定的 UlinCoreSession 同线程调用。
class UlinCoreContextInjector final
{
public:
	explicit UlinCoreContextInjector(UlinCoreSession* session = nullptr);

	// 切换会话会丢弃旧会话的待注入项。传入同一个 session 不会清空。
	void setSession(UlinCoreSession* session);

	// 在下一轮模型输出前插入：第一次 apply 时固定在上下文末尾，此后保持在该位置。
	ContextInjectionId injectBeforeNextModelOutput(const Message& message,
		const QString& source = QString());

	// 在当前 assistant 输出之后插入。若当前输出带 tool call，则排在其连续的
	// IntentResponse 之后，保持 assistant/tool 消息协议配对。没有当前输出返回 0。
	ContextInjectionId injectAfterCurrentOutput(const Message& message,
		const QString& source = QString());

	// 显式插在现有会话消息 historyIndex 之后（从 0 开始），不改变其他锚点。
	ContextInjectionId injectAfterContextMessage(int historyIndex, const Message& message,
		const QString& source = QString());

	bool remove(ContextInjectionId id);
	void clear();
	int pendingCount();

	// 按锚点应用于一份模型可见的历史快照并返回新列表；不修改传入的 history。
	// 锚点一旦解析就固定下来，后续 apply 不会重复插入或随新消息漂移。
	QList<Message> apply(const QList<Message>& history);

private:
	struct Entry
	{
		ContextInjectionId id = InvalidContextInjectionId;
		Message message;
		QString source;
		int anchor = -1;   // -1 = 待解析为下一次请求的尾部；否则为插入槽位 [0, size]
		bool afterCurrentOutput = false;
	};

	void dropIfSessionChanged();
	ContextInjectionId addEntry(const Message& message, const QString& source,
		int anchor, bool afterCurrentOutput);

	UlinCoreSession* m_session = nullptr;
	quint64 m_sessionRevision = 0;
	ContextInjectionId m_nextId = 1;
	QList<Entry> m_entries;
};
}
