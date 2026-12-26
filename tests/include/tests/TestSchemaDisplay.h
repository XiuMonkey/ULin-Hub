#pragma once

#include <QObject>

class TestSchemaDisplay : public QObject
{
	Q_OBJECT

private slots:
	void planL0KeepsEveryToolFull();
	void planL1AlternatesByPosition();
	void planL1CanStartSimplifiedAndHandlesSingleTool();
	void planL1PrefersNearestPreviousFullOnTie();
	void planSkipsToolsWithDedicatedMetadata();
	void planReferencesUseWireNames();
	void encodeL0MatchesLegacyAndIgnoresPlanForNonGeneration();
	void encodeL1StripsOnlyMetadataDescriptions();
	void simplifiedSchemaShapesProgressivelyDropStructure();
	void encodeL1LeavesBusinessParametersUnchanged();
	void kernelGenerationRequestCarriesL1Plan();
	void kernelDefaultsToL1AndChatIgnoresSchemaDetail();
};
