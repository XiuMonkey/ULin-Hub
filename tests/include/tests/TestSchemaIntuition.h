#pragma once

#include <QObject>

class TestSchemaIntuition : public QObject
{
	Q_OBJECT

private slots:
	void weightedExposureUsesBaseWeightsAndQuota();
	void tagsAreWeightedAndObservedIndividually();
	void familiarityLowersExposureAndDecays();
	void gentleFamiliarityRequiresRepeatedUse();
	void optimizedFamiliarityIgnoresUnrelatedCallsAndCaps();
	void familiarityStrengthMapsToOptimizationProfiles();
	void exposureBudgetCanBeTightened();
	void familiarityCanBeDisabled();
	void reorderCanBeDisabled();
	void fixedExposureRatioOverridesWeightedQuota();
	void customWeightsLearnFromFullExposureSuccesses();
	void marksWeightsAndFamiliarityPersistSeparately();
	void kernelPersistsMarksWithoutChangingIntent();
};
