#include "common/agent/ulincore/intent/runner/ContentRunner.h"

#include "common/agent/ulincore/intent/resolve/Binding.h"

namespace UlinCore
{
QString UlinCoreContentRunner::renderValue(const QJsonValue& value, const QJsonObject& inputs,
	QString* error) const
{
	UlinCoreScope scope;
	scope.inputs = inputs;
	return renderTemplate(value, scope, error);
}

bool UlinCoreContentRunner::renderContent(const Intent& intent, const QJsonObject& params,
	bool asSkill, bool withSkill, QString* content, QString* error) const
{
	QString renderError;
	auto render = [&](const QJsonValue& value) {
		return renderValue(value, params, &renderError);
	};

	if (asSkill) {
		if (!intent.hasSkill()) {
			*error = QStringLiteral("intent %1 has no skill").arg(intent.name);
			return false;
		}
		const QString skill = render(intent.skill);
		if (!renderError.isEmpty() || skill.trimmed().isEmpty()) {
			*error = renderError.isEmpty() ? QStringLiteral("intent %1 has no skill").arg(intent.name) : renderError;
			return false;
		}
		*content = skill;
		return true;
	}

	if (!intent.hasPrompt()) {
		*error = QStringLiteral("intent %1 has no prompt").arg(intent.name);
		return false;
	}
	QString text = render(intent.prompt);
	if (!renderError.isEmpty() || text.trimmed().isEmpty()) {
		*error = renderError.isEmpty() ? QStringLiteral("intent %1 has no prompt").arg(intent.name) : renderError;
		return false;
	}

	if (withSkill) {
		if (!intent.hasSkill()) {
			*error = QStringLiteral("intent %1 has no skill").arg(intent.name);
			return false;
		}
		const QString skill = render(intent.skill);
		if (!renderError.isEmpty() || skill.trimmed().isEmpty()) {
			*error = renderError.isEmpty() ? QStringLiteral("intent %1 has no skill").arg(intent.name) : renderError;
			return false;
		}
		text += QStringLiteral("\n\n[Skill]\n") + skill;
	}

	*content = text;
	return true;
}
} // namespace UlinCore
