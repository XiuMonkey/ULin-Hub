#pragma once

// ------------------------------------------------------------------
// TestBinding.h
// ------------------------------------------------------------------
// 值池解析、模板渲染、条件求值、参数绑定与链定义静态校验。
// 这些是 Intent 执行前的“编译期”检查，出错必须落到人话（error 文本会被回灌给模型）。
// ------------------------------------------------------------------

#include <QObject>

class TestBinding : public QObject
{
	Q_OBJECT

private slots:
	void scopeResolvesNamespaces();
	void scopeUnwrapsConstantValue();
	void scopeResolvesArrayIndex();
	void scopeUnknownNamespaceReportsError();
	void scopeUndefinedVariableReportsHint();
	void scopeMissingStepFieldReportsAvailableFields();

	void resolveValueExpandsNestedRefs();
	void renderTemplateJoinsArrayParts();
	void renderTemplateRejectsNonStringPart();

	void evaluateConditionsOperators();
	void evaluateConditionsRejectsUnknownOperator();
	void evaluateConditionsRequiresNumbers();
	void evaluateConditionsRejectsMalformedCondition();

	void bindParametersAppliesDefaults();
	void bindParametersReportsMissing();

	void parametersSchemaMarksRequired();
	void parametersSchemaAllowsRefs();

	void inferParametersTypes();
	void jsonTypeNameCoversScalars();

	void validateRuleDependentRejectsBareLiteral();
	void validateRuleDependentSkipsOutputStep();

	void validateIntentReferencesAcceptsPriorStep();
	void validateIntentReferencesAllowsCurrentStepNeeds();
	void validateIntentReferencesRejectsUnknownInput();
	void validateIntentReferencesRejectsForwardStepRef();
	void validateIntentReferencesRejectsDuplicateStepId();
	void validateIntentReferencesRejectsDefVarWithoutDescription();
	void validateIntentReferencesRejectsSkippedStepRef();
	void validateIntentGraphChecksShapeAndTargets();
	void validateIntentReferencesFollowsJumpPaths();
	void constraintsPairReasonsAndShortCircuit();
	void constraintsValidateBeforeEvaluation();
	void constraintsCheckReferenceOrder();
	void constraintsMigrateLegacy();
	void constraintsRejectMisplacedArguments();
	void liveDefVarUsesSourcePath();
};
