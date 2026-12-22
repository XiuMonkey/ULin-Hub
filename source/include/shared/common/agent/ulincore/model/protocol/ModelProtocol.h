#pragma once

#include "common/agent/ulincore/types/Types.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QString>

namespace UlinCore::Protocol
{
// ULin 自有模型边界的保留参数。它只存在于“发给模型/从模型返回”的线上格式，
// Kernel 内部仍然使用 IntentCall.metadata，不把协议字段泄漏到 Intent/Executor。
inline constexpr char kMetadataKey[] = "__ulincore_meta";

// 模型 function name 只允许 [A-Za-z0-9_-]；Intent 名允许点号。
QString wireName(const QString& intentName);
QString intentNameFromWire(const QString& wireName);

// 为未自带 __ulincore_meta 的普通工具注入可选的 stepId 和元数据。
QJsonArray encodeToolSchemas(const QJsonArray& tools, bool fullMetadata = true);

// 填充只给调查工具附加身份字段，null 另外接收当前变量的值。
QJsonArray fillerToolSchemas(const QJsonArray& tools, const QJsonObject& target);
QString fillValueType(const QJsonObject& target);

QJsonObject encodeToolArguments(const IntentCall& call);

// 用注入协议字段前的工具声明识别同名业务参数。
bool decodeToolArguments(IntentCall& call, const QJsonArray& tools, QString* error);

QJsonObject metadataSchema(bool full = true, bool allowConstraints = true);

// 生成阶段的公共说明和工具上的简短提醒均从完整元数据 Schema 生成。
QString generationMetadataRules();
} // namespace UlinCore::Protocol
