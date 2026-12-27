#include "common/agent/ulincore/settings/Settings.h"

#include "common/agent/ulincore/prompt/PromptBuilder.h"

#include <QCoreApplication>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSaveFile>
#include <QUrl>
#include <QVariantMap>

#include <cmath>

namespace UlinCore
{
namespace
{
QString slugFor(const QString& text, const QString& fallback)
{
	QString slug = text.trimmed().toLower();
	slug.replace(QRegularExpression(QStringLiteral("[^a-z0-9]+")), QStringLiteral("-"));
	while (slug.startsWith(QLatin1Char('-')))
		slug.remove(0, 1);
	while (slug.endsWith(QLatin1Char('-')))
		slug.chop(1);
	return slug.isEmpty() ? fallback : slug;
}
} // namespace

UlinCoreSettings& UlinCoreSettings::instance()
{
	static UlinCoreSettings settings;
	return settings;
}

UlinCoreSettings::UlinCoreSettings(QObject* parent)
	: QObject(parent)
{
}

void UlinCoreSettings::setDataDir(const QString& dir)
{
	// 目录变化或尚未加载时才重读设置。
	if (m_dataDir == dir && m_loaded)
		return;
	m_dataDir = dir;
	m_loaded = false;
	ensureLoaded();
}

QString UlinCoreSettings::settingsPath() const
{
	const QString dir = m_dataDir.isEmpty()
		? QCoreApplication::applicationDirPath() + QStringLiteral("/data/ulincore")
		: m_dataDir;
	return dir + QStringLiteral("/settings.json");
}

const UlinCoreSettings::ProviderEntry* UlinCoreSettings::providerById(const QString& id) const
{
	for (const ProviderEntry& provider : m_providers) {
		if (provider.id == id)
			return &provider;
	}
	return nullptr;
}

const UlinCoreSettings::ModelEntry* UlinCoreSettings::modelById(const ProviderEntry& provider, const QString& id) const
{
	for (const ModelEntry& model : provider.models) {
		if (model.id == id)
			return &model;
	}
	return nullptr;
}

void UlinCoreSettings::selectFirstAvailable()
{
	// 保证选中的 provider/model 始终有效，失效时回退到第一个。
	if (m_providers.isEmpty()) {
		m_selectedProvider.clear();
		m_selectedModel.clear();
		return;
	}
	if (!providerById(m_selectedProvider))
		m_selectedProvider = m_providers.first().id;

	const ProviderEntry* provider = providerById(m_selectedProvider);
	if (!provider || provider->models.isEmpty()) {
		m_selectedModel.clear();
		return;
	}
	if (!modelById(*provider, m_selectedModel))
		m_selectedModel = provider->models.first().id;
}

void UlinCoreSettings::ensureLoaded()
{
	// 首次访问时读取 settings.json；文件不存在就落默认配置。
	if (m_loaded)
		return;
	m_loaded = true;

	if (m_dataDir.isEmpty())
		m_dataDir = QCoreApplication::applicationDirPath() + QStringLiteral("/data/ulincore");
	QDir().mkpath(m_dataDir);

	const QString path = settingsPath();
	if (!QFile::exists(path)) {
		resetToDefaults();
		return;
	}

	QFile file(path);
	if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
		return;
	const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();

	m_providers.clear();
	for (const QJsonValue& value : root.value(QStringLiteral("providers")).toArray()) {
		const QJsonObject object = value.toObject();
		ProviderEntry provider;
		provider.id = object.value(QStringLiteral("id")).toString().trimmed();
		if (provider.id.isEmpty())
			continue;
		provider.name = object.value(QStringLiteral("name")).toString();
		if (provider.name.isEmpty())
			provider.name = provider.id;
		provider.baseUrl = object.value(QStringLiteral("baseUrl")).toString().trimmed();
		provider.apiKey = object.value(QStringLiteral("apiKey")).toString().trimmed();

		for (const QJsonValue& modelValue : object.value(QStringLiteral("models")).toArray()) {
			const QJsonObject modelObject = modelValue.toObject();
			ModelEntry model;
			model.id = modelObject.value(QStringLiteral("id")).toString().trimmed();
			if (model.id.isEmpty())
				continue;
			model.name = modelObject.value(QStringLiteral("name")).toString();
			if (model.name.isEmpty())
				model.name = model.id;
			// 旧版 maxTokens 是固定默认上限（4096/8192）；新语义只认显式的 maxOutputTokens，
			// 未填写即 0 = 不发送 max_tokens，由模型/供应商决定默认上限。
			model.maxTokens = qMax(0, modelObject.value(QStringLiteral("maxOutputTokens")).toInt(0));
			model.temperature = modelObject.value(QStringLiteral("temperature")).toDouble(0.2);
			provider.models.append(model);
		}
		m_providers.append(provider);
	}

	if (m_providers.isEmpty())
		resetToDefaults();
	else
		selectFirstAvailable();

	m_selectedProvider = root.value(QStringLiteral("selectedProvider")).toString(m_selectedProvider);
	m_selectedModel = root.value(QStringLiteral("selectedModel")).toString(m_selectedModel);
	if (providerById(m_selectedProvider))
		selectFirstAvailable();

	const QString prompt = root.value(QStringLiteral("systemPrompt")).toString();
	if (!prompt.isEmpty())
		m_systemPrompt = prompt;
	const QString workspace = root.value(QStringLiteral("workspaceRoot")).toString().trimmed();
	if (!workspace.isEmpty())
		m_workspaceRoot = workspace;
	m_toolThreads = root.value(QStringLiteral("toolThreads")).toInt(m_toolThreads);
	// v1 的 maxSteps 是旧范围 1..64 内的硬上限（默认 48，测试配置为 64）。
	// v2 起 0 = 不限制，默认不限制；旧配置不继承该值，避免升级后仍被 64 步截断。
	const int settingsVersion = root.value(QStringLiteral("settingsVersion")).toInt(1);
	m_maxSteps = settingsVersion >= 2 ? qMax(0, root.value(QStringLiteral("maxSteps")).toInt(0)) : 0;
	m_maxToolFailures = qMax(0, root.value(QStringLiteral("maxToolFailures")).toInt(0));
	m_allowWrites = root.value(QStringLiteral("allowWrites")).toBool(m_allowWrites);
	m_allowFullAccess = root.value(QStringLiteral("allowFullAccess")).toBool(m_allowFullAccess);
	const double strength = root.value(QStringLiteral("familiarityStrength")).toDouble(m_familiarityStrength);
	m_familiarityStrength = std::isfinite(strength) ? qBound(0.0, strength, 1.0) : 1.0;
	m_intentReordering = root.value(QStringLiteral("intentReordering")).toBool(m_intentReordering);
}

QVariantList UlinCoreSettings::providers() const
{
	// QML 侧按行读取 provider 与 model，selected 只标记当前项。
	QVariantList rows;
	for (const ProviderEntry& provider : m_providers) {
		QVariantList models;
		for (const ModelEntry& model : provider.models) {
			models.append(QVariantMap{
				{ QStringLiteral("id"), model.id },
				{ QStringLiteral("name"), model.name },
				{ QStringLiteral("maxTokens"), model.maxTokens },
				{ QStringLiteral("temperature"), model.temperature }
			});
		}
		rows.append(QVariantMap{
			{ QStringLiteral("id"), provider.id },
			{ QStringLiteral("name"), provider.name },
			{ QStringLiteral("baseUrl"), provider.baseUrl },
			{ QStringLiteral("apiKey"), provider.apiKey },
			{ QStringLiteral("models"), models },
			{ QStringLiteral("selected"), provider.id == m_selectedProvider }
		});
	}
	return rows;
}

QString UlinCoreSettings::selectedBaseUrl() const
{
	const ProviderEntry* provider = providerById(m_selectedProvider);
	return provider ? provider->baseUrl : QString();
}

QString UlinCoreSettings::selectedApiKey() const
{
	const ProviderEntry* provider = providerById(m_selectedProvider);
	return provider ? provider->apiKey : QString();
}

QString UlinCoreSettings::selectedModelName() const
{
	const ProviderEntry* provider = providerById(m_selectedProvider);
	if (!provider)
		return QString();
	const ModelEntry* model = modelById(*provider, m_selectedModel);
	return model ? model->id : QString();
}

// 本地没填 key 时回落到环境变量，供首次启动直接可用。
bool UlinCoreSettings::selectedProviderHasKey() const
{
	if (!selectedApiKey().isEmpty())
		return true;
	return !qEnvironmentVariable("DEEPSEEK_API_KEY").isEmpty()
		|| !qEnvironmentVariable("OPENAI_API_KEY").isEmpty();
}

int UlinCoreSettings::selectedMaxTokens() const
{
	const ProviderEntry* provider = providerById(m_selectedProvider);
	if (!provider)
		return 0;
	const ModelEntry* model = modelById(*provider, m_selectedModel);
	return model ? model->maxTokens : 0;
}

double UlinCoreSettings::selectedTemperature() const
{
	const ProviderEntry* provider = providerById(m_selectedProvider);
	if (!provider)
		return 0.2;
	const ModelEntry* model = modelById(*provider, m_selectedModel);
	return model ? model->temperature : 0.2;
}

void UlinCoreSettings::addProvider(const QString& name, const QString& baseUrl, const QString& apiKey)
{
	// provider id 由名字生成 slug，冲突时追加序号。
	ProviderEntry provider;
	provider.id = slugFor(name, QStringLiteral("provider"));
	QString id = provider.id;
	for (int suffix = 2; providerById(id); ++suffix)
		id = provider.id + QStringLiteral("-%1").arg(suffix);
	provider.id = id;
	provider.name = name.trimmed().isEmpty() ? id : name.trimmed();
	provider.baseUrl = baseUrl.trimmed();
	provider.apiKey = apiKey.trimmed();
	m_providers.append(provider);
	m_selectedProvider = provider.id;
	m_selectedModel.clear();
	emit changed();
	save();
}

void UlinCoreSettings::updateProvider(const QString& id, const QString& name, const QString& baseUrl, const QString& apiKey)
{
	for (ProviderEntry& provider : m_providers) {
		if (provider.id != id)
			continue;
		provider.name = name.trimmed().isEmpty() ? provider.id : name.trimmed();
		provider.baseUrl = baseUrl.trimmed();
		provider.apiKey = apiKey.trimmed();
		selectFirstAvailable();
		emit changed();
		save();
		return;
	}
}

void UlinCoreSettings::removeProvider(const QString& id)
{
	for (int i = 0; i < m_providers.size(); ++i) {
		if (m_providers.at(i).id != id)
			continue;
		m_providers.removeAt(i);
		selectFirstAvailable();
		emit changed();
		save();
		return;
	}
}

void UlinCoreSettings::selectProvider(const QString& id)
{
	if (!providerById(id))
		return;
	m_selectedProvider = id;
	m_selectedModel.clear();
	selectFirstAvailable();
	emit changed();
	save();
}

void UlinCoreSettings::addModel(const QString& providerId, const QString& id, const QString& name, int maxTokens, double temperature)
{
	ProviderEntry* provider = nullptr;
	for (ProviderEntry& entry : m_providers) {
		if (entry.id == providerId) {
			provider = &entry;
			break;
		}
	}
	if (!provider)
		return;

	ModelEntry model;
	model.id = slugFor(id, slugFor(name, QStringLiteral("model")));
	if (model.id.isEmpty())
		return;
	QString unique = model.id;
	for (int suffix = 2; modelById(*provider, unique); ++suffix)
		unique = model.id + QStringLiteral("-%1").arg(suffix);
	model.id = unique;
	model.name = name.trimmed().isEmpty() ? model.id : name.trimmed();

	// maxTokens=0 表示不发送 max_tokens；正数作为可选的软上限。
	model.maxTokens = qMax(0, maxTokens);
	model.temperature = temperature;
	provider->models.append(model);

	if (m_selectedProvider == providerId && m_selectedModel.isEmpty())
		m_selectedModel = model.id;
	emit changed();
	save();
}

void UlinCoreSettings::updateModel(const QString& providerId, const QString& modelId, const QString& name, int maxTokens, double temperature)
{
	for (ProviderEntry& provider : m_providers) {
		if (provider.id != providerId)
			continue;
		for (ModelEntry& model : provider.models) {
			if (model.id != modelId)
				continue;
			model.name = name.trimmed().isEmpty() ? model.id : name.trimmed();
			model.maxTokens = qMax(0, maxTokens);
			model.temperature = temperature;
			emit changed();
			save();
			return;
		}
	}
}

void UlinCoreSettings::removeModel(const QString& providerId, const QString& modelId)
{
	for (ProviderEntry& provider : m_providers) {
		if (provider.id != providerId)
			continue;
		for (int i = 0; i < provider.models.size(); ++i) {
			if (provider.models.at(i).id != modelId)
				continue;
			provider.models.removeAt(i);
			if (m_selectedProvider == providerId && m_selectedModel == modelId) {
				m_selectedModel.clear();
				selectFirstAvailable();
			}
			emit changed();
			save();
			return;
		}
	}
}

void UlinCoreSettings::selectModel(const QString& providerId, const QString& modelId)
{
	const ProviderEntry* provider = providerById(providerId);
	if (!provider || !modelById(*provider, modelId))
		return;
	m_selectedProvider = providerId;
	m_selectedModel = modelId;
	emit changed();
	save();
}

void UlinCoreSettings::setStatus(const QString& status)
{
	m_status = status;
	emit statusChanged();
}

void UlinCoreSettings::setBusy(bool busy)
{
	if (m_busy == busy)
		return;
	m_busy = busy;
	emit busyChanged();
}

// GET <base>/models 拉取模型清单：只补新增项，不覆盖本地已配置的名称与参数。
void UlinCoreSettings::fetchModels(const QString& providerId)
{
	const ProviderEntry* provider = providerById(providerId);
	if (!provider) {
		setStatus(qtTrId("provider_missing"));
		return;
	}

	QString base = provider->baseUrl.trimmed();
	while (base.endsWith(QLatin1Char('/')))
		base.chop(1);
	if (base.endsWith(QStringLiteral("/chat/completions")))
		base.chop(QStringLiteral("/chat/completions").size());
	if (base.isEmpty()) {
		setStatus(qtTrId("provider_need_base_url"));
		return;
	}

	QString key = provider->apiKey;
	if (key.isEmpty())
		key = qEnvironmentVariable("DEEPSEEK_API_KEY");
	if (key.isEmpty())
		key = qEnvironmentVariable("OPENAI_API_KEY");
	if (key.isEmpty()) {
		setStatus(qtTrId("provider_need_key"));
		return;
	}

	if (!m_network)
		m_network = new QNetworkAccessManager(this);

	// 模型列表端点由 baseUrl 推导，兼容填了 /chat/completions 的旧配置。
	QNetworkRequest request(QUrl(base + QStringLiteral("/models")));
	request.setRawHeader("Authorization", QByteArray("Bearer ") + key.toUtf8());
	request.setRawHeader("Accept", "application/json");

	setStatus(qtTrId("provider_fetching_models"));
	setBusy(true);
	QNetworkReply* reply = m_network->get(request);
	connect(reply, &QNetworkReply::finished, this, [this, reply, providerId]() {
		reply->deleteLater();
		setBusy(false);
		if (reply->error() != QNetworkReply::NoError) {
			setStatus(qtTrId("provider_fetch_failed_fmt").arg(reply->errorString()));
			return;
		}

		const QJsonObject root = QJsonDocument::fromJson(reply->readAll()).object();
		QJsonArray data = root.value(QStringLiteral("data")).toArray();
		if (data.isEmpty())
			data = root.value(QStringLiteral("models")).toArray();

		ProviderEntry* target = nullptr;
		for (ProviderEntry& entry : m_providers) {
			if (entry.id == providerId) {
				target = &entry;
				break;
			}
		}
		if (!target) {
			setStatus(qtTrId("provider_deleted"));
			return;
		}
		if (data.isEmpty()) {
			setStatus(qtTrId("provider_no_models"));
			return;
		}

		int added = 0;
		for (const QJsonValue& value : data) {
			const QJsonObject object = value.toObject();
			QString id = object.value(QStringLiteral("id")).toString().trimmed();
			if (id.isEmpty())
				id = object.value(QStringLiteral("name")).toString().trimmed();
			if (id.isEmpty() || modelById(*target, id))
				continue;
			ModelEntry model;
			model.id = id;
			model.name = id;
			target->models.append(model);
			++added;
		}

		selectFirstAvailable();
		emit changed();
		save();
		setStatus(added > 0
			? qtTrId("ulincore_fetch_added_fmt").arg(data.size()).arg(added)
			: qtTrId("ulincore_fetch_no_new_fmt").arg(data.size()));
	});
}

bool UlinCoreSettings::writeFile(QString* error) const
{
	const QString path = settingsPath();
	QDir().mkpath(QFileInfo(path).absolutePath());

	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
		if (error)
			*error = qtTrId("ulincore_write_unavailable_fmt").arg(path);
		return false;
	}

	// 统一写 settings.json：providers、当前选中项与全局选项。
	QJsonArray providers;
	for (const ProviderEntry& provider : m_providers) {
		QJsonArray models;
		for (const ModelEntry& model : provider.models) {
			models.append(QJsonObject{
				{ QStringLiteral("id"), model.id },
				{ QStringLiteral("name"), model.name },
				{ QStringLiteral("maxOutputTokens"), model.maxTokens },
				{ QStringLiteral("temperature"), model.temperature }
			});
		}
		providers.append(QJsonObject{
			{ QStringLiteral("id"), provider.id },
			{ QStringLiteral("name"), provider.name },
			{ QStringLiteral("baseUrl"), provider.baseUrl },
			{ QStringLiteral("apiKey"), provider.apiKey },
			{ QStringLiteral("models"), models }
		});
	}

	const QJsonObject body{
		{ QStringLiteral("settingsVersion"), 2 },
		{ QStringLiteral("providers"), providers },
		{ QStringLiteral("selectedProvider"), m_selectedProvider },
		{ QStringLiteral("selectedModel"), m_selectedModel },
		{ QStringLiteral("systemPrompt"), m_systemPrompt },
		{ QStringLiteral("workspaceRoot"), m_workspaceRoot },
		{ QStringLiteral("toolThreads"), m_toolThreads },
		{ QStringLiteral("maxSteps"), m_maxSteps },
		{ QStringLiteral("maxToolFailures"), m_maxToolFailures },
		{ QStringLiteral("allowWrites"), m_allowWrites },
		{ QStringLiteral("allowFullAccess"), m_allowFullAccess },
		{ QStringLiteral("familiarityStrength"), m_familiarityStrength },
		{ QStringLiteral("intentReordering"), m_intentReordering }
	};
	file.write(QJsonDocument(body).toJson(QJsonDocument::Indented));

	if (!file.commit()) {
		if (error)
			*error = qtTrId("ulincore_write_failed_fmt").arg(path);
		return false;
	}
	return true;
}

void UlinCoreSettings::save()
{
	// 保存成功后发 saved 信号，主代理据此重建模型。
	QString error;
	if (!writeFile(&error)) {
		setStatus(error);
		return;
	}
	setStatus(qtTrId("provider_saved_next_round"));
	emit saved();
}

void UlinCoreSettings::reload()
{
	m_loaded = false;
	ensureLoaded();
	emit changed();
}

void UlinCoreSettings::resetToDefaults()
{
	m_providers.clear();

	// 默认配置：DeepSeek 两个模型、4 线程、步数不限制、默认禁写。
	ProviderEntry provider;
	provider.id = QStringLiteral("deepseek");
	provider.name = QStringLiteral("DeepSeek");
	provider.baseUrl = QStringLiteral("https://api.deepseek.com/v1");

	ModelEntry chat;
	chat.id = QStringLiteral("deepseek-chat");
	chat.name = QStringLiteral("DeepSeek Chat");
	chat.maxTokens = 0;
	chat.temperature = 0.2;
	provider.models.append(chat);

	ModelEntry reasoner;
	reasoner.id = QStringLiteral("deepseek-reasoner");
	reasoner.name = QStringLiteral("DeepSeek Reasoner");
	reasoner.maxTokens = 0;
	reasoner.temperature = 0.2;
	provider.models.append(reasoner);

	m_providers.append(provider);
	m_selectedProvider = provider.id;
	m_selectedModel = chat.id;
	m_systemPrompt = UlinCorePromptBuilder::defaultSystemPrompt();
	m_workspaceRoot = QStringLiteral("launch-root");
	m_toolThreads = 4;
	m_maxSteps = 0;
	m_maxToolFailures = 0;
	m_allowWrites = false;
	m_allowFullAccess = false;
	m_familiarityStrength = 1.0;
	m_intentReordering = true;
	m_loaded = true;
	save();
	emit changed();
}

void UlinCoreSettings::openDataDir()
{
	if (m_dataDir.isEmpty())
		m_dataDir = QCoreApplication::applicationDirPath() + QStringLiteral("/data/ulincore");
	QDir().mkpath(m_dataDir);
	QDesktopServices::openUrl(QUrl::fromLocalFile(m_dataDir));
}

void UlinCoreSettings::setSystemPrompt(const QString& value)
{
	if (m_systemPrompt == value)
		return;
	m_systemPrompt = value;
	emit changed();
}

void UlinCoreSettings::setWorkspaceRoot(const QString& value)
{
	const QString trimmed = value.trimmed();
	if (m_workspaceRoot == trimmed)
		return;
	m_workspaceRoot = trimmed;
	emit changed();
}

void UlinCoreSettings::setToolThreads(int value)
{
	const int clamped = qBound(1, value, 16);
	if (m_toolThreads == clamped)
		return;
	m_toolThreads = clamped;
	emit changed();
}

void UlinCoreSettings::setMaxSteps(int value)
{
	// 0 = 不限制；正数为 1..无上限的可选软上限。
	const int normalized = qMax(0, value);
	if (m_maxSteps == normalized)
		return;
	m_maxSteps = normalized;
	emit changed();
}

void UlinCoreSettings::setMaxToolFailures(int value)
{
	// 0 = 不限制；正数为单轮连续工具失败的上限。
	const int normalized = qMax(0, value);
	if (m_maxToolFailures == normalized)
		return;
	m_maxToolFailures = normalized;
	emit changed();
}

void UlinCoreSettings::setAllowWrites(bool value)
{
	if (m_allowWrites == value)
		return;
	m_allowWrites = value;
	emit changed();
}

void UlinCoreSettings::setAllowFullAccess(bool value)
{
	if (m_allowFullAccess == value)
		return;
	m_allowFullAccess = value;
	emit changed();
}

void UlinCoreSettings::setFamiliarityStrength(double value)
{
	if (!std::isfinite(value))
		return;
	const double clamped = qBound(0.0, value, 1.0);
	if (qFuzzyCompare(m_familiarityStrength + 1.0, clamped + 1.0))
		return;
	m_familiarityStrength = clamped;
	emit changed();
}

void UlinCoreSettings::setIntentReordering(bool value)
{
	if (m_intentReordering == value)
		return;
	m_intentReordering = value;
	emit changed();
}
} // namespace UlinCore
