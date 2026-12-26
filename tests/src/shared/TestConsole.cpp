#include "TestConsole.h"

// TestConsole.cpp 是 tests 项目的控制台主体：
// 它把“测试类清单、行为模块说明、菜单选择、命令行分发、QTest 执行”收进同一个 C++ 单元。
// 新增测试时只需要改注册表：kTests 负责 ctest 能看到的类，behaviorSuites() 负责中文标题；
// 菜单的 1/2/3 项分别读取 unitEntries()、behaviorSuites()[0]、behaviorSuites()[1]。
// 菜单里的每次执行最终都调用 QTest::qExec，因此和 ctest 的 PASS/FAIL 结果完全一致。
// 该文件不访问网络、文件系统业务目录或用户配置；它只负责调度测试与显示结果。
// 交互输出统一走 writeRaw/writeLine/writeError，避免混用 printf 与 iostream。
// 参数解析保持两类入口并存：
//   * ctest 与旧的直接调用：ULin Hub.Tests.exe <QTestClass> [QTest options]；
//   * 测试控制台：--menu / --list-suites / --suite <id> [case] 等长选项。
// --list 仍输出全部 QTest 类名，供旧脚本解析；--list-suites 输出给人和控制台看的中文目录。
// 第 4 项是离线 Schema 实验（L0/L1），第 5 项是通用真实模型 Agent 对话；后续接入其他系统时在 runMainMenu() 增加分支并复用 runQTest。
// 行为模块的显示顺序与编号由 behaviorSuites() 顺序决定：第 2/3/4 项依次对应
// ulincore/plugin-market/schema；新增模块只需追加一条 BehaviorSuite，菜单和 --list-suites
// 都会自动带出。未写中文标题的 slot 自动退回函数名，不会从菜单消失。
// 第 5 项是手动 Agent 控制台，不进入 ctest，也不发自动探针：用户可以输入任意消息，
// 或用 --chat / --agent 从命令行/管道驱动同一个通用对话入口。

#include "AgentConsole.h"
#include "TestBinding.h"
#include "TestClientExtension.h"
#include "TestClientSettings.h"
#include "TestCodeHighlighter.h"
#include "TestDshApiClient.h"
#include "TestDshEventParser.h"
#include "TestExtensionToolHost.h"
#include "TestFulfilmentParser.h"
#include "TestIntuition.h"
#include "TestLogger.h"
#include "TestMarkdownSegmenter.h"
#include "TestModelSelection.h"
#include "TestPluginMarketBehavior.h"
#include "TestPluginMarketModel.h"
#include "TestSchemaDisplay.h"
#include "TestSchemaIntuition.h"
#include "TestServerManager.h"
#include "TestSessionCatalog.h"
#include "TestSessionCommands.h"
#include "TestSettingsStore.h"
#include "TestTerminalVt.h"
#include "TestThunk.h"
#include "TestTranslationManager.h"
#include "TestUlinCoreBehavior.h"
#include "TestUlinCoreFiller.h"
#include "TestUlinCoreSession.h"
#include "TestUlinCoreStorage.h"
#include "TestUlinCoreTurn.h"
#include "TestUlinCoreTypes.h"

#include <QCoreApplication>
#include <QDir>
#include <QHash>
#include <QMetaMethod>
#include <QMetaObject>
#include <QTest>

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

#ifdef Q_OS_WIN
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

// 测试控制台的内部分层：
// 1. kTests 是唯一的 QTest 类注册表，每项带 TestKind（Unit / UlinCoreBehavior /
//    PluginMarketBehavior）。ctest 的类名分发和交互菜单都从这里取，不再维护第二份类清单。
// 2. behaviorSuites() 给行为模块加标题、说明和中文用例名；具体用例列表由
//    QMetaObject 从 QTest 类的 slot 自动发现，新增 slot 不需要改分发代码。
// 3. 所有模块最终都走 runQTest()：同一个进程内调用 QTest::qExec，把失败数收敛成 0/1。
//    菜单只是选择器，不复制测试逻辑；命令行、ctest、菜单三条入口共用同一份实现。
// 4. 无参数或 --menu 进入交互菜单；--suite/--ulincore/--plugin-market/--unit 用于脚本或
//    手工快速调用；首参数是 QTest 类名时保持旧行为，直接跑该类并透传后续 QTest 参数。
// 5. 后续给其他系统加复杂测试时：写一个 QTest 类、在 kTests 注册并加 TestKind，
//    在 behaviorSuites() 加一个模块描述和中文标题，再在顶层菜单加一个数字分支即可。
//    不需要新的 PowerShell/Python 包装器，也不需要在 CMake 里再建一个可执行文件。
// 6. prepareTempDirectory() 把 TEMP/TMP 指到构建树下的 tmp，避免受限环境里
//    QTemporaryDir 无法创建；这项原本依赖 ctest 的环境设置，现在菜单直跑也成立。
namespace UlinTest
{
namespace
{
// 测试大类；Unit 进入第 1 项，两个 Behavior 分别进入第 2、3 项。
enum class TestKind
{
	Unit,
	UlinCoreBehavior,
	PluginMarketBehavior,
	SchemaExperiment
};

// 一个 QTest 类：名字用于 ctest/命令行，工厂每次创建新的 QObject 实例。
struct TestEntry
{
	const char* name;
	QObject* (*create)();
	TestKind kind;
};

template <typename T>
QObject* createTest()
{
	return new T;
}

// 全部 QTest 类：枚举为 Unit 的条目都是第 1 项“单元测试”。
// ctest 的每条测试仍然直接传类名给本程序，不依赖菜单。
const TestEntry kTests[] = {
	{ "TestDshEventParser", &createTest<TestDshEventParser>, TestKind::Unit },
	{ "TestCodeHighlighter", &createTest<TestCodeHighlighter>, TestKind::Unit },
	{ "TestModelSelection", &createTest<TestModelSelection>, TestKind::Unit },
	{ "TestSessionCatalog", &createTest<TestSessionCatalog>, TestKind::Unit },
	{ "TestSettingsStore", &createTest<TestSettingsStore>, TestKind::Unit },
	{ "TestClientSettings", &createTest<TestClientSettings>, TestKind::Unit },
	{ "TestLogger", &createTest<TestLogger>, TestKind::Unit },
	{ "TestTranslationManager", &createTest<TestTranslationManager>, TestKind::Unit },
	{ "TestPluginMarketModel", &createTest<TestPluginMarketModel>, TestKind::Unit },
	{ "TestDshApiClient", &createTest<TestDshApiClient>, TestKind::Unit },
	{ "TestFulfilmentParser", &createTest<TestFulfilmentParser>, TestKind::Unit },
	{ "TestBinding", &createTest<TestBinding>, TestKind::Unit },
	{ "TestUlinCoreTypes", &createTest<TestUlinCoreTypes>, TestKind::Unit },
	{ "TestUlinCoreStorage", &createTest<TestUlinCoreStorage>, TestKind::Unit },
	{ "TestUlinCoreSession", &createTest<TestUlinCoreSession>, TestKind::Unit },
	{ "TestUlinCoreTurn", &createTest<TestUlinCoreTurn>, TestKind::Unit },
	{ "TestUlinCoreFiller", &createTest<TestUlinCoreFiller>, TestKind::Unit },
	{ "TestIntuition", &createTest<TestIntuition>, TestKind::Unit },
	{ "TestUlinCoreBehavior", &createTest<TestUlinCoreBehavior>, TestKind::UlinCoreBehavior },
	{ "TestPluginMarketBehavior", &createTest<TestPluginMarketBehavior>, TestKind::PluginMarketBehavior },
	{ "TestSchemaDisplay", &createTest<TestSchemaDisplay>, TestKind::SchemaExperiment },
	{ "TestSchemaIntuition", &createTest<TestSchemaIntuition>, TestKind::SchemaExperiment },
	{ "TestMarkdownSegmenter", &createTest<TestMarkdownSegmenter>, TestKind::Unit },
	{ "TestSessionCommands", &createTest<TestSessionCommands>, TestKind::Unit },
	{ "TestTerminalVt", &createTest<TestTerminalVt>, TestKind::Unit },
	{ "TestThunk", &createTest<TestThunk>, TestKind::Unit },
	{ "TestClientExtension", &createTest<TestClientExtension>, TestKind::Unit },
	{ "TestExtensionToolHost", &createTest<TestExtensionToolHost>, TestKind::Unit },
	{ "TestServerManager", &createTest<TestServerManager>, TestKind::Unit },
};

// 行为模块说明：id/标题用于菜单和 --suite，cases 只为每个 QTest slot 提供中文显示名。
// 未登记的新 slot 也会被 QMetaObject 自动发现并以内核槽名显示。
struct BehaviorSuite
{
	QString id;
	QString title;
	QString description;
	QString testClass;
	QHash<QString, QString> caseTitles;
};

const QList<BehaviorSuite>& behaviorSuites()
{
	static const QList<BehaviorSuite> suites = {
		{
			QStringLiteral("ulincore"),
			QStringLiteral("ULinCore 行为测试"),
			QStringLiteral("脚本模型驱动真实 UlinCoreKernel：Chat、链、约束、填充、生成与持久化"),
			QStringLiteral("TestUlinCoreBehavior"),
			{
				{ QStringLiteral("chatRoundTrip"), QStringLiteral("普通 Chat：模型回复、用量与请求内容") },
				{ QStringLiteral("nativeWorkspaceSafety"), QStringLiteral("原生工具：写入、读回与工作区越界拦截") },
				{ QStringLiteral("chainDefinitionReuse"), QStringLiteral("定义链、参数引用、保存与重启复用") },
				{ QStringLiteral("inlineChainIntentDefinitionsReplay"), QStringLiteral("链内联 Intent 定义：覆盖同名保存版、不保存、可重启复用") },
				{ QStringLiteral("jsResultsUseDataValue"), QStringLiteral("builtin.js 结果统一 data.value：显式 value 不双层，旧脚本自动包装") },
				{ QStringLiteral("conditionalStepStop"), QStringLiteral("步骤约束命中/未命中与副作用拦截") },
				{ QStringLiteral("multiBranchAndLegacy"), QStringLiteral("多分支结构入口与旧单链兼容") },
				{ QStringLiteral("onFalseJumpsBetweenBranches"), QStringLiteral("onFalse 条件跳转、证据与作用域恢复") },
				{ QStringLiteral("workingCallCannotCarryOnFalse"), QStringLiteral("工作调用不能携带 onFalse") },
				{ QStringLiteral("fillerReasoningValue"), QStringLiteral("推理变量填充、只读调查与上下文隔离") },
				{ QStringLiteral("ruleDependentGenerationReuse"), QStringLiteral("ruleDependent 生成、固化与换样复用") },
				{ QStringLiteral("rawGenAuthoringSave"), QStringLiteral("rawGen 编写、保存与执行") },
				{ QStringLiteral("invalidDefinitionRejected"), QStringLiteral("非法定义拒绝保存") },
				{ QStringLiteral("toolFailureLimitIsConfigurable"), QStringLiteral("工具失败上限：默认不限，设置正数后生效") },
				{ QStringLiteral("emptyResponseReportsFinishReason"), QStringLiteral("空响应错误保留 finish_reason 与 token 用量") },
				{ QStringLiteral("cancelDropsLateReply"), QStringLiteral("取消回合与迟到回包丢弃") },
			}
		},
		{
			QStringLiteral("plugin-market"),
			QStringLiteral("插件市场行为测试"),
			QStringLiteral("真实市场控制器对接本机模拟服务：加载、安装、重启加载、构建批准、升级/卸载"),
			QStringLiteral("TestPluginMarketBehavior"),
			{
				{ QStringLiteral("marketLoadsRegistryAndInstalled"), QStringLiteral("加载市场 registry 与已安装列表、搜索分页") },
				{ QStringLiteral("installPluginThenRestartLoadsIt"), QStringLiteral("安装插件并在重启服务后加载") },
				{ QStringLiteral("blockedBuildsApproveAndRetry"), QStringLiteral("构建脚本被拦截、批准后自动重试安装") },
				{ QStringLiteral("installFailureKeepsFailedTask"), QStringLiteral("安装失败保留 failed 任务并允许重试") },
				{ QStringLiteral("updateAndUninstallInstalledPlugin"), QStringLiteral("已安装插件升级与卸载") },
				{ QStringLiteral("pnpmStoreRealignsMismatchedStore"), QStringLiteral("pnpm store 路径失配自愈") },
			}
		},
		{
			QStringLiteral("schema"),
			QStringLiteral("工具 Schema 实验（L0/L1）"),
		QStringLiteral("展示方案只读生成、默认 L1 按位置交替并指向最近完整定义、L0 全量保持完整"),
			QStringLiteral("TestSchemaDisplay"),
			{
		{ QStringLiteral("planL0KeepsEveryToolFull"), QStringLiteral("L0：所有适用工具保持完整元数据") },
				{ QStringLiteral("planL1AlternatesByPosition"), QStringLiteral("L1：按位置交替完整/简版（从完整开始）") },
				{ QStringLiteral("planL1CanStartSimplifiedAndHandlesSingleTool"), QStringLiteral("L1：从简版开始与单工具保留完整") },
				{ QStringLiteral("planL1PrefersNearestPreviousFullOnTie"), QStringLiteral("L1：最近完整参照，等距优先前一份") },
				{ QStringLiteral("planSkipsToolsWithDedicatedMetadata"), QStringLiteral("自带元数据的专用 Schema 不参与交替") },
				{ QStringLiteral("planReferencesUseWireNames"), QStringLiteral("参照文字使用实际发送的 wire name") },
				{ QStringLiteral("encodeL0MatchesLegacyAndIgnoresPlanForNonGeneration"), QStringLiteral("L0 与原请求一致，Chat/Filler 忽略方案") },
				{ QStringLiteral("encodeL1StripsOnlyMetadataDescriptions"), QStringLiteral("L1 简版只省字段说明，结构约束保留") },
				{ QStringLiteral("encodeL1LeavesBusinessParametersUnchanged"), QStringLiteral("L1 不改业务参数、stepId 与专用 Schema") },
				{ QStringLiteral("kernelGenerationRequestCarriesL1Plan"), QStringLiteral("生成期真实请求携带 L1 方案并正确编码") },
		{ QStringLiteral("kernelDefaultsToL1AndChatIgnoresSchemaDetail"), QStringLiteral("默认 L1 交错；普通 Chat 携带标记但不套用生成期详略") },
			}
		},
	};
	return suites;
}

// 按类名查注册表；ctest 和旧命令行入口使用。
const TestEntry* findTest(const QString& name)
{
	for (const TestEntry& entry : kTests) {
		if (name == QLatin1String(entry.name))
			return &entry;
	}
	return nullptr;
}

// 按模块 id 查行为模块：ulincore、unit 由 runSuiteById 特判，plugin-market 走这里。
const BehaviorSuite* findSuite(const QString& id)
{
	for (const BehaviorSuite& suite : behaviorSuites()) {
		if (suite.id == id)
			return &suite;
	}
	return nullptr;
}

// 收集所有 Unit 类，供“1 单元测试”菜单和 --unit 使用。
QList<const TestEntry*> unitEntries()
{
	QList<const TestEntry*> result;
	for (const TestEntry& entry : kTests) {
		if (entry.kind == TestKind::Unit)
			result.append(&entry);
	}
	return result;
}

// 统一用 UTF-8 写 stdout/stderr；菜单文本全是 QStringLiteral，重定向到管道时也保持一致。
void writeRaw(const QString& text)
{
	const QByteArray bytes = text.toUtf8();
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stdout);
	std::fflush(stdout);
}

void writeLine(const QString& text)
{
	writeRaw(text + QLatin1Char('\n'));
}

void writeError(const QString& text)
{
	const QByteArray bytes = text.toUtf8();
	std::fwrite(bytes.constData(), 1, static_cast<size_t>(bytes.size()), stderr);
	std::fflush(stderr);
}

// 读取一行菜单选择；EOF 返回 false，让菜单优雅退出而不是无限循环。
bool readLine(QString* out)
{
	std::string line;
	if (!std::getline(std::cin, line))
		return false;
	*out = QString::fromUtf8(line.data(), static_cast<int>(line.size())).trimmed();
	return true;
}

// 打印提示并读取选择，交互菜单的所有输入都经过这里。
bool ask(const QString& prompt, QString* answer)
{
	writeRaw(prompt);
	return readLine(answer);
}

// 通过 QMetaObject 自动发现 QTest 类声明的无参槽；跳过 QTest 的生命周期钩子。
// 这样行为测试新增一个 slot 后菜单自动出现，不必同步维护名称数组。
QStringList caseNamesFor(const TestEntry& entry)
{
	QStringList names;
	std::unique_ptr<QObject> object(entry.create());
	const QMetaObject* meta = object->metaObject();
	for (int i = meta->methodOffset(); i < meta->methodCount(); ++i) {
		const QMetaMethod method = meta->method(i);
		if (method.methodType() != QMetaMethod::Slot)
			continue;
		const QByteArray signature = method.methodSignature();
		if (!signature.endsWith("()"))
			continue;
		const QString name = QString::fromLatin1(signature.constData(), signature.size() - 2);
		if (name != QStringLiteral("initTestCase") && name != QStringLiteral("cleanupTestCase"))
			names.append(name);
	}
	return names;
}

// 统一执行一个 QTest 类：extraArguments 为空时跑全部，否则作为 QTest 的测试函数过滤。
// 失败时打印类名以便脚本判断；返回值收敛成 0/1，避免跨类汇总时超出退出码范围。
int runQTest(const TestEntry& entry, const QStringList& extraArguments = QStringList())
{
	QStringList qtArguments;
	qtArguments.append(QCoreApplication::applicationFilePath());
	qtArguments.append(extraArguments);
	QList<QByteArray> storage;
	for (const QString& argument : qtArguments)
		storage.append(argument.toLocal8Bit());
	QList<char*> argv;
	for (QByteArray& argument : storage)
		argv.append(argument.data());
	std::unique_ptr<QObject> test(entry.create());
	const int failures = QTest::qExec(test.get(), static_cast<int>(argv.size()), argv.data());
	if (failures == 0)
		writeLine(QStringLiteral("[ OK ] %1").arg(QLatin1String(entry.name)));
	else
		writeError(QStringLiteral("[FAIL] %1 (%2 failures)\n").arg(QLatin1String(entry.name)).arg(failures));
	return failures == 0 ? 0 : 1;
}

// 顺序跑全部 Unit 类；有失败仍继续跑完，便于一次看到所有回归。
int runUnitAll()
{
	int failed = 0;
	int ran = 0;
	for (const TestEntry* entry : unitEntries()) {
		if (runQTest(*entry) != 0)
			++failed;
		++ran;
	}
	writeLine(QStringLiteral("\n%1 unit test classes, %2 failed.").arg(ran).arg(failed));
	return failed == 0 ? 0 : 1;
}

// 命令行/脚本统一入口：unit 可传 QTest 类名，行为模块可传单个 slot 名。
int runSuiteById(const QString& id, const QString& caseName)
{
	if (id == QStringLiteral("unit")) {
		if (caseName.isEmpty() || caseName == QStringLiteral("all"))
			return runUnitAll();
		const TestEntry* entry = findTest(caseName);
		if (!entry || entry->kind != TestKind::Unit) {
			writeError(QStringLiteral("unknown unit test class: %1\n").arg(caseName));
			return 2;
		}
		return runQTest(*entry);
	}

	const BehaviorSuite* suite = findSuite(id);
	if (!suite) {
		writeError(QStringLiteral("unknown suite: %1 (available: unit, ulincore, plugin-market, schema)\n").arg(id));
		return 2;
	}
	const TestEntry* entry = findTest(suite->testClass);
	if (!entry) {
		writeError(QStringLiteral("test class is not registered: %1\n").arg(suite->testClass));
		return 2;
	}
	if (caseName.isEmpty() || caseName == QStringLiteral("all"))
		return runQTest(*entry);
	if (!caseNamesFor(*entry).contains(caseName)) {
		writeError(QStringLiteral("unknown %1 case: %2\n").arg(suite->id, caseName));
		return 2;
	}
	return runQTest(*entry, QStringList{ caseName });
}

// --list-suites：打印模块、用例总数和每个行为的 QTest 槽名 + 中文显示名。
void printSuiteList()
{
	writeLine(QStringLiteral("测试模块："));
	const QList<const TestEntry*> units = unitEntries();
	writeLine(QStringLiteral("  1. 单元测试（unit）：%1 个 QTest 类").arg(units.size()));
	for (int i = 0; i < behaviorSuites().size(); ++i) {
		const BehaviorSuite& suite = behaviorSuites().at(i);
		const TestEntry* entry = findTest(suite.testClass);
		const QStringList cases = entry ? caseNamesFor(*entry) : QStringList();
		const QString number = QString::number(i + 2);
		writeLine(QStringLiteral("  %1. %2（%3）：%4 个行为")
			.arg(number, suite.title, suite.id).arg(cases.size()));
		for (const QString& name : cases) {
			writeLine(QStringLiteral("      %1 - %2").arg(name, suite.caseTitles.value(name, name)));
		}
	}
}

// --help：让自动化调用不依赖 README 也能查命令。
void printUsage()
{
	writeLine(QStringLiteral("ULin Hub 测试控制台"));
	writeLine(QStringLiteral("用法："));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe                         进入交互菜单"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --menu                  进入交互菜单"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --suite <id> [case]     运行模块或单个行为/测试类"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --ulincore [case]       运行 ULinCore 行为测试"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --plugin-market [case]  运行插件市场行为测试"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --schema [case]         运行工具 Schema 展示实验（L0/L1）"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat [message]        与真实 ULinCore Agent 通用对话（读取应用设置）"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --chat --workspace DIR --schema l1 --start simplified"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --unit [class]          运行单元测试"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --list                  列出所有 QTest 类（ctest 兼容）"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe --list-suites           列出模块与行为用例"));
	writeLine(QStringLiteral("  ULin Hub.Tests.exe <QTestClass> [function] 运行单个 QTest 类（ctest 使用）"));
}

// 行为模块菜单的用例列表：优先中文显示名，没有登记时退回 slot 名。
void printBehaviorCases(const BehaviorSuite& suite, const QStringList& cases)
{
	for (int i = 0; i < cases.size(); ++i) {
		writeLine(QStringLiteral("  [%1] %2").arg(i + 1, 2)
			.arg(suite.caseTitles.value(cases.at(i), cases.at(i))));
	}
}

// 行为模块子菜单：a 跑全部、b 返回、数字跑单项，运行完回到子菜单方便连续验证。
int showBehaviorMenu(const BehaviorSuite& suite)
{
	const TestEntry* entry = findTest(suite.testClass);
	if (!entry)
		return 2;
	const QStringList cases = caseNamesFor(*entry);
	for (;;) {
		writeLine(QString());
		writeLine(QStringLiteral("== %1（%2）==").arg(suite.title, suite.description));
		printBehaviorCases(suite, cases);
		writeLine(QStringLiteral("  [ a] 运行全部"));
		writeLine(QStringLiteral("  [ b] 返回主菜单"));
		QString choice;
		if (!ask(QStringLiteral("请选择要运行的行为测试: "), &choice))
			return 0;
		if (choice.isEmpty() || choice.compare(QStringLiteral("b"), Qt::CaseInsensitive) == 0)
			return 0;
		if (choice.compare(QStringLiteral("a"), Qt::CaseInsensitive) == 0) {
			writeLine(QString());
			runQTest(*entry);
			continue;
		}
		bool numberOk = false;
		const int index = choice.toInt(&numberOk);
		if (numberOk && index >= 1 && index <= cases.size()) {
			writeLine(QString());
			runQTest(*entry, QStringList{ cases.at(index - 1) });
			continue;
		}
		writeLine(QStringLiteral("无效选择，请重新输入。"));
	}
}

// 单元测试子菜单：a 跑全部单元测试、b 返回、数字跑单个 QTest 类。
int showUnitMenu()
{
	const QList<const TestEntry*> units = unitEntries();
	for (;;) {
		writeLine(QString());
		writeLine(QStringLiteral("== 单元测试（%1 个 QTest 类）==").arg(units.size()));
		for (int i = 0; i < units.size(); ++i)
			writeLine(QStringLiteral("  [%1] %2").arg(i + 1, 2).arg(QLatin1String(units.at(i)->name)));
		writeLine(QStringLiteral("  [ a] 运行全部单元测试"));
		writeLine(QStringLiteral("  [ b] 返回主菜单"));
		QString choice;
		if (!ask(QStringLiteral("请选择要运行的测试类: "), &choice))
			return 0;
		if (choice.isEmpty() || choice.compare(QStringLiteral("b"), Qt::CaseInsensitive) == 0)
			return 0;
		if (choice.compare(QStringLiteral("a"), Qt::CaseInsensitive) == 0) {
			writeLine(QString());
			runUnitAll();
			continue;
		}
		bool numberOk = false;
		const int index = choice.toInt(&numberOk);
		if (numberOk && index >= 1 && index <= units.size()) {
			writeLine(QString());
			runQTest(*units.at(index - 1));
			continue;
		}
		writeLine(QStringLiteral("无效选择，请重新输入。"));
	}
}

// 顶层菜单：1 单元、2 ULinCore、3 插件市场、4 离线 Schema 实验、5 真实模型 Agent 对话、0 退出。
int runMainMenu()
{
	for (;;) {
		writeLine(QString());
		writeLine(QStringLiteral("=================================================="));
		writeLine(QStringLiteral(" ULin Hub 测试控制台"));
		writeLine(QStringLiteral("=================================================="));
		writeLine(QStringLiteral("  1. 运行单元测试"));
		writeLine(QStringLiteral("  2. ULinCore 行为测试"));
		writeLine(QStringLiteral("  3. 插件市场行为测试"));
		writeLine(QStringLiteral("  4. 工具 Schema 实验（L0/L1）"));
		writeLine(QStringLiteral("  5. 与 ULinCore Agent 对话（真实模型）"));
		writeLine(QStringLiteral("  0. 退出"));
		QString choice;
		if (!ask(QStringLiteral("请选择: "), &choice))
			return 0;
		if (choice == QStringLiteral("0") || choice.isEmpty())
			return 0;
		if (choice == QStringLiteral("1")) {
			showUnitMenu();
			continue;
		}
		if (choice == QStringLiteral("2")) {
			showBehaviorMenu(behaviorSuites().at(0));
			continue;
		}
		if (choice == QStringLiteral("3")) {
			showBehaviorMenu(behaviorSuites().at(1));
			continue;
		}
		if (choice == QStringLiteral("4")) {
			if (const BehaviorSuite* schemaSuite = findSuite(QStringLiteral("schema")))
				showBehaviorMenu(*schemaSuite);
			continue;
		}
		if (choice == QStringLiteral("5")) {
			runAgentConsole(QStringList());
			continue;
		}
		writeLine(QStringLiteral("无效选择，请重新输入。"));
	}
}

// 把临时目录指到构建树内；与 ctest 的 ENVIRONMENT 设置保持一致。
void prepareTempDirectory()
{
	// 与 ctest 的 ENVIRONMENT 设置一致：临时目录放到可写的构建树，避免受限环境中 QTemporaryDir 失效。
	const QString tempDir = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("tmp"));
	if (QDir().mkpath(tempDir)) {
		qputenv("TEMP", tempDir.toLocal8Bit());
		qputenv("TMP", tempDir.toLocal8Bit());
	}
}
}

// 程序入口：先识别控制台选项和 --suite，再兼容 ctest 的 QTest 类名调用。
int runConsole(const QStringList& rawArguments)
{
#ifdef Q_OS_WIN
	if (GetConsoleWindow() != nullptr) {
		SetConsoleOutputCP(CP_UTF8);
		SetConsoleCP(CP_UTF8);
	}
#endif
	prepareTempDirectory();
	QStringList arguments = rawArguments;
	if (!arguments.isEmpty())
		arguments.removeFirst();
	if (arguments.isEmpty())
		return runMainMenu();

	const QString first = arguments.first();
	if (first == QStringLiteral("--help") || first == QStringLiteral("-h")) {
		printUsage();
		return 0;
	}
	if (first == QStringLiteral("--menu"))
		return runMainMenu();
	if (first == QStringLiteral("--list")) {
		for (const TestEntry& entry : kTests)
			writeLine(QString::fromLatin1(entry.name));
		return 0;
	}
	if (first == QStringLiteral("--list-suites")) {
		printSuiteList();
		return 0;
	}
	if (first == QStringLiteral("--suite")) {
		if (arguments.size() < 2) {
		writeError(QStringLiteral("--suite requires an id: unit / ulincore / plugin-market / schema\n"));
			return 2;
		}
		return runSuiteById(arguments.at(1), arguments.size() > 2 ? arguments.at(2) : QString());
	}
	if (first == QStringLiteral("--ulincore"))
		return runSuiteById(QStringLiteral("ulincore"), arguments.size() > 1 ? arguments.at(1) : QString());
	if (first == QStringLiteral("--plugin-market"))
		return runSuiteById(QStringLiteral("plugin-market"), arguments.size() > 1 ? arguments.at(1) : QString());
	if (first == QStringLiteral("--schema"))
		return runSuiteById(QStringLiteral("schema"), arguments.size() > 1 ? arguments.at(1) : QString());
	if (first == QStringLiteral("--chat") || first == QStringLiteral("--agent"))
		return runAgentConsole(arguments.mid(1));
	if (first == QStringLiteral("--unit"))
		return runSuiteById(QStringLiteral("unit"), arguments.size() > 1 ? arguments.at(1) : QString());
	if (first.startsWith(QLatin1Char('-'))) {
		writeError(QStringLiteral("unknown option: %1\n").arg(first));
		printUsage();
		return 2;
	}

	// ctest / 旧用法：第一个位置参数是 QTest 类名，后面的参数原样交给 QTest（例如 -functions）。
	const TestEntry* entry = findTest(first);
	if (!entry) {
		writeError(QStringLiteral("unknown test class: %1 (use --list or --help)\n").arg(first));
		return 2;
	}
	return runQTest(*entry, arguments.mid(1));
}
}
