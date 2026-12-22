#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnFulfiller.h"
#include "common/agent/ulincore/intent/runner/FillerRunner.h"

#include <QEventLoop>
#include <QMetaObject>
#include <QPointer>
#include <QThread>
#include <QTimer>
#include <QUuid>

namespace UlinCore
{
using namespace RunnerSupport;
void UlinCoreShapeRunner::execute(const Intent& intent, const QJsonObject& arguments,
	const ExecutorContext& context, FulfilmentSource source, UlinCoreFulfilmentScheduler::Completion completion)
{
	// 同一棵链始终解析同一份定义，避免异步执行期间读到替换后的依赖。
	auto resolver = [store = m_kernel->m_intents](const QString& name) { return store.find(name); };
	UlinCoreFulfilmentScheduler::VariableFiller filler;
	if (source != FulfilmentSource::Filler && intent.hasChain()) {
		const int generation = m_kernel->m_turnFulfiller->m_generation;
		filler = [runner = m_kernel->m_fillerRunner.get(), generation](const QJsonObject& request,
			const QJsonObject& evidence, QJsonValue* value, QString* error) {
			return runner->fill(generation, request, evidence, value, error);
		};
	}
	m_scheduler.execute(intent, arguments, context, std::move(resolver), std::move(filler),
		std::move(completion));
}

void UlinCoreShapeRunner::executeTool(const ExecutionPlan& plan, const Intent& intent,
	const QJsonObject& arguments, FulfilmentSource source, UlinCoreFulfilmentScheduler::Completion completion)
{
	if (plan.shape == ExecutionShape::Empty) {
		completion(IntentResult::success(QString()));
		return;
	}
	QJsonObject params;
	QString error;
	if (!bindParameters(intent, arguments, &params, &error)) {
		completion(IntentResult::failure(error));
		return;
	}
	if (plan.shape == ExecutionShape::Content) {
		QString content;
		if (!m_kernel->m_contentRunner.renderContent(intent, params, plan.content == ContentPick::Skill,
				plan.content == ContentPick::PromptAndSkill, &content, &error)) {
			completion(IntentResult::failure(error));
			return;
		}
		completion(IntentResult::success(content));
		return;
	}
	if (plan.shape != ExecutionShape::Native && plan.shape != ExecutionShape::Chain) {
		completion(IntentResult::failure(QStringLiteral("tool call cannot start a prompt turn")));
		return;
	}

	ExecutorContext context = m_kernel->m_options.intentContext;
	context.kernel = m_kernel;
	if (source == FulfilmentSource::Filler) {
		context.allowWrites = false;
		context.kernel = nullptr;
	}
	QPointer<UlinCoreKernel> self(m_kernel);
	execute(intent, params, context, source, [self, completion = std::move(completion)](const IntentResult& result) {
		if (self)
			QMetaObject::invokeMethod(self.data(), [completion, result] { completion(result); }, Qt::QueuedConnection);
	});
}

void UlinCoreShapeRunner::setThreadCount(int threads)
{
	m_scheduler.setThreadCount(threads);
}

void UlinCoreShapeRunner::clear()
{
	m_scheduler.clear();
}

void UlinCoreShapeRunner::run(const ExecutionPlan& plan, const Intent& intent,
	const IntentFulfilmentRequest& fulfilment)
{
	QJsonObject params;
	QString bindError;
	if (!bindParameters(intent, fulfilment.args, &params, &bindError)) {
		m_kernel->m_turnFulfiller->fail(bindError);
		return;
	}

	switch (plan.shape) {
	case ExecutionShape::Content: {
		QString content;
		QString error;
		if (!m_kernel->m_contentRunner.renderContent(intent, params,
				plan.content == ContentPick::Skill,
				plan.content == ContentPick::PromptAndSkill,
				&content, &error)) {
			m_kernel->m_turnFulfiller->fail(error);
			return;
		}
		m_kernel->m_turnFulfiller->respond(fulfilment.rawText, content);
		return;
	}
	case ExecutionShape::PromptTurn: {
		QString text;
		QString error;
		if (plan.content == ContentPick::ExternalPromptAndSkill) {
			const QJsonValue methodValue = fulfilment.hasSkillOverride
				? QJsonValue(fulfilment.skillOverride) : intent.skill;
			const QString prompt = m_kernel->m_contentRunner.renderValue(fulfilment.promptOverride, params, &error);
			if (!error.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(error);
				return;
			}
			const QString method = m_kernel->m_contentRunner.renderValue(methodValue, params, &error);
			if (prompt.trimmed().isEmpty() || method.trimmed().isEmpty() || !error.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(error.isEmpty()
					? QStringLiteral("intent %1 needs external prompt and skill").arg(intent.name)
					: error);
				return;
			}
			text = prompt + QStringLiteral("\n\n[Skill]\n") + method;
		} else if (plan.content == ContentPick::PromptAndSkill) {
			const QJsonValue methodValue = fulfilment.hasSkillOverride
				? QJsonValue(fulfilment.skillOverride) : intent.skill;
			const QString prompt = m_kernel->m_contentRunner.renderValue(intent.prompt, params, &error);
			if (!error.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(error);
				return;
			}
			const QString method = m_kernel->m_contentRunner.renderValue(methodValue, params, &error);
			if (!intent.hasPrompt() || isTemplateEmpty(methodValue) || prompt.trimmed().isEmpty()
				|| method.trimmed().isEmpty() || !error.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(error.isEmpty()
					? QStringLiteral("intent %1 needs built-in prompt and skill").arg(intent.name)
					: error);
				return;
			}
			text = prompt + QStringLiteral("\n\n[Skill]\n") + method;
		} else {
			const QJsonValue promptValue = fulfilment.hasPromptOverride
				? QJsonValue(fulfilment.promptOverride) : intent.prompt;
			text = m_kernel->m_contentRunner.renderValue(promptValue, params, &error);
			if (text.trimmed().isEmpty() || !error.isEmpty()) {
				m_kernel->m_turnFulfiller->fail(error.isEmpty()
					? QStringLiteral("intent %1 has no prompt template").arg(intent.name)
					: error);
				return;
			}
		}
		m_kernel->m_turnFulfiller->runPromptText(text);
		return;
	}
	case ExecutionShape::Native:
	case ExecutionShape::Chain:
		m_kernel->m_directRunner->run(intent, params, fulfilment.rawText);
		return;
	case ExecutionShape::Empty:
		m_kernel->m_turnFulfiller->runEmpty(fulfilment.rawText);
		return;
	case ExecutionShape::None:
		m_kernel->m_turnFulfiller->fail(QStringLiteral("intent %1 has no executable form").arg(intent.name));
		return;
	}
}

} // namespace UlinCore
