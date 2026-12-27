#pragma once

#include <QObject>

class TestUlinCoreFiller : public QObject
{
	Q_OBJECT
private slots:
	void investigateAndFill();
	void reasoningOnNonNullStepUsesFiller();
	void rejectUnauthorizedCalls();
	void restrictCallerAndCapabilities();
	void requireOneTypedAssignment();
	void successiveVariables();
	void falseyValues_data();
	void falseyValues();
	void cancellationAndBudget();
	void agentCanReuseChain();
};
