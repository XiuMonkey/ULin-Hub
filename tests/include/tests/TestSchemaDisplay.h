#pragma once

#include <QObject>

class TestSchemaDisplay : public QObject
{
	Q_OBJECT

private slots:
	void fullMetadataItemsExposed();
	void alternatingModeAlternatesWholeTools();
	void alternatingModeSkipsDedicatedMetadata();
	void encodeHonorsPerItemExposuresAndTags();
	void kernelWeightedRequestCarriesMarksAndOrder();
};
