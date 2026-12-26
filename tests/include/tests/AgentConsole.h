#pragma once

#include <QStringList>

// 通用 ULinCore Agent 控制台：真实模型会话 + 文本/工具调用输出；参数为 --chat 后的参数。
int runAgentConsole(const QStringList& arguments);
