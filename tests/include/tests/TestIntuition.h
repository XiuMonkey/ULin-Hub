#pragma once

#include <QObject>

class TestIntuition : public QObject
{
	Q_OBJECT

private slots:
	void beforeNextOutputEntersNextRequestAtTail();
	void afterCurrentOutputStaysAfterToolResponses();
	void afterCurrentOutputBeforeNextUserText();
	void insertAtExplicitPositionAndRemove();
	void invalidAfterCurrentOutputDoesNotQueue();
	void sessionResetDropsPendingInjections();
	void kernelRequestShowsOverlayWithoutMutatingSession();
};
