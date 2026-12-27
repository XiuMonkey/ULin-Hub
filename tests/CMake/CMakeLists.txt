# ==================================================================
# tests/CMake/CMakeLists.txt —— 单元测试的 CMake 构建入口
# ==================================================================
# 定位：与 source/CMake/CMakeLists.txt 并存的「测试专用」构建入口。
#   * 只编单元测试目标，不重复定义主程序；
#   * 被测的生产代码全部按相对路径引用 source/ 下的现有文件，本目录不复制一份；
#   * 本目录只放测试自身的实现（src/、include/）。
#
# 与 source/CMake 的对应关系：
#   source/CMake/CMakeLists.txt          tests/CMake/CMakeLists.txt
#   source/ULin Hub.vcxproj              tests/ULin Hub.Tests.vcxproj
#   source/include/  source/src/         tests/include/  tests/src/
#   平台层 windows-64 / linux-64         同样按 ULINHUB_PLATFORM 二选一
#
# 常用命令（在仓库根目录执行）：
#     cmake --preset tests-windows-ninja      # 或 -S tests/CMake -B build/tests
#     cmake --build --preset tests-windows     # 或 cmake --build build/tests
#     ctest --preset tests-windows             # 或 ctest --test-dir build/tests --output-on-failure
#
# 也可以从主工程一并构建：source/CMake 的 ULINHUB_BUILD_TESTS 已改为 add_subdirectory
# 指向本目录，但两条路径产物互不干扰（主工程用 build/，这里建议 build/tests/）。
# ==================================================================

cmake_minimum_required(VERSION 3.22)

project(ULinHubTests
	VERSION 1.0.0
	DESCRIPTION "ULin Hub - unit tests"
	LANGUAGES CXX C)

# 本文件位于 <repo>/tests/CMake/
get_filename_component(ULINHUB_TEST_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
get_filename_component(ULINHUB_ROOT "${ULINHUB_TEST_ROOT}/.." ABSOLUTE)
set(ULINHUB_SOURCE_ROOT "${ULINHUB_ROOT}/source")

# Qt 定位：QTDIR 优先，与 source/CMake 的约定一致。
if(DEFINED ENV{QTDIR} AND NOT "$ENV{QTDIR}" STREQUAL "")
	list(APPEND CMAKE_PREFIX_PATH "$ENV{QTDIR}")
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(QT_FIND_PRIVATE_MODULES ON)

# Test：QTest；Qml/Quick：HostUi.cpp 用到；WebSockets/Network：DshApiClient、
# DshNamedPipeBridge 用到。
find_package(Qt6 6.5 REQUIRED COMPONENTS
	Core Gui Widgets Network WebSockets Qml Quick Test)

qt_standard_project_setup()

# ------------------------------------------------------------------
# 平台层：与 source/CMake 完全相同的判定规则
# ------------------------------------------------------------------
set(ULINHUB_PLATFORM "" CACHE STRING
	"平台层目录名（留空自动判定；已提供 windows-64 / linux-64）")

if(ULINHUB_PLATFORM)
	if(NOT IS_DIRECTORY "${ULINHUB_SOURCE_ROOT}/src/${ULINHUB_PLATFORM}")
		message(FATAL_ERROR "指定的平台层不存在：source/src/${ULINHUB_PLATFORM}")
	endif()
elseif(WIN32)
	set(ULINHUB_PLATFORM "windows-64")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
	set(ULINHUB_PLATFORM "linux-64")
else()
	message(FATAL_ERROR "还没有为当前平台提供平台层实现：windows-64 / linux-64")
endif()

message(STATUS "ULin Hub Tests: 平台层 ${ULINHUB_PLATFORM}")

# ------------------------------------------------------------------
# 测试自身源文件
# ------------------------------------------------------------------
# 跨平台用例：只依赖 Qt + 共享层代码。
file(GLOB ULINHUB_TEST_SHARED CONFIGURE_DEPENDS
	"${ULINHUB_TEST_ROOT}/src/shared/*.cpp")

# 平台用例：Thunk（x64 机器码）、ClientExtension / ExtensionToolHost（Win32 句柄、
# 命名管道）、ServerManager（平台实现）只在对应平台层里存在。
file(GLOB ULINHUB_TEST_PLATFORM CONFIGURE_DEPENDS
	"${ULINHUB_TEST_ROOT}/src/${ULINHUB_PLATFORM}/*.cpp")

# 测试类头文件（Q_OBJECT）必须交给 AUTOMOC：它们与 .cpp 不同目录，
# 不满足「同名同目录」的推断规则。
file(GLOB ULINHUB_TEST_HEADERS CONFIGURE_DEPENDS
	"${ULINHUB_TEST_ROOT}/include/tests/*.h")

set(ULINHUB_TEST_SOURCES
	"${ULINHUB_TEST_ROOT}/src/main.cpp"
	${ULINHUB_TEST_SHARED}
	${ULINHUB_TEST_PLATFORM}
	${ULINHUB_TEST_HEADERS})

# ------------------------------------------------------------------
# 被测的生产代码：直接引用 source/ 下的文件，不复制
# ------------------------------------------------------------------
# 只列测试真正用到的编译单元。新增用例若引用了新的生产类，在这里补一行；
# 漏掉时链接期会报未解析符号（LNK2019 / undefined reference），很好定位。
set(ULINHUB_PRODUCTION_SOURCES
	# --- 共享层 ---
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/AgentEventParser.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ModelSelectionService.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/AgentPresetService.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/AgentSessionClient.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/MasterCoreHub.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/DshApiClient.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/DshMasterAgent.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/pluginmarket/PluginMarketModel.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/pluginmarket/PluginMarketClient.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/pluginmarket/PluginMarketController.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/pluginmarket/PluginMarketInstaller.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/dsh/pluginmarket/PnpmStore.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/appearance/TranslationManager.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/session/SessionCatalog.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/settings/SettingsStore.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/settings/ClientSettings.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/shell/PanelBarDockModel.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/CodeHighlighter.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/ArchiveExtractor.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/CommonRegistry.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/ConnectionManager.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/Logger.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/util/MarkdownSegmenter.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/terminal/TerminalVt.cpp")

# --- ulincore：Intent 解析 / 绑定 / 落盘 / 会话账本 / 填充回合 ---
set(ULINCORE_SRC "${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore")
file(GLOB ULINCORE_RUNNERS CONFIGURE_DEPENDS "${ULINCORE_SRC}/intent/runner/*.cpp")
list(APPEND ULINHUB_PRODUCTION_SOURCES
	${ULINCORE_RUNNERS}
	"${ULINCORE_SRC}/core/Kernel.cpp"
	"${ULINCORE_SRC}/executor/BuiltinExecutors.cpp"
	"${ULINCORE_SRC}/executor/BuiltinIntents.cpp"
	"${ULINCORE_SRC}/executor/JsExecutor.cpp"
	"${ULINCORE_SRC}/executor/NativeExecutor.cpp"
	"${ULINCORE_SRC}/executor/TerminalExecutor.cpp"
	"${ULINCORE_SRC}/intent/IntentRunner.cpp"
	"${ULINCORE_SRC}/intent/resolve/IntentPlanner.cpp"
	"${ULINCORE_SRC}/prompt/PromptBuilder.cpp"
	"${ULINCORE_SRC}/prompt/WorkflowSkill.cpp"
	"${ULINCORE_SRC}/intuition/ContextInjector.cpp"
	"${ULINCORE_SRC}/intuition/SchemaIntuition.cpp"
	"${ULINCORE_SRC}/settings/Settings.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/types/Types.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/model/protocol/ModelProtocol.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/model/OpenAiModel.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/intent/Intent.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/intent/IntentStore.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/intent/resolve/FulfilmentParser.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/intent/resolve/Binding.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/core/Journal.cpp"
	"${ULINHUB_SOURCE_ROOT}/src/shared/common/agent/ulincore/core/Session.cpp")

# --- 平台层 ---
if(ULINHUB_PLATFORM STREQUAL "windows-64")
	list(APPEND ULINHUB_PRODUCTION_SOURCES
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/Thunk.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/DllCaller.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/ComCaller.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/ClientExtension.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/DshNamedPipeBridge.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/ExtensionToolHost.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/ExtensionRegistry.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/ExtensionLoader.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/ExtensionSystem/HostUi.cpp"
		"${ULINHUB_SOURCE_ROOT}/src/windows-64/core/ServerManager.cpp")
endif()

# 被测类的公开头文件：AUTOMOC 只扫描「出现在 target 源文件列表里」的头文件，
# 而这批 Q_OBJECT 都在 source/include/ 下、实现又在 source/src/ 下，
# 不满足同名同目录推断 —— 必须显式列进来，否则链接期缺 metaObject / qt_metacast。
# 注意只列真正参与编译的类：多列会把没编进来的类的 moc 也生成出来，反而引入未解析符号。
set(ULINHUB_PRODUCTION_HEADERS
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/MasterCoreHub.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/AgentSessionClient.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/ulincore/core/Session.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/ulincore/core/Kernel.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/ulincore/model/Model.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/ulincore/model/OpenAiModel.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/ulincore/settings/Settings.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/dsh/DshApiClient.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/dsh/pluginmarket/PluginMarketClient.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/dsh/pluginmarket/PluginMarketController.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/dsh/pluginmarket/PluginMarketInstaller.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/agent/dsh/DshMasterAgent.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/appearance/TranslationManager.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/util/ConnectionManager.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/util/CommonRegistry.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared/common/shell/PanelBarDockModel.h")

if(ULINHUB_PLATFORM STREQUAL "windows-64")
	list(APPEND ULINHUB_PRODUCTION_HEADERS
		"${ULINHUB_SOURCE_ROOT}/include/windows-64/core/ServerManager.h"
		"${ULINHUB_SOURCE_ROOT}/include/windows-64/ExtensionSystem/DshNamedPipeBridge.h"
		"${ULINHUB_SOURCE_ROOT}/include/windows-64/ExtensionSystem/ExtensionToolHost.h"
		"${ULINHUB_SOURCE_ROOT}/include/windows-64/ExtensionSystem/HostUi.h")
endif()

# ------------------------------------------------------------------
# 内嵌的 VT 解析器（3rdparty/libvterm）：TerminalVt.cpp 的实现依赖。
# 与 source/CMake 一样按 C99 原样编译，不随我们改。
# ------------------------------------------------------------------
file(GLOB_RECURSE ULINHUB_VENDOR_SOURCES CONFIGURE_DEPENDS
	"${ULINHUB_SOURCE_ROOT}/3rdparty/libvterm/src/*.c")

# parser.c 的 strncpy 在 MSVC 下报 C4996；主工程同样只为这批 C 文件放行。
if(MSVC)
	set_source_files_properties(${ULINHUB_VENDOR_SOURCES} PROPERTIES
		COMPILE_DEFINITIONS "_CRT_SECURE_NO_WARNINGS")
endif()

list(LENGTH ULINHUB_TEST_SOURCES ULINHUB_TEST_SOURCE_COUNT)
list(LENGTH ULINHUB_PRODUCTION_SOURCES ULINHUB_PRODUCTION_SOURCE_COUNT)
message(STATUS "ULin Hub Tests: ${ULINHUB_TEST_SOURCE_COUNT} 个测试编译单元，"
	"${ULINHUB_PRODUCTION_SOURCE_COUNT} 个被测编译单元")

# ------------------------------------------------------------------
# 测试目标
# ------------------------------------------------------------------
# 不加 WIN32：控制台子系统，QTest 的输出才能被 ctest 捕获。
qt_add_executable(ulinhub_tests
	${ULINHUB_TEST_SOURCES}
	${ULINHUB_PRODUCTION_SOURCES}
	${ULINHUB_PRODUCTION_HEADERS}
	${ULINHUB_VENDOR_SOURCES})

set_target_properties(ulinhub_tests PROPERTIES
	OUTPUT_NAME "ULin Hub.Tests")

target_include_directories(ulinhub_tests PRIVATE
	# 测试类头文件：用例里写 #include "TestXxx.h"
	"${ULINHUB_TEST_ROOT}/include/tests"
	# 被测代码的头文件根：用例里写 #include "common/session/SessionCatalog.h"
	"${ULINHUB_SOURCE_ROOT}/include/shared"
	"${ULINHUB_SOURCE_ROOT}/include/${ULINHUB_PLATFORM}"
	# libvterm 只公开 include/ 这一层（src/ 内部头按同目录相对包含）
	"${ULINHUB_SOURCE_ROOT}/3rdparty/libvterm/include")

target_compile_definitions(ulinhub_tests PRIVATE QT_NO_DEPRECATED_WARNINGS ULINCORE_TEST_SCHEMA_VARIANTS)

# ExtensionLoader.cpp 用 <QtCore/private/qzipreader_p.h>，与主工程一致地链私有模块。
if(NOT TARGET Qt6::CorePrivate)
	message(FATAL_ERROR
		"找不到 Qt6::CorePrivate：ExtensionLoader.cpp 需要 Qt 私有头 qzipreader_p.h。\n"
		"请确认这份 Qt 是完整安装（含 Qt6CorePrivate 包与私有头）。")
endif()

target_link_libraries(ulinhub_tests PRIVATE
	Qt6::Core
	Qt6::CorePrivate
	Qt6::Gui
	Qt6::Widgets
	Qt6::Qml
	Qt6::Quick
	Qt6::Test
	Qt6::Network
	Qt6::WebSockets)

# 故意不带 source/manifest 的私有程序集清单：
# 那份清单是给主程序用的，里面既没有 Qt6Testd.dll，也没有调试版 CRT
# （MSVCP140D / ucrtbased 不可再分发，本来就不该进 dependence\）。
# 测试程序改为走 PATH：ctest 用 ENVIRONMENT_MODIFICATION 前插 Qt 的 bin，
# Visual Studio 用 .vcxproj 里的 LocalDebuggerEnvironment。

# ------------------------------------------------------------------
# ctest 注册
# ------------------------------------------------------------------
# 一个测试类对应一条 ctest 记录：失败时能直接看出是哪个类，
# 也支持 ctest -R TestSessionCatalog 单跑。
enable_testing()

set(ULINHUB_TEST_CLASSES
	TestDshEventParser
	TestCodeHighlighter
	TestModelSelection
	TestSessionCatalog
	TestSettingsStore
	TestClientSettings
	TestLogger
	TestTranslationManager
	TestPluginMarketModel
	TestDshApiClient
	TestFulfilmentParser
	TestBinding
	TestUlinCoreTypes
	TestUlinCoreStorage
	TestUlinCoreSession
	TestUlinCoreTurn
	TestUlinCoreFiller
	TestUlinCoreBehavior
	TestIntuition
	TestPluginMarketBehavior
	TestSchemaDisplay
	TestSchemaIntuition
	TestMarkdownSegmenter
	TestSessionCommands
	TestTerminalVt
	TestThunk
	TestClientExtension
	TestExtensionToolHost
	TestServerManager)

# Qt 的 dll 不在系统路径里：把 Qt bin 塞进测试进程的 PATH，
# 免得「exe 单独跑没问题、ctest 报 0xc0000135」。
get_target_property(ULINHUB_QT_CORE_DLL Qt6::Core IMPORTED_LOCATION)
if(NOT ULINHUB_QT_CORE_DLL)
	get_target_property(ULINHUB_QT_CORE_DLL Qt6::Core IMPORTED_LOCATION_RELEASE)
endif()
if(NOT ULINHUB_QT_CORE_DLL)
	get_target_property(ULINHUB_QT_CORE_DLL Qt6::Core IMPORTED_LOCATION_DEBUG)
endif()
if(ULINHUB_QT_CORE_DLL)
	get_filename_component(ULINHUB_QT_BIN "${ULINHUB_QT_CORE_DLL}" DIRECTORY)
endif()

# 用例的临时目录钉在构建树里，别去写用户的 %TEMP%：
# 一来不污染本机，二来 CI / 沙箱里 %TEMP% 未必可写（QTemporaryDir 会直接 isValid()==false）。
set(ULINHUB_TEST_TMP "${CMAKE_CURRENT_BINARY_DIR}/tmp")
file(MAKE_DIRECTORY "${ULINHUB_TEST_TMP}")

foreach(test_class IN LISTS ULINHUB_TEST_CLASSES)
	add_test(NAME ${test_class}
		COMMAND ulinhub_tests ${test_class}
		# 用例里读的是「相对当前目录」的路径（tests/fixtures/...），
		# 与主工程一致地钉到仓库根。
		WORKING_DIRECTORY "${ULINHUB_ROOT}")

	set_tests_properties(${test_class} PROPERTIES
		ENVIRONMENT "TEMP=${ULINHUB_TEST_TMP};TMP=${ULINHUB_TEST_TMP}")

	# Qt 的 dll 不在系统路径里：prepend 到测试进程的 PATH，
	# 免得「exe 单独跑没问题、ctest 报 0xc0000135」。
	# 用 ENVIRONMENT_MODIFICATION 而不是 ENVIRONMENT：PATH 值里带 ';'，
	# 写进 ENVIRONMENT（分号分隔的列表属性）会在第一个分号处被截断。
	if(ULINHUB_QT_BIN)
		set_tests_properties(${test_class} PROPERTIES
			ENVIRONMENT_MODIFICATION "PATH=path_list_prepend:${ULINHUB_QT_BIN}")
	endif()
endforeach()
