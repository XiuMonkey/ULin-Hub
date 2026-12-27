#pragma once

// QML 暴露面：组合 common 服务，不继承、不持有 Hub。
#include "qmlbridge/BridgeCommon.h"
#include "common/agent/ulincore/settings/ModelSettings.h"

// UlinCore 后端设置的 QML 面：provider / model / 读写开关，全部转发给 UlinCore::UlinCoreSettings。
class UlinCoreSettingsBridge : public QObject
{
	Q_OBJECT
	Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
	Q_PROPERTY(bool writable READ writable NOTIFY changed)
	Q_PROPERTY(QVariantList providers READ providers NOTIFY providersChanged)
	Q_PROPERTY(QVariantList configuredProviders READ configuredProviders NOTIFY providersChanged)
	Q_PROPERTY(QVariantList models READ models NOTIFY modelsChanged)
	Q_PROPERTY(QVariantList failures READ failures NOTIFY modelsChanged)
	Q_PROPERTY(QVariantList candidates READ candidates NOTIFY modelsChanged)
	Q_PROPERTY(int groupCount READ groupCount NOTIFY modelsChanged)
	Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
	Q_PROPERTY(QString formFeedback READ formFeedback NOTIFY formFeedbackChanged)
	Q_PROPERTY(QString notice READ notice NOTIFY statusChanged)
	Q_PROPERTY(QString selectedProvider READ selectedProvider NOTIFY changed)
	Q_PROPERTY(QString selectedModel READ selectedModel NOTIFY changed)
	Q_PROPERTY(bool selectedProviderHasKey READ selectedProviderHasKey NOTIFY changed)
	Q_PROPERTY(QString systemPrompt READ systemPrompt WRITE setSystemPrompt NOTIFY changed)
	Q_PROPERTY(QString workspaceRoot READ workspaceRoot WRITE setWorkspaceRoot NOTIFY changed)
	Q_PROPERTY(int toolThreads READ toolThreads WRITE setToolThreads NOTIFY changed)
	Q_PROPERTY(int maxSteps READ maxSteps WRITE setMaxSteps NOTIFY changed)
	Q_PROPERTY(int maxToolFailures READ maxToolFailures WRITE setMaxToolFailures NOTIFY changed)
	Q_PROPERTY(bool allowWrites READ allowWrites WRITE setAllowWrites NOTIFY changed)
	Q_PROPERTY(double familiarityStrength READ familiarityStrength WRITE setFamiliarityStrength NOTIFY changed)
	Q_PROPERTY(bool intentReordering READ intentReordering WRITE setIntentReordering NOTIFY changed)
	Q_PROPERTY(QString dataDir READ dataDir NOTIFY changed)
	Q_PROPERTY(QString settingsPath READ settingsPath NOTIFY changed)
	Q_PROPERTY(QString status READ status NOTIFY statusChanged)

public:
	explicit UlinCoreSettingsBridge(QObject* parent = nullptr);

	bool busy() const { return m_models->busy(); }
	bool writable() const { return m_models->writable(); }
	QVariantList providers() const { return m_models->providers(); }
	QVariantList configuredProviders() const { return UlinCore::UlinCoreSettings::instance().providers(); }
	QVariantList models() const { return m_models->models(); }
	QVariantList failures() const { return m_models->failures(); }
	QVariantList candidates() const { return m_models->candidates(); }
	int groupCount() const { return m_models->groupCount(); }
	QString statusText() const { return m_models->statusText(); }
	QString formFeedback() const { return m_models->formFeedback(); }
	QString notice() const { return m_models->notice(); }
	QString selectedProvider() const { return UlinCore::UlinCoreSettings::instance().selectedProvider(); }
	QString selectedModel() const { return UlinCore::UlinCoreSettings::instance().selectedModel(); }
	bool selectedProviderHasKey() const { return UlinCore::UlinCoreSettings::instance().selectedProviderHasKey(); }
	QString systemPrompt() const { return UlinCore::UlinCoreSettings::instance().systemPrompt(); }
	QString workspaceRoot() const { return UlinCore::UlinCoreSettings::instance().workspaceRoot(); }
	int toolThreads() const { return UlinCore::UlinCoreSettings::instance().toolThreads(); }
	int maxSteps() const { return UlinCore::UlinCoreSettings::instance().maxSteps(); }
	int maxToolFailures() const { return UlinCore::UlinCoreSettings::instance().maxToolFailures(); }
	bool allowWrites() const { return UlinCore::UlinCoreSettings::instance().allowWrites(); }
	double familiarityStrength() const { return UlinCore::UlinCoreSettings::instance().familiarityStrength(); }
	bool intentReordering() const { return UlinCore::UlinCoreSettings::instance().intentReordering(); }
	QString dataDir() const { return UlinCore::UlinCoreSettings::instance().dataDir(); }
	QString settingsPath() const { return UlinCore::UlinCoreSettings::instance().settingsPath(); }
	QString status() const { return UlinCore::UlinCoreSettings::instance().status(); }

	void setSystemPrompt(const QString& value) { UlinCore::UlinCoreSettings::instance().setSystemPrompt(value); }
	void setWorkspaceRoot(const QString& value) { UlinCore::UlinCoreSettings::instance().setWorkspaceRoot(value); }
	void setToolThreads(int value) { UlinCore::UlinCoreSettings::instance().setToolThreads(value); }
	void setMaxSteps(int value) { UlinCore::UlinCoreSettings::instance().setMaxSteps(value); }
	void setMaxToolFailures(int value) { UlinCore::UlinCoreSettings::instance().setMaxToolFailures(value); }
	void setAllowWrites(bool value) { UlinCore::UlinCoreSettings::instance().setAllowWrites(value); }
	void setFamiliarityStrength(double value) { UlinCore::UlinCoreSettings::instance().setFamiliarityStrength(value); }
	void setIntentReordering(bool value) { UlinCore::UlinCoreSettings::instance().setIntentReordering(value); }

	Q_INVOKABLE void addProvider(const QString& name, const QString& baseUrl, const QString& apiKey)
	{
		UlinCore::UlinCoreSettings::instance().addProvider(name, baseUrl, apiKey);
	}
	Q_INVOKABLE void updateProvider(const QString& id, const QString& name, const QString& baseUrl, const QString& apiKey)
	{
		UlinCore::UlinCoreSettings::instance().updateProvider(id, name, baseUrl, apiKey);
	}
	Q_INVOKABLE void removeProvider(const QString& id)
	{
		UlinCore::UlinCoreSettings::instance().removeProvider(id);
	}
	Q_INVOKABLE void selectProvider(const QString& id)
	{
		UlinCore::UlinCoreSettings::instance().selectProvider(id);
	}
	Q_INVOKABLE void addModel(const QString& providerId, const QString& id, const QString& name, int maxTokens, double temperature)
	{
		UlinCore::UlinCoreSettings::instance().addModel(providerId, id, name, maxTokens, temperature);
	}
	Q_INVOKABLE void updateModel(const QString& providerId, const QString& modelId, const QString& name, int maxTokens, double temperature)
	{
		UlinCore::UlinCoreSettings::instance().updateModel(providerId, modelId, name, maxTokens, temperature);
	}
	Q_INVOKABLE void removeModel(const QString& providerId, const QString& modelId)
	{
		m_models->removeModel(providerId, modelId);
	}
	Q_INVOKABLE void selectModel(const QString& providerId, const QString& modelId)
	{
		UlinCore::UlinCoreSettings::instance().selectModel(providerId, modelId);
	}
	Q_INVOKABLE void fetchModels(const QString& providerId)
	{
		UlinCore::UlinCoreSettings::instance().fetchModels(providerId);
	}
	Q_INVOKABLE void submitModelForm(const QString& provider, const QString& id, const QString& name, const QString& contextWindow, const QString& maxTokens, const QString& efforts, const QString& apiKey)
	{
		m_models->submitModelForm(provider, id, name, contextWindow, maxTokens, efforts, apiKey);
	}
	Q_INVOKABLE void saveApiKey(const QString& provider, const QString& apiKey)
	{
		m_models->saveApiKey(provider, apiKey);
	}
	Q_INVOKABLE void discover(const QString& provider, const QString& apiKey)
	{
		m_models->discover(provider, apiKey);
	}
	Q_INVOKABLE void createCustomProvider(const QString& route, const QString& displayName, const QString& baseUrl, const QString& api, const QString& modelId, const QString& modelName, const QString& apiKey)
	{
		m_models->createCustomProvider(route, displayName, baseUrl, api, modelId, modelName, apiKey);
	}
	Q_INVOKABLE QString routeHint(const QString& provider) const
	{
		return m_models->routeHint(provider);
	}
	Q_INVOKABLE bool supportsThinkingLevels(const QString& provider) const
	{
		return m_models->supportsThinkingLevels(provider);
	}
	Q_INVOKABLE void save() { UlinCore::UlinCoreSettings::instance().save(); }
	Q_INVOKABLE void reload() { UlinCore::UlinCoreSettings::instance().reload(); }
	Q_INVOKABLE void resetToDefaults() { UlinCore::UlinCoreSettings::instance().resetToDefaults(); }
	Q_INVOKABLE void openDataDir() { UlinCore::UlinCoreSettings::instance().openDataDir(); }

signals:
	void changed();
	void statusChanged();
	void providersChanged();
	void modelsChanged();
	void busyChanged();
	void formFeedbackChanged();
	void statusTextChanged();

private:
	UlinCore::UlinCoreModelSettings* m_models = nullptr;
};
