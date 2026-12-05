#include "common/agent/ulincore/executor/BuiltinIntents.h"

namespace UlinCore
{
namespace
{
IntentParameter param(const QString& name, const QString& type, const QJsonValue& defaultValue = QJsonValue(QJsonValue::Undefined))
{
	IntentParameter parameter;
	parameter.name = name;
	parameter.type = type;
	parameter.defaultValue = defaultValue;
	return parameter;
}
}

// 内置命令的 Intent 定义：schema 在这里，执行体由 builtin.* 执行器提供。
QList<Intent> builtinIntents()
{
	Intent read;
	read.name = QStringLiteral("read_file");
	read.description = QStringLiteral("Read a UTF-8 text file inside the workspace.");
	read.executor = QStringLiteral("builtin.read_file");
	read.parameters = { param("path", "string"), param("maxBytes", "number", 65536) };

	Intent list;
	list.name = QStringLiteral("list_dir");
	list.description = QStringLiteral("List entries in a workspace directory.");
	list.executor = QStringLiteral("builtin.list_dir");
	list.parameters = { param("path", "string", "."), param("maxEntries", "number", 2000) };

	Intent write;
	write.name = QStringLiteral("write_file");
	write.description = QStringLiteral("Write a UTF-8 text file inside the workspace.");
	write.executor = QStringLiteral("builtin.write_file");
	write.parameters = { param("path", "string"), param("content", "string") };

	Intent search;
	search.name = QStringLiteral("search_text");
	search.description = QStringLiteral("Search text files under a workspace directory.");
	search.executor = QStringLiteral("builtin.search_text");
	search.parameters = { param("path", "string", "."), param("query", "string"), param("caseSensitive", "boolean", false), param("maxResults", "number", 50) };

	Intent nullIntent;
	nullIntent.name = QStringLiteral("null");
	nullIntent.description = QStringLiteral("Empty Intent used only for defConst/defVar metadata.");

	Intent output;
	output.name = QStringLiteral("output");
	output.description = QStringLiteral("Render final text from strings, scalars, and resolved pool values.");
	output.executor = QStringLiteral("builtin.output");
	output.parameters = { param("template", "array") };

	Intent terminal;
	terminal.name = QStringLiteral("terminal");
	terminal.description = QStringLiteral("Run a shell command inside the workspace (requires full access).");
	terminal.executor = QStringLiteral("builtin.terminal");
	terminal.parameters = {
		param("command", "string"),
		param("cwd", "string", "."),
		param("timeoutMs", "number", 30000),
		param("maxOutputBytes", "number", 262144)
	};

	// 直接把 JS 能力暴露成工具，让模型在工作回合里知道可以运行隔离脚本。
	// 可复用的固定脚本仍应定义成 Native Intent（executor=builtin.js）。
	Intent js;
	js.name = QStringLiteral("js");
	js.description = QStringLiteral("Run an isolated JavaScript expression or IIFE. Reads args/context; requires full access.");
	js.executor = QStringLiteral("builtin.js");
	js.parameters = {
		param("script", "string"),
		param("args", "object", QJsonObject{}),
		param("timeoutMs", "number", 5000)
	};

	return { read, list, write, search, nullIntent, output, terminal, js };
}
} // namespace UlinCore
