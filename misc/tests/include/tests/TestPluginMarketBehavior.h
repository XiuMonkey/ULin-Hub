#pragma once

#include <QObject>

class TestPluginMarketBehavior : public QObject
{
	Q_OBJECT

private slots:
	void marketLoadsRegistryAndInstalled();
	void installPluginThenRestartLoadsIt();
	void blockedBuildsApproveAndRetry();
	void installFailureKeepsFailedTask();
	void updateAndUninstallInstalledPlugin();
	void pnpmStoreRealignsMismatchedStore();
};
