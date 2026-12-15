// 见 StyleResolver.h：QML 风格包的解析与 ABI 门控。

#include "common/appearance/StyleResolver.h"

#include "common/appearance/ThemeManager.h"

#include <QDebug>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QUrl>

namespace
{
	const char kBuiltinDir[] = ":/qml/";   // 内置包在 qrc 里的位置（见 source/qml/qml.qrc 的 prefix）
	const char kBuiltinUrl[] = "qrc:/qml/";
	const char kPackFileName[] = "pack.json";
}

StyleResolver& StyleResolver::instance()
{
	static StyleResolver resolver;
	return resolver;
}

StyleResolver::StyleResolver(QObject* parent)
	: QObject(parent)
{
}

void StyleResolver::init(const QString& stylesDir)
{
	m_stylesDir = stylesDir;
	ensureDefaults();
	inspectPack();
	m_urlCache.clear();
}

void StyleResolver::ensureDefaults() const
{
	ThemeManager::instance().ensureStylePack();   // 这里只转发，规则与日志都在 ThemeManager::ensureStylePack()
}

// 检查磁盘风格包：缺失即全走内置；JSON 或 uiAbi 不合格则整包拒载并记录拒载原因。
void StyleResolver::inspectPack()
{
	m_packPresent = false;
	m_packAccepted = true;
	m_packVersion.clear();
	m_rejectReason.clear();

	if (m_stylesDir.isEmpty())
		return;

	const QString packPath = m_stylesDir + QLatin1Char('/') + QLatin1String(kPackFileName);
	m_packPresent = QFile::exists(packPath);
	if (!m_packPresent)
		return;   // 没有磁盘包：全走内置，不算异常

	QFile file(packPath);
	if (!file.open(QIODevice::ReadOnly)) {
		m_packAccepted = false;
		qWarning().noquote() << "[Style] 风格包 pack.json 打不开:" << packPath << file.errorString();
		m_rejectReason = qtTrId("style_pack_unreadable");
		return;
	}

	QJsonParseError parseError{};
	const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &parseError);
	if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
		m_packAccepted = false;
		qWarning().noquote() << "[Style] 风格包 pack.json 不是合法 JSON:" << parseError.errorString()
			<< "offset=" << parseError.offset;
		m_rejectReason = qtTrId("style_pack_invalid_json");
		return;
	}

	const QJsonObject object = doc.object();
	m_packVersion = object.value(QStringLiteral("packVersion")).toString();

	const int abi = object.value(QStringLiteral("uiAbi")).toInt(-1);
	if (abi != ClientInfo::kUiAbi) {
		m_packAccepted = false;
		qWarning().noquote() << "[Style] 风格包 uiAbi 不匹配，包内=" << abi << " 本版本需要=" << ClientInfo::kUiAbi;
		m_rejectReason = qtTrId("style_pack_abi_mismatch");
	}

	if (!m_packAccepted)
		qWarning().noquote() << "[Style] 风格包被拒载，整包回退内置（细节见上）";
}

QString StyleResolver::url(const QString& logicalPath) const
{
	if (logicalPath.isEmpty())
		return QString();

	const auto cached = m_urlCache.constFind(logicalPath);   // 同一路径会被 QML 反复询问（每个 Loader 一次），缓存掉文件系统探测
	if (cached != m_urlCache.constEnd())
		return cached.value();

	QString resolved = builtinUrl(logicalPath);
	if (m_packAccepted && !m_stylesDir.isEmpty()) {
		const QString candidate = m_stylesDir + QLatin1Char('/') + logicalPath;
		if (QFile::exists(candidate))
			resolved = QUrl::fromLocalFile(candidate).toString();
	}

	m_urlCache.insert(logicalPath, resolved);
	return resolved;
}

QString StyleResolver::builtinUrl(const QString& logicalPath)
{
	return QString::fromLatin1(kBuiltinUrl) + logicalPath;
}

bool StyleResolver::reset()
{
	if (m_stylesDir.isEmpty())
		return false;

	// 只删"属于包"的文件：内置树里有的那些 + pack.json。
	// 刻意不删 theme-*.json 与 *.qss —— 它们由 ThemeManager 释放，删了会让控件壳掉样式。
	const int prefixLength = static_cast<int>(qstrlen(kBuiltinDir));
	QDirIterator it(QString::fromLatin1(kBuiltinDir), QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString source = it.next();
		const QString target = m_stylesDir + QLatin1Char('/') + source.mid(prefixLength);
		if (QFile::exists(target) && !QFile::remove(target))
			qWarning().noquote() << "[Style] 重置时删不掉：" << target;
	}
	QFile::remove(m_stylesDir + QLatin1Char('/') + QLatin1String(kPackFileName));

	// 释放基线也清掉：否则下次启动会拿旧基线去比，用户改过的文件会被当成"内置没变"而跳过。
	QFile::remove(m_stylesDir + QLatin1Char('/') + QStringLiteral("release-manifest.json"));

	ensureDefaults();
	inspectPack();
	m_urlCache.clear();
	emit packChanged();
	return true;
}

void StyleResolver::reload()
{
	inspectPack();
	// 换包清理可能移除了旧包覆盖的公共组件。磁盘 QML 的相对 import 不经 url()，
	// 必须在新壳装载前补齐内置副本。拒载的包保持原样。
	if (m_packAccepted && m_packPresent)
		ThemeManager::instance().ensureStylePack(ThemeManager::PackSync::MissingOnly);
	m_urlCache.clear();
	emit packChanged();
}
