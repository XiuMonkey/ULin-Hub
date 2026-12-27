#pragma once

#include "common/agent/ulincore/executor/NativeExecutor.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/IntentRunner.h"
#include "common/agent/ulincore/intent/IntentStore.h"
#include "common/agent/ulincore/intent/IntentFulfilmentRequest.h"
#include "common/agent/ulincore/model/Model.h"
#include "common/agent/ulincore/intent/runner/ContentRunner.h"
#include "common/agent/ulincore/core/Session.h"
#include "common/agent/ulincore/intuition/ContextInjector.h"
#include "common/agent/ulincore/intuition/SchemaIntuition.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>

class QEventLoop;
#include <memory>

class QThreadPool;

namespace UlinCore
{
class UlinCoreJournal;
class UlinCoreShapeRunner;
class UlinCoreDirectExecutionRunner;
class UlinCoreTurnFulfiller;
class UlinCoreFillRunner;
class UlinCoreFillerRunner;
class UlinCoreGenerationRunner;
struct ExecutionPlan;

// 自研内核：user → 二次解析 → Intent / Prompt → model / tool → … → final。
// 只负责编排与状态机；模型、工具、持久化都可替换。
class UlinCoreKernel : public QObject
{
	Q_OBJECT

public:
	struct Options
	{
		int maxSteps = 0;   // 0 = 不限制；正数为单轮最大步数
		int maxToolFailures = 0;   // 0 = 不限制；正数为单轮连续工具失败上限
		int maxIntentResultChars = 20000;
		int maxTextResultChars = 20000;
		int maxFileResultChars = 30000;
		int maxSearchResultChars = 12000;
		int maxErrorResultChars = 4000;
		int toolThreads = 4;
		QString systemPrompt;
		QString workflowSkill;
		QString workflowSkillCore;   // Chat 的轻量规则；完整 skill 留给 Authoring/Generation
	Intuition::SchemaIntuitionConfig schemaIntuition;   // 默认加权元数据暴露档；完整/交错仅测试工程可切
		ExecutorContext intentContext;
	};

	explicit UlinCoreKernel(QObject* parent = nullptr);
	~UlinCoreKernel() override;

	void setModel(std::shared_ptr<UlinCoreModel> model);
	std::shared_ptr<UlinCoreModel> model() const { return m_model; }

	UlinCoreSession* session() const { return m_session; }
	Intuition::UlinCoreContextInjector& contextInjector() { return m_contextInjector; }
	const Intuition::UlinCoreContextInjector& contextInjector() const { return m_contextInjector; }
	Intuition::UlinCoreSchemaIntuition& schemaIntuition() { return m_schemaIntuition; }
	const Intuition::UlinCoreSchemaIntuition& schemaIntuition() const { return m_schemaIntuition; }
	UlinCoreNativeRegistry& executors() { return m_executors; }
	UlinCoreIntentStore& intents() { return m_intents; }

	// data/ulincore/intents.json；加载后自动把有履行链的 Intent 注册成 Tool。
	void setIntentsPath(const QString& filePath);
	// 独立的 schema 直觉标记文件，例如 data/ulincore/schema-intuition.json。
	void setSchemaIntuitionPath(const QString& filePath);

	void setOptions(const Options& options);

	// ask 的一次性模型问答；只在 Kernel 所在线程调用。
	QString askModel(const QString& systemPrompt, const QString& prompt, QString* error);

	// 当前会话对模型隐藏的 Intent：仍可直接履行，但不进工具清单/目录。
	void setHiddenIntents(const QSet<QString>& names) { m_hiddenIntents = names; }
	const QSet<QString>& hiddenIntents() const { return m_hiddenIntents; }
	Options options() const { return m_options; }

	void setJournalPath(const QString& filePath);
	UlinCoreJournal* journal() const { return m_journal.get(); }

	bool running() const;

public slots:
	void run(const QString& userText);
	void cancel();

signals:
	void turnStarted(const QString& turnId);
	void assistantDelta(const QString& turnId, const QString& text, const QString& thinking);
	void assistantMessage(const UlinCore::Message& message);
	void intentFulfilmentStarted(const QString& turnId, const QString& callId, const QString& name, const QJsonObject& arguments);
	void intentFulfilmentFinished(const QString& turnId, const QString& callId, const QString& name, const UlinCore::IntentResult& result);
	void turnFinished(const UlinCore::TurnResult& result);
	void errorOccurred(const QString& message);
	void usageChanged(const UlinCore::Usage& usage);

private:
	friend class UlinCoreModelRunner;
	friend class UlinCoreGenerationRunner;
	friend class UlinCoreDefinitionRunner;
	friend class UlinCoreShapeRunner;
	friend class UlinCoreDirectExecutionRunner;
	friend class UlinCoreTurnFulfiller;
	friend class UlinCoreFillRunner;
	friend class UlinCoreFillerRunner;

	void journal(const QString& type, const QJsonObject& payload);

	// Intent 入口
	// persist=true 写入内存并落盘；persist=false 只校验定义，不进入 IntentStore。
	[[nodiscard]] bool addIntent(const Intent& intent, bool persist, QString* error);
	void installBuiltinIntents();
	QJsonArray executableIntentSchemas(bool allowRefs = false, bool includeIntentBridge = false) const;

	std::shared_ptr<UlinCoreModel> m_model;
	UlinCoreSession* m_session = nullptr;
	Intuition::UlinCoreContextInjector m_contextInjector;
	Intuition::UlinCoreSchemaIntuition m_schemaIntuition;
	UlinCoreNativeRegistry m_executors;
	UlinCoreContentRunner m_contentRunner;
	UlinCoreIntentStore m_intents;
	QSet<QString> m_hiddenIntents;
	Options m_options;
	std::unique_ptr<UlinCoreJournal> m_journal;
	std::unique_ptr<UlinCoreShapeRunner> m_shapeRunner;
	std::unique_ptr<UlinCoreDirectExecutionRunner> m_directRunner;
	std::unique_ptr<UlinCoreTurnFulfiller> m_turnFulfiller;
	std::unique_ptr<UlinCoreFillRunner> m_fillRunner;
	std::unique_ptr<UlinCoreFillerRunner> m_fillerRunner;
	std::unique_ptr<UlinCoreGenerationRunner> m_generationRunner;
};
} // namespace UlinCore
