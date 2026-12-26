#pragma once

// ------------------------------------------------------------------
// 测试临时目录的统一约定
// ------------------------------------------------------------------
// 受限环境（CI / 沙箱）里 %TEMP% 可能是只读的：QTemporaryDir 会直接
// isValid()==false，QDir().mkpath() 也会失败。exe 所在目录一定可写
// （见 TestExtensionToolHost 的 testProfileTemplate 注释），所以所有测试
// 临时目录一律钉在这里，并用 tag + 随机/进程后缀避免与真实数据冲突。
// ------------------------------------------------------------------

#include <QCoreApplication>
#include <QLatin1String>
#include <QString>

namespace TestTemp
{
	// QTemporaryDir 可接受的模板：<exe 目录>/<tag>-test-XXXXXX
	inline QString templateName(const char* tag)
	{
		return QCoreApplication::applicationDirPath()
			+ QStringLiteral("/%1-test-XXXXXX").arg(QLatin1String(tag));
	}

	// 固定路径（用于手动 mkpath / removeRecursively 的场景）
	inline QString dirPath(const char* tag)
	{
		return QCoreApplication::applicationDirPath()
			+ QStringLiteral("/%1-test-%2")
				.arg(QLatin1String(tag))
				.arg(QCoreApplication::applicationPid());
	}
}
