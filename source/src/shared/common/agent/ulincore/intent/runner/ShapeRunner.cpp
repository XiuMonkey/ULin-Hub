#include "common/agent/ulincore/intent/runner/RunnerSet.h"

#include "common/agent/ulincore/core/Kernel.h"
#include "common/agent/ulincore/intent/resolve/Binding.h"
#include "common/agent/ulincore/intent/resolve/IntentPlanner.h"
#include "common/agent/ulincore/prompt/PromptBuilder.h"
#include "common/agent/ulincore/intent/runner/RunnerSupport.h"
#include "common/agent/ulincore/intent/runner/TurnInvoker.h"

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
	const ExecutorContext& context, UlinCoreCallScheduler::IntentResolver resolver,
	UlinCoreCallScheduler::VariableFiller filler,
	UlinCoreCallScheduler::Completion completion)
{
	m_scheduler.execute(intent, arguments, context, std::move(resolver), std::move(filler),
		std::move(completion));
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
	const IntentInvocation& invocation)
{
	QJsonObject params;
	QString bindError;
	if (!bindParameters(intent, invocation.args, &params, &bindError)) {
		emit m_kernel->errorOccurred(bindError);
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
			emit m_kernel->errorOccurred(error);
			return;
		}
		m_kernel->m_generationRunner->finishGeneratedTurn(invocation.rawText, content);
		return;
	}
	case ExecutionShape::PromptTurn: {
		QString text;
		QString error;
		if (plan.content == ContentPick::ExternalPromptAndSkill) {
			const QJsonValue methodValue = invocation.hasSkillOverride
				? QJsonValue(invocation.skillOverride) : intent.skill;
			const QString prompt = m_kernel->m_contentRunner.renderValue(invocation.promptOverride, params, &error);
			if (!error.isEmpty()) {
				emit m_kernel->errorOccurred(error);
				return;
			}
			const QString method = m_kernel->m_contentRunner.renderValue(methodValue, params, &error);
			if (prompt.trimmed().isEmpty() || method.trimmed().isEmpty() || !error.isEmpty()) {
				emit m_kernel->errorOccurred(error.isEmpty()
					? QStringLiteral("intent %1 needs external prompt and skill").arg(intent.name)
					: error);
				return;
			}
			text = prompt + QStringLiteral("\n\n[Skill]\n") + method;
		} else if (plan.content == ContentPick::PromptAndSkill) {
			const QJsonValue methodValue = invocation.hasSkillOverride
				? QJsonValue(invocation.skillOverride) : intent.skill;
			const QString prompt = m_kernel->m_contentRunner.renderValue(intent.prompt, params, &error);
			if (!error.isEmpty()) {
				emit m_kernel->errorOccurred(error);
				return;
			}
			const QString method = m_kernel->m_contentRunner.renderValue(methodValue, params, &error);
			if (!intent.hasPrompt() || isTemplateEmpty(methodValue) || prompt.trimmed().isEmpty()
				|| method.trimmed().isEmpty() || !error.isEmpty()) {
				emit m_kernel->errorOccurred(error.isEmpty()
					? QStringLiteral("intent %1 needs built-in prompt and skill").arg(intent.name)
					: error);
				return;
			}
			text = prompt + QStringLiteral("\n\n[Skill]\n") + method;
		} else {
			const QJsonValue promptValue = invocation.hasPromptOverride
				? QJsonValue(invocation.promptOverride) : intent.prompt;
			text = m_kernel->m_contentRunner.renderValue(promptValue, params, &error);
			if (text.trimmed().isEmpty() || !error.isEmpty()) {
				emit m_kernel->errorOccurred(error.isEmpty()
					? QStringLiteral("intent %1 has no prompt template").arg(intent.name)
					: error);
				return;
			}
		}
		m_kernel->m_turnInvoker->runPromptText(invocation.rawText, text);
		return;
	}
	case ExecutionShape::Native:
	case ExecutionShape::Chain:
		m_kernel->m_directRunner->run(intent, params, invocation.rawText);
		return;
	case ExecutionShape::Empty:
		m_kernel->m_turnInvoker->runEmpty(invocation.rawText);
		return;
	case ExecutionShape::None:
		emit m_kernel->errorOccurred(QStringLiteral("intent %1 has no executable form").arg(intent.name));
		return;
	}
}

} // namespace UlinCore
