#pragma once

// ULinCore 模型列表适配：把 provider / model 配置摊平成模型页需要的行与文案，并承接页面命令。
// 与 DSH 侧 SettingsController 各自独立，互不读写对方数据源。

#include <QObject>
#include <QString>
#include <QVariantList>

namespace UlinCore
{
class UlinCoreModelSettings : public QObject
{
	Q_OBJECT

public:
	explicit UlinCoreModelSettings(QObject* parent = nullptr);

	bool busy() const;
	bool writable() const { return true; }
	QString status() const;
	QString notice() const { return status(); }
	QString formFeedback() const { return m_formFeedback; }
	QVariantList providers() const { return m_providers; }
	QVariantList models() const { return m_models; }
	QVariantList failures() const { return QVariantList(); }
	QVariantList candidates() const { return QVariantList(); }
	int groupCount() const { return m_providers.size(); }
	QString statusText() const;

	void submitModelForm(const QString& provider, const QString& id, const QString& name, const QString& contextWindow, const QString& maxTokens, const QString& efforts, const QString& apiKey);
	void saveApiKey(const QString& provider, const QString& apiKey);
	void discover(const QString& provider, const QString& apiKey);
	void createCustomProvider(const QString& route, const QString& displayName, const QString& baseUrl, const QString& api, const QString& modelId, const QString& modelName, const QString& apiKey);
	void removeModel(const QString& provider, const QString& id);
	QString routeHint(const QString& provider) const;
	bool supportsThinkingLevels(const QString& provider) const;

signals:
	void rowsChanged();
	void statusChanged();
	void statusTextChanged();
	void busyChanged();
	void formFeedbackChanged();

private:
	void rebuildRows();
	void setFormFeedback(const QString& text);

	QVariantList m_providers;
	QVariantList m_models;
	QString m_formFeedback;
};
} // namespace UlinCore
