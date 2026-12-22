// ------------------------------------------------------------------
// main.cpp
// ------------------------------------------------------------------
// ULin Hub 测试控制台入口：模块注册、菜单与命令行路由都在
// src/shared/TestConsole.cpp。这里只负责创建 QCoreApplication 并托管一次
// 控制台运行，方便同一个 exe 同时服务 ctest（传 QTest 类名）与交互菜单。
// ------------------------------------------------------------------

#include "TestConsole.h"

#include <QCoreApplication>

int main(int argc, char* argv[])
{
	QCoreApplication app(argc, argv);
	return UlinTest::runConsole(app.arguments());
}
