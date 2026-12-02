#pragma once

// ------------------------------------------------------------------
// TestPaths.h
// ------------------------------------------------------------------
// 测试用数据文件的定位。
//
// 用例里不写死 "misc/tests/fixtures/..." 这种相对当前目录的路径：
// ctest 的 WORKING_DIRECTORY 是仓库根，而直接在 build/ 下双击 exe、
// 或从 Visual Studio 调试时当前目录又是别的地方。这里从「当前目录」和
// 「exe 所在目录」分别向上找仓库根（以 misc/tests/fixtures 为标记），
// 找到后拼出夹具路径；都找不到就原样返回，让用例自己报"文件不存在"。
// ------------------------------------------------------------------

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QString>

namespace testpaths
{
	inline QString repoRoot()
	{
		const auto searchUp = [](const QString& start) -> QString {
			QDir dir(start);
			for (int depth = 0; depth < 6; ++depth) {
				if (QFileInfo::exists(dir.filePath(QStringLiteral("misc/tests/fixtures"))))
					return dir.absolutePath();
				if (!dir.cdUp())
					break;
			}
			return QString();
		};

		QString root = searchUp(QDir::currentPath());
		if (root.isEmpty())
			root = searchUp(QCoreApplication::applicationDirPath());
		return root;
	}

	// relative 相对 misc/tests/fixtures/
	inline QString fixture(const QString& relative)
	{
		const QString root = repoRoot();
		if (root.isEmpty())
			return relative;
		return QDir(root).filePath(QStringLiteral("misc/tests/fixtures/") + relative);
	}
} // namespace testpaths
