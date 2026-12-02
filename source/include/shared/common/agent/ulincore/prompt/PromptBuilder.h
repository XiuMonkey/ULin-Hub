#pragma once

#include "common/agent/ulincore/prompt/PromptContract.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace UlinCore
{
struct PromptContext
{
	PromptContract::Phase phase = PromptContract::Phase::Chat;
	QString baseSystemPrompt;
	QString generationMode;
	QJsonObject rules;
	QString intentCatalog;
	QString workflowSkill;
};

class UlinCorePromptBuilder
{
public:
	static QString buildSystemPrompt(const PromptContext& context);
	static QString buildRuleFragments(const QJsonObject& rules);
	static QString buildRepairHint(const QString& validationError);
	static QString buildFillPrompt(const QJsonObject& target, const QJsonObject& evidence);
	static QString defaultSystemPrompt();
};
} // namespace UlinCore
