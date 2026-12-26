#pragma once

#include <QObject>

class TestSchemaIntuition : public QObject
{
	Q_OBJECT

private slots:
	void refreshAlternatesAndWritesSeparateMarkFile();
	void loadRestoresMarksByIntentName();
	void protocolFollowsExposeAndSchemaMarks();
	void kernelPersistsMarksWithoutChangingIntent();
};
