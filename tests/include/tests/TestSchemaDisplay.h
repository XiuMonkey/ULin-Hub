#pragma once

#include <QObject>

class TestSchemaDisplay : public QObject
{
	Q_OBJECT

private slots:
	void l0AllMetadataItemsExposed();
	void l1BaselineAlternatesWholeTools();
	void l1SkipsDedicatedMetadata();
	void encodeHonorsPerItemExposuresAndTags();
	void kernelWeightedRequestCarriesMarksAndOrder();
};
