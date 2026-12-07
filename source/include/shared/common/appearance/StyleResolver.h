#pragma once

// 风格包解析与 uiAbi 门控（领域层，不依赖 QML）：磁盘包同名文件遮蔽内置，缺的回退 qrc；首启增量同步内置树。
// uiAbi 与 ClientInfo::kUiAbi 不符则整包拒载；包内相对 import 由 QML 引擎按包目录解析。
// 契约版本定义在 ClientInfo.h，下层也要用，不放在桥层。
#include "common/ClientInfo.h"

#include <QHash>
#include <QObject>
#include <QString>

class StyleResolver : public QObject
{
	Q_OBJECT
	Q_PROPERTY(QString packVersion READ packVersion NOTIFY packChanged)
	Q_PROPERTY(QString stylesDir READ stylesDir CONSTANT)

public:
	static StyleResolver& instance();  // 程序级唯一实例；刻意不析构 —— QML 单例注册要求它活过引擎

	void init(const QString& stylesDir);  // 启动期（任何 QML 装载之前）调用：释放内置包 + 做 uiAbi 门控

	QString url(const QString& logicalPath) const;  // QML 侧唯一入口：逻辑路径 -> 可加载 URL（磁盘包优先 / qrc 兜底），结果缓存

	bool reset();  // 重置：删掉磁盘上的包文件（含 pack.json），再重新释放内置包（theme-*.json / *.qss 不动）

	void reload();  // 重新做门控与缓存失效（用户/扩展改过磁盘包后调用）

	QString packVersion() const { return m_packVersion; }
	QString stylesDir() const { return m_stylesDir; }

signals:
	void packChanged();

private:
	explicit StyleResolver(QObject* parent = nullptr);
	StyleResolver(const StyleResolver&) = delete;
	StyleResolver& operator=(const StyleResolver&) = delete;

	void ensureDefaults() const;  // 把内置包（qrc:/qml 整棵树）释放到 stylesDir：已存在的文件不覆盖

	void inspectPack();  // 读 pack.json 做 uiAbi 门控；缺文件 = 没有磁盘包（不是被拒）
	static QString builtinUrl(const QString& logicalPath);

	QString m_stylesDir;
	mutable QHash<QString, QString> m_urlCache;

	// ⚠️ 以下为解析期的内部状态（inspectPack 写、url/日志读），不是死代码 —— 对应的 QML 面已删。
	bool m_packPresent = false;
	bool m_packAccepted = true;
	QString m_packVersion;
	QString m_rejectReason;
};
