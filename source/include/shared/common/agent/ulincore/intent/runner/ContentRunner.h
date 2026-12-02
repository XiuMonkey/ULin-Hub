#pragma once

#include "common/agent/ulincore/intent/Intent.h"

#include <QJsonObject>
#include <QJsonValue>
#include <QString>

namespace UlinCore
{
// 只负责把 prompt / skill / 模板渲染成文本；不执行、不起模型。
class UlinCoreContentRunner
{
public:
	QString renderValue(const QJsonValue& value, const QJsonObject& inputs,
		QString* error = nullptr) const;

	bool renderContent(const Intent& intent, const QJsonObject& params,
		bool asSkill, bool withSkill, QString* content, QString* error) const;
};
} // namespace UlinCore
