#pragma once

// ------------------------------------------------------------------
// TestUlinCoreSession.h
// ------------------------------------------------------------------
// 会话消息账本：追加、用量累计、快照/恢复。UI 完全依赖这里的顺序与信号。
// ------------------------------------------------------------------

#include <QObject>

class TestUlinCoreSession : public QObject
{
	Q_OBJECT

private slots:
	void defaultIdIsGenerated();
	void explicitIdIsKept();

	void appendFillsCreatedAtAndEmits();
	void lastUserTextSkipsAssistant();

	void usageAccumulatesAndClearResets();
	void snapshotRestoreRoundTrip();
	void restoreWithoutIdKeepsCurrent();
};
