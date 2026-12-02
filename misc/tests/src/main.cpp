// ------------------------------------------------------------------
// main.cpp
// ------------------------------------------------------------------
// 单元测试程序入口。
//
// 用法：
//   "ULin Hub.Tests"                      跑全部用例，全部通过返回 0
//   "ULin Hub.Tests" TestSessionCatalog    只跑一个测试类，其余参数透传给 QTest
//   "ULin Hub.Tests" --list                列出所有测试类名
//
// 每个测试类是一个独立的 QObject（QTest 的既有约定），这里只负责遍历与汇总。
// 新增用例时在 kTests 表里加一行即可，不需要改 CMake / .vcxproj 之外的地方。
//
// 退出码：任一用例失败即为非 0。QTest 自身用「失败用例数」作为退出码，
// 这里跨类累加时统一收敛成 0/1，避免超过 255 后被截断成"通过"。
// ------------------------------------------------------------------

#include <QCoreApplication>
#include <QStringList>
#include <QTest>

#include <cstdio>
#include <memory>

#include "TestBinding.h"
#include "TestClientExtension.h"
#include "TestClientSettings.h"
#include "TestCodeHighlighter.h"
#include "TestDshApiClient.h"
#include "TestDshEventParser.h"
#include "TestExtensionToolHost.h"
#include "TestInvocationParser.h"
#include "TestLogger.h"
#include "TestMarkdownSegmenter.h"
#include "TestModelSelection.h"
#include "TestPluginMarketModel.h"
#include "TestServerManager.h"
#include "TestSessionCatalog.h"
#include "TestSessionCommands.h"
#include "TestSettingsStore.h"
#include "TestTerminalVt.h"
#include "TestThunk.h"
#include "TestTranslationManager.h"
#include "TestUlinCoreSession.h"
#include "TestUlinCoreStorage.h"
#include "TestUlinCoreTypes.h"

namespace
{
	// 测试类清单：名字用于命令行筛选，也用于打印汇总。
	struct TestEntry
	{
		const char* name;
		QObject* (*create)();
	};

	template <typename T>
	QObject* createTest()
	{
		return new T;
	}

	const TestEntry kTests[] = {
		{ "TestDshEventParser", &createTest<TestDshEventParser> },
		{ "TestCodeHighlighter", &createTest<TestCodeHighlighter> },
		{ "TestModelSelection", &createTest<TestModelSelection> },
		{ "TestSessionCatalog", &createTest<TestSessionCatalog> },
		{ "TestSettingsStore", &createTest<TestSettingsStore> },
		{ "TestClientSettings", &createTest<TestClientSettings> },
		{ "TestLogger", &createTest<TestLogger> },
		{ "TestTranslationManager", &createTest<TestTranslationManager> },
		{ "TestPluginMarketModel", &createTest<TestPluginMarketModel> },
		{ "TestDshApiClient", &createTest<TestDshApiClient> },
		{ "TestInvocationParser", &createTest<TestInvocationParser> },
		{ "TestBinding", &createTest<TestBinding> },
		{ "TestUlinCoreTypes", &createTest<TestUlinCoreTypes> },
		{ "TestUlinCoreStorage", &createTest<TestUlinCoreStorage> },
		{ "TestUlinCoreSession", &createTest<TestUlinCoreSession> },
		{ "TestMarkdownSegmenter", &createTest<TestMarkdownSegmenter> },
		{ "TestSessionCommands", &createTest<TestSessionCommands> },
		{ "TestTerminalVt", &createTest<TestTerminalVt> },
		{ "TestThunk", &createTest<TestThunk> },
		{ "TestClientExtension", &createTest<TestClientExtension> },
		{ "TestExtensionToolHost", &createTest<TestExtensionToolHost> },
		{ "TestServerManager", &createTest<TestServerManager> },
	};

	const TestEntry* findTest(const QString& name)
	{
		for (const TestEntry& entry : kTests) {
			if (name == QLatin1String(entry.name))
				return &entry;
		}
		return nullptr;
	}
} // namespace

int main(int argc, char* argv[])
{
	QCoreApplication app(argc, argv);
	QStringList args = app.arguments();

	// 第一个位置参数若是测试类名，则只跑该类；否则把它当作 QTest 参数原样透传。
	QString onlyClass;
	for (int i = 1; i < args.size(); ++i) {
		const QString& arg = args.at(i);
		if (arg.startsWith(QLatin1Char('-')))
			continue;
		onlyClass = arg;
		args.removeAt(i);
		break;
	}

	if (args.contains(QStringLiteral("--list"))) {
		for (const TestEntry& entry : kTests)
			std::printf("%s\n", entry.name);
		return 0;
	}

	if (!onlyClass.isEmpty() && findTest(onlyClass) == nullptr) {
		std::fprintf(stderr, "unknown test class: %s (use --list)\n", qPrintable(onlyClass));
		return 2;
	}

	// QTest::qExec 需要可写的 argv；这里把过滤后的参数转成 QByteArray 保活。
	QList<QByteArray> rawArgs;
	rawArgs.reserve(args.size());
	for (const QString& arg : args)
		rawArgs.append(arg.toLocal8Bit());
	QList<char*> argvForQt;
	argvForQt.reserve(rawArgs.size());
	for (QByteArray& arg : rawArgs)
		argvForQt.append(arg.data());

	int failedClasses = 0;
	int ranClasses = 0;

	for (const TestEntry& entry : kTests) {
		if (!onlyClass.isEmpty() && onlyClass != QLatin1String(entry.name))
			continue;

		std::unique_ptr<QObject> test(entry.create());
		const int failures = QTest::qExec(test.get(), argvForQt.size(), argvForQt.data());
		++ranClasses;
		if (failures != 0) {
			++failedClasses;
			std::fprintf(stderr, "[FAIL] %s (%d failures)\n", entry.name, failures);
		} else {
			std::printf("[ OK ] %s\n", entry.name);
		}
	}

	std::printf("\n%d test classes, %d failed.\n", ranClasses, failedClasses);
	return failedClasses == 0 ? 0 : 1;
}
