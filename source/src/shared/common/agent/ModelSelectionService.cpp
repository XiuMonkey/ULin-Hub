#include "common/agent/ModelSelectionService.h"

#include "network/SessionCommands.h"
#include <QDebug>
#include <QCoreApplication>
#include <memory>

// 本文件只放需要联网的部分：解析与派生查询都 inline 在头文件里，便于脱网做单元测试。
// 模型信息的事实来源全在服务端 —— 目录来自 session/modelCatalog；用户新增/覆盖的条目写进
// settings（llm-deepseek 整节即 profile，llm-pi-ai 是 providers.<路由>，都用 `models` 数组承载）；
// llm/listConfigurableProviders 告知每条路由的 settings 命名空间，所以客户端不硬编码提供方映射。

namespace
{
	// dsh 0.1.5：旧的 session.models / llm.models 已并入 session/modelCatalog；
	// 无参端点（catalog / providers / describe）args 为空。
	const char* const kModelsMethod = "session/modelCatalog";
	const char* const kSelectModelMethod = "session/selectModel";
	const char* const kLlmProvidersMethod = "llm/listConfigurableProviders";
	const char* const kLlmDiscoverModelsMethod = "llm/discoverModels";
	const char* const kSettingsDescribeMethod = "settings/describe";
	const char* const kSettingsMutateMethod = "settings/mutate";
	const char* const kCredentialsDescribeMethod = "credentials/describe";
	const char* const kCredentialsSetMethod = "credentials/set";

	QJsonObject setOp(const QStringList& path, const QJsonValue& value)   // settings/mutate 的一个 set 操作
	{
		QJsonObject op;
		op.insert(QStringLiteral("op"), QStringLiteral("set"));
		op.insert(QStringLiteral("path"), QJsonArray::fromStringList(path));
		op.insert(QStringLiteral("value"), value);
		return op;
	}
}

namespace ModelSelectionService
{
	void fetch(DshApiClient* api, const QString& sessionId, const std::function<void(const SessionModelDirectory& directory)>& onLoaded, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || sessionId.isEmpty())
			return;

		Q_UNUSED(sessionId);  // 目录是全局的、不再发 sessionId；会话级的"当前选择"在 session/list 行的投影里
		api->callMethod(QLatin1String(kModelsMethod), SessionCommands::emptyArgs(),
			[onLoaded](const QJsonObject& value) {
				if (onLoaded)
					onLoaded(parseDirectory(value));
			},
			[onError](const DshApiClient::RpcError& error) {
				if (onError)
					onError(error);
			});
	}

	void select(DshApiClient* api, const QString& sessionId, const ModelSelection& selection, const std::function<void(const ModelSelection& selected)>& onSelected, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || sessionId.isEmpty() || !selection.isValid())
			return;

		api->callMethod(QLatin1String(kSelectModelMethod), SessionCommands::sessionSelectModel(sessionId, selection.provider, selection.model, selection.reasoningEffort),
			[selection, onSelected](const QJsonObject& value) {
				if (!onSelected)
					return;
				ModelSelection selected = parseSelection(value.value(QStringLiteral("selected")).toObject());  // 以服务端回显为准；缺失字段回退到请求值
				if (selected.provider.isEmpty())
					selected.provider = selection.provider;
				if (selected.model.isEmpty())
					selected.model = selection.model;
				onSelected(selected);
			},
			[onError](const DshApiClient::RpcError& error) {
				if (onError)
					onError(error);
			});
	}

	// 依次发三个 RPC，只有目录失败算整体失败：providers 失败 => 目录仍可显示但"新增模型"拿不到写回地址，
	// settings/describe 失败 => 条目看不到容量/来源且写回被禁（面板据此提示）。三者返回顺序不定，故累积结果、
	// 等三个都有着落且目录到手后只回调一次，免得界面为半份数据重建多次。
	void fetchView(DshApiClient* api, const std::function<void(const ServerModelView& view)>& onLoaded, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api)
			return;

		struct Accumulator
		{
			ServerModelView view;
			int pending = 3; // 还有几个 RPC 没回来
			bool catalogDone = false;
			bool catalogFailed = false;
			DshApiClient::RpcError catalogError;
			bool delivered = false;

			// 一个 RPC 有了着落；三个都有着落之后回调一次。
			// 注意：目录失败也必须交付（走 onError），否则调用方的 busy 永远收不起来 ——
			// 之前把 catalogDone 当硬门槛，目录一失败就既不成功也不报错，页面就永久停在「正在读取」。
			void settle(const std::function<void(const ServerModelView&)>& onLoaded,
				const std::function<void(const DshApiClient::RpcError&)>& onError)
			{
				--pending;
				qInfo().noquote() << "[ModelSelection] settle pending=" << pending
					<< "catalogDone=" << catalogDone << "catalogFailed=" << catalogFailed
					<< "delivered=" << delivered;
				if (delivered || pending > 0)
					return;
				delivered = true;
				if (catalogFailed) {
					if (onError)
						onError(catalogError);
					return;
				}
				if (onLoaded)
					onLoaded(view);
			}
		};

		auto shared = std::make_shared<Accumulator>();
		auto settle = [shared, onLoaded, onError]() { shared->settle(onLoaded, onError); };  // 三个回调都收敛到这一份：省掉每处重复写条件与空函数

		api->callMethod(QLatin1String(kModelsMethod), SessionCommands::emptyArgs(),
			[shared, settle](const QJsonObject& value) {
				shared->view.groups = parseCatalogGroups(value);
				shared->view.failures = parseFailures(value.value(QStringLiteral("failures")).toArray());
				shared->catalogDone = true;
				settle();
			},
			[shared, settle](const DshApiClient::RpcError& error) {
				shared->catalogFailed = true;   // 目录是整体成败的判据，交给 settle 在三条都到齐后统一报错
				shared->catalogError = error;
				settle();
			});

		api->callMethodValue(QLatin1String(kLlmProvidersMethod), SessionCommands::emptyArgs(),  // 0.1.5：llm/models 已并入 catalog，提供方路由走这里；回包是裸数组 [{ provider, displayName, settingsNs, settingsPath, … }] ⇒ callMethodValue
			[shared, settle](const QJsonValue& value) {
				shared->view.providers = parseProviders(value.toArray());
				settle();
			},
			[settle](const DshApiClient::RpcError& error) {
				settle();
				qWarning().noquote() << QStringLiteral("[ModelSelection] llm/listConfigurableProviders failed:")
					<< error.code << error.message;
			});

		api->callMethod(QLatin1String(kSettingsDescribeMethod), SessionCommands::emptyArgs(),
			[shared, settle](const QJsonObject& value) {
				bool writable = false;
				shared->view.namespaces = parseNamespaces(value, &writable);
				shared->view.settingsWritable = writable;
				settle();
			},
			[settle](const DshApiClient::RpcError& error) {
				settle();
				qWarning().noquote() << QStringLiteral("[ModelSelection] settings/describe failed:")
					<< error.code << error.message;
			});
	}

	// 只读、服务端不落任何东西，回包是候选清单；结果端点是**裸数组**（[{ id, name?, contextWindow?, maxTokens? }]），
	// 用 callMethod 会因 result.value 不是对象而拿到空对象
	void discoverModels(DshApiClient* api, const QString& settingsNs, const QJsonObject& request, const std::function<void(const QVector<DiscoveredModel>& models)>& onLoaded, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || settingsNs.isEmpty()) {
			if (onError) {
				DshApiClient::RpcError error;
				error.code = QStringLiteral("invalid-request");
				error.message = qtTrId("model_discovery_missing_namespace");
				onError(error);
			}
			return;
		}

		api->callMethodValue(QLatin1String(kLlmDiscoverModelsMethod), SessionCommands::llmDiscoverModels(settingsNs, request),
			[onLoaded](const QJsonValue& value) {
				if (onLoaded)
					onLoaded(parseDiscoveredModels(value));
			},
			[api, request, onLoaded, onError](const DshApiClient::RpcError& discoveryError) {
				api->callMethod(QLatin1String(kModelsMethod), SessionCommands::emptyArgs(),  // 有些插件只公布静态目录、没注册远程发现能力：退回目录，免得非改服务端不可
					[request, onLoaded](const QJsonObject& value) {
						const QString provider = request.value(QStringLiteral("provider")).toString();
						QVector<DiscoveredModel> models;
						for (const ModelProviderGroup& group : parseCatalogGroups(value)) {
							if (!provider.isEmpty() && group.id != provider)
								continue;
							for (const ModelOption& option : group.models) {
								DiscoveredModel model;
								model.id = option.id;
								model.name = option.name;
								models.append(model);
							}
						}
						if (onLoaded)
							onLoaded(models);
					},
					[onError, discoveryError](const DshApiClient::RpcError&) {
						if (onError)
							onError(discoveryError);
					});
			});
	}

	// settings/mutate 的公共收尾：回包本身就是该命名空间的新视图，缺失时用请求前的视图兜底
	void reportNamespaceUpdate(const QJsonObject& value, const SettingsNamespace& fallback, const std::function<void(const SettingsNamespace& updated)>& onUpdated)
	{
		if (!onUpdated)
			return;

		SettingsNamespace updated = fallback;
		if (value.contains(QStringLiteral("ns"))) {
			const QVector<SettingsNamespace> parsed = parseNamespaces(QJsonObject{ { QStringLiteral("namespaces"), QJsonArray{ value } } });
			if (!parsed.isEmpty())
				updated = parsed.first();
		}
		onUpdated(updated);
	}

	void mutateSettings(DshApiClient* api, const QString& ns, const QJsonArray& ops, const SettingsNamespace& fallbackView, const std::function<void(const SettingsNamespace& updated)>& onUpdated, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		api->callMethod(QLatin1String(kSettingsMutateMethod), SessionCommands::settingsMutate(ns, ops),
			[fallbackView, onUpdated](const QJsonObject& value) {
				reportNamespaceUpdate(value, fallbackView, onUpdated);
			},
			[onError](const DshApiClient::RpcError& error) {
				if (onError)
					onError(error);
			});
	}

	void addModel(DshApiClient* api, const ConfigurableProvider& provider, const SettingsNamespace& namespaceView, const AddModelRequest& request, const std::function<void(const SettingsNamespace& updated)>& onAdded, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || !request.isValid() || provider.settingsNs.isEmpty()) {
			if (onError) {
				DshApiClient::RpcError error;
				error.code = QStringLiteral("invalid-request");
				error.message = qtTrId("model_missing_provider_or_id");
				onError(error);
			}
			return;
		}

		const bool piAi = provider.settingsNs.contains(QStringLiteral("pi-ai"));  // 命名空间名就是适配器族的标识：reasoningEfforts 只属于 pi-ai，inputModalities 只属于 deepseek

		const QJsonArray existing = modelsForWrite(namespaceView, provider.settingsPath);  // 基准取用户层已有数组，避免把 settings 解析出来的默认值固化进用户配置
		const QJsonObject entry = buildModelEntry(request, piAi);
		const QJsonArray merged = upsertModelEntry(existing, entry);  // `models` 是数组、写入即整体替换，必须把"整份列表 + 新条目"一起写回
		QJsonArray ops;

		if (!request.apiKeyRef.isEmpty() && request.recordApiKeyEnv) {  // 表单填了 key 且 profile 原本没点名引用 ⇒ 一并记下：少了这步整条路由不会去读那把 key（profile 无 apiKeyEnv 时退回环境发现或报缺凭据）
			QStringList path = provider.settingsPath;
			path.append(QStringLiteral("apiKeyEnv"));
			ops.append(setOp(path, request.apiKeyRef));
		}
		ops.append(setOp(modelsPath(provider), merged));

		mutateSettings(api, provider.settingsNs, ops, namespaceView, onAdded, onError);
	}

	// 路由名转成环境变量形式的凭据引用：非字母数字一律换成下划线，末尾加 _API_KEY。
	QString providerKeyRef(const QString& route)
	{
		QString ref;
		ref.reserve(route.size() + 8);
		for (const QChar ch : route) {
			if (ch.isLetterOrNumber())
				ref.append(ch.toUpper());
			else
				ref.append(QLatin1Char('_'));
		}
		ref.append(QStringLiteral("_API_KEY"));
		return ref;
	}

	void createCustomProvider(DshApiClient* api, const SettingsNamespace& namespaceView, const CustomProviderRequest& request, const std::function<void(const SettingsNamespace& updated)>& onCreated, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || !request.isValid()) {
			if (onError) {
				DshApiClient::RpcError error;
				error.code = QStringLiteral("invalid-request");
				error.message = qtTrId("provider_incomplete");
				onError(error);
			}
			return;
		}
		QJsonObject model;
		model.insert(QStringLiteral("id"), request.modelId);
		if (!request.modelName.trimmed().isEmpty())
			model.insert(QStringLiteral("name"), request.modelName.trimmed());
		QJsonObject profile;
		if (!request.displayName.trimmed().isEmpty())
			profile.insert(QStringLiteral("displayName"), request.displayName.trimmed());
		if (!request.apiKeyRef.isEmpty())
			profile.insert(QStringLiteral("apiKeyEnv"), request.apiKeyRef);
		profile.insert(QStringLiteral("api"), request.api);
		profile.insert(QStringLiteral("baseURL"), request.baseURL.trimmed());
		profile.insert(QStringLiteral("models"), QJsonArray{ model });

		QJsonArray ops;
		QJsonObject op;
		op.insert(QStringLiteral("op"), QStringLiteral("set"));
		op.insert(QStringLiteral("path"), QJsonArray{ QStringLiteral("providers"), request.route });
		op.insert(QStringLiteral("value"), profile);
		ops.append(op);
		mutateSettings(api, QStringLiteral("llm-pi-ai"), ops, namespaceView, onCreated, onError);
	}

	// 删除模型：把"去掉该条目后的整份数组"写回去（数组写入即整体替换）。
	void removeModel(DshApiClient* api, const ConfigurableProvider& provider, const SettingsNamespace& namespaceView, const QString& modelId, const std::function<void(const SettingsNamespace& updated)>& onRemoved, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || modelId.isEmpty() || provider.settingsNs.isEmpty()) {
			if (onError) {
				DshApiClient::RpcError error;
				error.code = QStringLiteral("invalid-request");
				error.message = qtTrId("model_missing_provider_or_id");
				onError(error);
			}
			return;
		}

		const QJsonArray existing = modelsForWrite(namespaceView, provider.settingsPath);
		const QJsonArray remaining = removeModelEntry(existing, modelId);

		if (remaining.size() == existing.size()) {  // 目标本来就不在这份列表里：没什么可写，直接把当前视图回报给调用方
			if (onRemoved)
				onRemoved(namespaceView);
			return;
		}

		QJsonArray ops;
		ops.append(setOp(modelsPath(provider), remaining));
		mutateSettings(api, provider.settingsNs, ops, namespaceView, onRemoved, onError);
	}

	void describeCredential(DshApiClient* api, const QString& ref, const std::function<void(const CredentialStatus& status)>& onDescribed, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || ref.isEmpty())
			return;

		api->callMethod(QLatin1String(kCredentialsDescribeMethod), SessionCommands::credentialsDescribe(QJsonArray{ ref }),
			[ref, onDescribed](const QJsonObject& value) {
				if (onDescribed)
					onDescribed(parseCredential(ref, value));
			},
			[onError](const DshApiClient::RpcError& error) {
				if (onError)
					onError(error);
			});
	}

	void saveCredential(DshApiClient* api, const QString& ref, const QString& value, const std::function<void()>& onSaved, const std::function<void(const DshApiClient::RpcError& error)>& onError)
	{
		if (!api || ref.isEmpty() || value.isEmpty()) {
			if (onError) {
				DshApiClient::RpcError error;
				error.code = QStringLiteral("invalid-request");
				error.message = qtTrId("model_credential_missing");
				onError(error);
			}
			return;
		}

		api->callMethod(QLatin1String(kCredentialsSetMethod), SessionCommands::credentialsSet(ref, value),  // 只发不收：值不回显，回调里也不留任何副本（0.1.5 起 credentials/set 的结果是 void）
			[onSaved](const QJsonObject&) {
				if (onSaved)
					onSaved();
			},
			[onError](const DshApiClient::RpcError& error) {
				if (onError)
					onError(error);
			});
	}
}
