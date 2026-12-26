#pragma once

// ------------------------------------------------------------------
// TestSessionCommands.h
// ------------------------------------------------------------------
// DSH RPC 载荷的 wire 形状：键名写错不会编译报错，只会在运行时被服务端拒掉
// （严格 codec），所以这里按“可选的必须省、必填的必须在”逐条钉住。
// ------------------------------------------------------------------

#include <QObject>

class TestSessionCommands : public QObject
{
	Q_OBJECT

private slots:
	void emptyArgsHasNoKeys();
	void sessionListUsesUnderscoreRequest();

	void sessionAddressSessionKind();
	void sessionAddressSubagentKind();

	void sessionFollowDefaults();
	void sessionFollowCanDisableAssistantStream();
	void sessionPageOmitsOptionalArgs();
	void sessionPageIncludesWindow();

	void sessionPromptPlacesImagesFirst();
	void sessionPromptWithoutTextHasEmptyContent();

	void sessionSelectModelOmitsEmptyEffort();
	void sessionAttachmentUsesReferenceObject();
	void agentPresetSelectIsFlat();
	void settingsUpdateKeepsPatchOnly();
	void commandsExecuteSendsWholeLine();
	void terminalCreateOmitsDefaultShell();
	void terminalWriteKeepsCarriageReturn();
	void credentialsSetHasRefAndValue();

	void eventsFromRecordsUnwrapsEvents();
	void eventsFromRecordsDropsSuperseded();
	void legacyRecordsWrapsBack();
};
