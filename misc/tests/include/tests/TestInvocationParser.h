#pragma once

// ------------------------------------------------------------------
// TestInvocationParser.h
// ------------------------------------------------------------------
// `/it` 调用语法的结构解析：只验“解析到了什么”，分流与执行由 Planner 负责。
// ------------------------------------------------------------------

#include <QObject>

class TestInvocationParser : public QObject
{
	Q_OBJECT

private slots:
	void plainTextFallsBackToPrompt();
	void slashItAloneIsEmptyPrompt();
	void slashPrefixWithoutBoundaryIsPrompt();

	void intentNameOnly();
	void intentNameTerminatedByBrace();
	void argumentsWithColonSyntax();
	void argumentsWithQuotedKeys();
	void argumentsKeepNestedBracesInString();
	void unterminatedArgumentsReportError();

	void tagsAreReadCaseInsensitive();
	void callerAgentIsKept();
	void callerMustBeString();
	void generationModeString();
	void generationModeRulesObject();
	void promptOverrideString();
	void promptOverrideArrayTemplate();
	void definitionIsParsed();

	void arrowWithoutBraceReportsError();
	void textAfterMetadataBecomesPromptFallback();
};
