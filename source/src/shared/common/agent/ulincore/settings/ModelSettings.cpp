#include "common/agent/ulincore/settings/ModelSettings.h"

#include "common/agent/ulincore/settings/Settings.h"
#include "common/appearance/TranslationManager.h"

#include <QVariantMap>

namespace UlinCore
{
namespace
{
QVariantMap findProvider(const QVariantList& rows, const QString& id)
{
	for (const QVariant& value : rows) {
		const QVariantMap row = value.toMap();
		if (row.value(QStringLiteral("id")).toString() == id)
			return row;
	}
	return QVariantMap();
}
} // namespace

UlinCoreModelSettings::UlinCoreModelSettings(QObject* parent)
	: QObject(parent)
{
	auto& settings = UlinCoreSettings::instance();
	connect(&settings, &UlinCoreSettings::changed, this, [this]() {
		rebuildRows();
		emit statusTextChanged();
		});
	connect(&settings, &UlinCoreSettings::statusChanged, this, [this]() {
		emit statusChanged();
		emit statusTextChanged();
		});
	connect(&settings, &UlinCoreSettings::busyChanged, this, [this]() {
		emit busyChanged();
		emit statusTextChanged();
		});
	connect(&TranslationNotifier::instance(), &TranslationNotifier::languageChanged, this, [this]() {
		rebuildRows();
		emit statusTextChanged();
		});
	rebuildRows();
}

bool UlinCoreModelSettings::busy() const
{
	return UlinCoreSettings::instance().busy();
}

QString UlinCoreModelSettings::status() const
{
	return UlinCoreSettings::instance().status();
}

QString UlinCoreModelSettings::statusText() const
{
	QString text;
	if (busy() && m_models.isEmpty()) {
		text = qtTrId("model_loading_catalog");
	}
	else {
		text = qtTrId("model_catalog_summary_fmt").arg(m_models.size()).arg(m_providers.size());
	}
	const QString currentStatus = status();
	if (!currentStatus.isEmpty())
		text += QStringLiteral(" ") + currentStatus;
	return text;
}

void UlinCoreModelSettings::submitModelForm(const QString& provider, const QString& id, const QString& name, const QString& contextWindow, const QString& maxTokens, const QString& efforts, const QString& apiKey)
{
	Q_UNUSED(contextWindow);
	Q_UNUSED(efforts);
	if (provider.trimmed().isEmpty()) {
		setFormFeedback(qtTrId("model_select_provider_first"));
		return;
	}
	if (id.trimmed().isEmpty()) {
		setFormFeedback(qtTrId("model_id_required"));
		return;
	}

	const QString typedKey = apiKey.trimmed();
	if (!typedKey.isEmpty())
		saveApiKey(provider, typedKey);

	// 最大输出可选：留空或非法值都按 0（不限制，不发送 max_tokens）处理。
	int tokens = 0;
	bool ok = false;
	const int parsed = maxTokens.trimmed().toInt(&ok);
	if (ok && parsed > 0)
		tokens = parsed;
	UlinCoreSettings::instance().addModel(provider, id.trimmed(), name.trimmed(), tokens, 0.2);
	setFormFeedback(qtTrId("model_added_fmt").arg(id.trimmed()));
}

void UlinCoreModelSettings::saveApiKey(const QString& provider, const QString& apiKey)
{
	const QVariantMap row = findProvider(UlinCoreSettings::instance().providers(), provider);
	if (row.isEmpty())
		return;
	UlinCoreSettings::instance().updateProvider(provider, row.value(QStringLiteral("name")).toString(), row.value(QStringLiteral("baseUrl")).toString(), apiKey);
	setFormFeedback(qtTrId("ulincore_model_api_key_saved"));
}

void UlinCoreModelSettings::discover(const QString& provider, const QString& apiKey)
{
	const QString typedKey = apiKey.trimmed();
	if (!typedKey.isEmpty())
		saveApiKey(provider, typedKey);
	if (!provider.isEmpty())
		UlinCoreSettings::instance().fetchModels(provider);
	setFormFeedback(qtTrId("provider_fetching_models"));
}

void UlinCoreModelSettings::createCustomProvider(const QString& route, const QString& displayName, const QString& baseUrl, const QString& api, const QString& modelId, const QString& modelName, const QString& apiKey)
{
	Q_UNUSED(api);
	const QString providerName = displayName.trimmed().isEmpty() ? route : displayName.trimmed();
	UlinCoreSettings::instance().addProvider(providerName, baseUrl, apiKey);
	const QVariantList rows = UlinCoreSettings::instance().providers();
	if (!rows.isEmpty() && !modelId.trimmed().isEmpty()) {
		const QString providerId = rows.last().toMap().value(QStringLiteral("id")).toString();
		UlinCoreSettings::instance().addModel(providerId, modelId, modelName, 0, 0.2);
	}
	setFormFeedback(qtTrId("ulincore_model_provider_added_fmt").arg(providerName));
}

void UlinCoreModelSettings::removeModel(const QString& provider, const QString& id)
{
	UlinCoreSettings::instance().removeModel(provider, id);
}

QString UlinCoreModelSettings::routeHint(const QString& provider) const
{
	Q_UNUSED(provider);
	return qtTrId("model_route_hint_ulincore");
}

bool UlinCoreModelSettings::supportsThinkingLevels(const QString& provider) const
{
	Q_UNUSED(provider);
	return false;
}

void UlinCoreModelSettings::rebuildRows()
{
	QVariantList providers;
	QVariantList models;
	const QVariantList rawProviders = UlinCoreSettings::instance().providers();
	for (const QVariant& providerValue : rawProviders) {
		const QVariantMap provider = providerValue.toMap();
		const QString providerId = provider.value(QStringLiteral("id")).toString();
		const QString providerName = provider.value(QStringLiteral("name")).toString();
		const bool keyConfigured = !provider.value(QStringLiteral("apiKey")).toString().isEmpty();
		const QString credentialText = keyConfigured
			? qtTrId("ulincore_model_credential_configured")
			: qtTrId("ulincore_model_credential_missing");

		QVariantMap providerRow;
		providerRow.insert(QStringLiteral("provider"), providerId);
		providerRow.insert(QStringLiteral("label"), providerName);
		providerRow.insert(QStringLiteral("displayName"), providerName);
		providerRow.insert(QStringLiteral("settingsNs"), QStringLiteral("ulincore"));
		providerRow.insert(QStringLiteral("settingsPath"), QVariantList());
		providerRow.insert(QStringLiteral("active"), true);
		providerRow.insert(QStringLiteral("declared"), true);
		providerRow.insert(QStringLiteral("noApiKey"), false);
		providerRow.insert(QStringLiteral("keyKnown"), true);
		providerRow.insert(QStringLiteral("keyConfigured"), keyConfigured);
		providerRow.insert(QStringLiteral("keyWritable"), true);
		providerRow.insert(QStringLiteral("keyReadonly"), false);
		providerRow.insert(QStringLiteral("credentialText"), credentialText);
		providers.append(providerRow);

		const QVariantList providerModels = provider.value(QStringLiteral("models")).toList();
		for (const QVariant& modelValue : providerModels) {
			const QVariantMap model = modelValue.toMap();
			const QString modelId = model.value(QStringLiteral("id")).toString();
			const QString modelName = model.value(QStringLiteral("name")).toString();
			QVariantMap modelRow;
			modelRow.insert(QStringLiteral("provider"), providerId);
			modelRow.insert(QStringLiteral("providerName"), providerName);
			modelRow.insert(QStringLiteral("id"), modelId);
			modelRow.insert(QStringLiteral("name"), modelName.isEmpty() ? modelId : modelName);
			modelRow.insert(QStringLiteral("description"), QString());
			modelRow.insert(QStringLiteral("hasContextWindow"), false);
			modelRow.insert(QStringLiteral("contextWindow"), 0);
			const int maxTokens = model.value(QStringLiteral("maxTokens")).toInt();
			modelRow.insert(QStringLiteral("hasMaxTokens"), maxTokens > 0);
			modelRow.insert(QStringLiteral("maxTokens"), maxTokens);
			modelRow.insert(QStringLiteral("temperature"), model.value(QStringLiteral("temperature")));
			modelRow.insert(QStringLiteral("declared"), true);
			modelRow.insert(QStringLiteral("userDeclared"), true);
			modelRow.insert(QStringLiteral("hasReasoning"), false);
			modelRow.insert(QStringLiteral("reasoningDisabled"), true);
			modelRow.insert(QStringLiteral("settingsNs"), QStringLiteral("ulincore"));
			modelRow.insert(QStringLiteral("settingsWritable"), true);
			modelRow.insert(QStringLiteral("levels"), QVariantList());
			modelRow.insert(QStringLiteral("providerKeyReadonly"), false);
			modelRow.insert(QStringLiteral("providerCredentialText"), credentialText);
			modelRow.insert(QStringLiteral("providerNoApiKey"), false);
			modelRow.insert(QStringLiteral("providerKeyKnown"), true);
			modelRow.insert(QStringLiteral("providerKeyConfigured"), keyConfigured);
			modelRow.insert(QStringLiteral("reasoningText"), qtTrId("model_think_not_offered"));
			modelRow.insert(QStringLiteral("configSourceText"), qtTrId("model_source_settings_user"));
			modelRow.insert(QStringLiteral("writebackText"), QStringLiteral("ulincore · models"));
			models.append(modelRow);
		}
	}
	m_providers = providers;
	m_models = models;
	emit rowsChanged();
}

void UlinCoreModelSettings::setFormFeedback(const QString& text)
{
	if (m_formFeedback == text)
		return;
	m_formFeedback = text;
	emit formFeedbackChanged();
}
} // namespace UlinCore
