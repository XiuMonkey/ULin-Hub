#include "common/appearance/TranslationManager.h"
#include "common/settings/ClientSettings.h"
#include "common/util/CommonRegistry.h"
#include "common/util/HostIndex.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLocale>
#include <QTranslator>

#include <algorithm>

namespace
{
	const char* const kFileBase = "ulinhub";  // 翻译文件基名：ulinhub_en.qm / ulinhub_ja.qm
	const char* const kResourcePrefix = ":/ULinHub/translations/";  // 内置包前缀：resources/translations/*.qm 打进 qrc 后在这

	QTranslator* g_translator = nullptr;  // 已安装的 translator（切换时先卸旧的）
	QString g_activeCode;  // 生效中的语言代码（已解析过“跟随系统”）

	// 装一个 .qm：外部 translations/ 优先（可覆盖），失败退回 qrc 内置包（与样式同策略）；
	// 返回实际来源（"external"/"builtin"），都没装上返回空串
	QString installFrom(const QString& fileBase, const QString& dir)
	{
		auto* translator = new QTranslator(QCoreApplication::instance());

		QString origin;
		if (translator->load(fileBase, dir))
			origin = QStringLiteral("external");
		else if (translator->load(QString::fromLatin1(kResourcePrefix) + fileBase))
			origin = QStringLiteral("builtin");

		if (origin.isEmpty()) {
			delete translator;
			return QString();
		}

		if (g_translator) {
			QCoreApplication::removeTranslator(g_translator);
			g_translator->deleteLater();
		}
		g_translator = translator;
		QCoreApplication::installTranslator(g_translator);
		return origin;
	}

	void uninstall()   // 卸掉当前 translator（回到源语言代码里的原文）
	{
		if (!g_translator)
			return;

		QCoreApplication::removeTranslator(g_translator);
		g_translator->deleteLater();
		g_translator = nullptr;
	}

	void releaseBuiltinPack(const QString& fileBase, const QString& dir)   // 把内置语言包释放到外部目录，让用户能直接改它；旧于 exe 的外部包会被刷新，用户改过且更新的包保留
	{
		const QString target = QDir(dir).filePath(fileBase + QStringLiteral(".qm"));

		// 外部语言包可覆盖内置包；但它是旧版释放出来的、比 exe 还旧时必须刷新，
		// 否则改了 .ts / 重新编了 .qm，用户端仍永远读旧文案。
		const QFileInfo targetInfo(target);
		if (targetInfo.exists()
			&& targetInfo.lastModified() >= QFileInfo(QCoreApplication::applicationFilePath()).lastModified())
			return;

		QFile res(QString::fromLatin1(kResourcePrefix) + fileBase + QStringLiteral(".qm"));
		if (!res.open(QIODevice::ReadOnly)) {
			qWarning().noquote() << QStringLiteral("[Translation] builtin pack missing from resources:")
				<< fileBase;
			return;
		}

		const QByteArray data = res.readAll();
		res.close();

		QDir().mkpath(dir);
		QFile out(target);
		if (out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
			out.write(data);
			out.close();
			qInfo().noquote() << "[Translation] released builtin language pack:" << target;
		}
		else {
			qWarning().noquote() << "[Translation] cannot write language pack:" << target;
		}
	}

	const char* const kBuiltinPacks[] = { "ulinhub_zh_CN", "ulinhub_en" };  // 随程序内置的语言包基名（必须与 resources/ulinhub.qrc 里的条目一致）

	void releaseBuiltinPacks(const QString& dir)   // 释放全部内置语言包：内置保底，外部可覆盖（已存在的文件不动）
	{
		for (const char* base : kBuiltinPacks)
			releaseBuiltinPack(QString::fromLatin1(base), dir);
	}

	// 目标语言代码：显式指定优先，否则退到系统语言。
	QString resolvedCodeFor(const QString& languageCode, const QString& systemCode)
	{
		if (!languageCode.isEmpty())
			return languageCode;
		return systemCode.isEmpty() ? Translation::defaultLanguageCode() : systemCode;
	}
}

TranslationNotifier::TranslationNotifier(QObject* parent)
	: QObject(parent)
{
}

TranslationNotifier& TranslationNotifier::instance()
{
	static TranslationNotifier notifier;
	return notifier;
}

void TranslationNotifier::notifyLanguageChanged()
{
	emit languageChanged();
}

QString TranslationNotifier::ExternalLanguage()
{
	return Translation::savedLanguageCode();
}

QStringList TranslationNotifier::ExternalLanguageCodes()
{
	return Translation::languageCodes();
}

QString TranslationNotifier::ExternalLanguageName(const QString& code)
{
	return Translation::languageName(code);
}

// 顺序与 Settings.cpp 里那条一模一样：先落盘再 apply（apply 失败时设置里留的是用户的选择，界面按"语言包缺失"
// 提示 —— 与宿主同样的语义，不在这里偷偷回滚）。
bool TranslationNotifier::ExternalSetLanguage(const QString& code)
{
	Translation::setSavedLanguageCode(code);
	return Translation::apply(code);
}

namespace Translation
{
	QString savedLanguageCode()
	{
		return AppearanceSetting::languageCode();  // 语言存运行目录的 ClientSetting/AppearanceSetting.json（不是注册表）
	}

	void setSavedLanguageCode(const QString& code)
	{
		AppearanceSetting::setLanguageCode(code);
	}

	QString translationsDir()
	{
		return QCoreApplication::applicationDirPath() + QStringLiteral("/resources/translations");
	}

	QString translationFileBase(const QString& languageCode)
	{
		if (languageCode.isEmpty())
			return QString();

		return QString::fromLatin1(kFileBase) + QLatin1Char('_') + languageCode;
	}

	bool isDefaultLanguage(const QString& languageCode)
	{
		if (languageCode.isEmpty())
			return true;  // 没指定 = 默认语言

		return QLocale(languageCode).language() == QLocale::Chinese;   // 中文的任意变体（zh / zh_CN / zh_TW）都归入默认语言这一槽；只影响语言列表去重，不代表中文"不需要语言包"
	}

	QVector<LanguageInfo> parseAvailableLanguages(const QStringList& fileNames)
	{
		QVector<LanguageInfo> languages;
		QStringList seen;
		const QString prefix = QString::fromLatin1(kFileBase) + QLatin1Char('_');

		for (const QString& fileName : fileNames) {
			if (!fileName.endsWith(QLatin1String(".qm"), Qt::CaseInsensitive))
				continue;
			if (!fileName.startsWith(prefix, Qt::CaseInsensitive))
				continue;

			const QString code = QFileInfo(fileName).completeBaseName().mid(prefix.size());
			if (code.isEmpty() || seen.contains(code, Qt::CaseInsensitive))
				continue;

			seen.append(code);

			LanguageInfo info;
			info.code = code;
			info.name = QLocale(code).nativeLanguageName();  // 展示名用该语言自己的写法：English / 日本語 / Français
			if (info.name.isEmpty())
				info.name = code;
			languages.append(info);
		}

		std::sort(languages.begin(), languages.end(),
			[](const LanguageInfo& a, const LanguageInfo& b) { return a.name < b.name; });
		return languages;
	}

	QVector<LanguageInfo> availableLanguages()
	{
		QVector<LanguageInfo> languages;

		LanguageInfo fallback;  // 默认语言（中文）永远可选：qrc 内置包保底，外部包删了会自动释放回来
		fallback.code = defaultLanguageCode();
		fallback.name = QLocale(fallback.code).nativeLanguageName();
		if (fallback.name.isEmpty())   // Qt 取不到该语言的本地名时的兜底显示名
			fallback.name = QStringLiteral("中文");
		languages.append(fallback);

		// 候选语言 = qrc 内置包 ∪ 外部 translations/ 里的 .qm。内置包必须一起算：它们是本次 init()
		// 刚释放到外部目录的，而 Windows 的目录项更新有延迟，只扫外部会"首启缺英文、重启才出现"。
		QStringList candidates;
		for (const char* base : kBuiltinPacks) {
			const QString name = QString::fromLatin1(base) + QStringLiteral(".qm");
			if (QFile::exists(QString::fromLatin1(kResourcePrefix) + name))
				candidates.append(name);
		}
		candidates += QDir(translationsDir()).entryList(QDir::Files, QDir::Name);

		const QVector<LanguageInfo> found = parseAvailableLanguages(candidates);

		for (const LanguageInfo& info : found) {
			if (isDefaultLanguage(info.code))
				continue;  // 中文变体归入上面那一槽，不单列
			languages.append(info);
		}

		return languages;
	}

	QStringList languageCodes()
	{
		QStringList codes;
		for (const LanguageInfo& language : availableLanguages())
			codes.append(language.code);
		return codes;
	}

	QString languageName(const QString& code)
	{
		for (const LanguageInfo& language : availableLanguages()) {
			if (language.code == code)
				return language.name;
		}
		return QString();
	}

	void init()
	{
		const QString systemCode = QLocale::system().name();
		const QString wanted = resolvedCodeFor(savedLanguageCode(), systemCode);

		g_activeCode = wanted;

		// 登记进全局注册表：插件按 kTranslationNotifier 取到本单例，转成 VirtualTranslation* 读/改语言。
		// 必须排在下面那些 return 之前（默认语言那条分支会提前返回）。
		CommonRegistry::instance().AddToRegistry(DshHostIndex::kTranslationNotifier,
			&TranslationNotifier::instance());

		const QString dir = translationsDir();
		QDir().mkpath(dir);

		releaseBuiltinPack(translationFileBase(defaultLanguageCode()), dir);

		if (isDefaultLanguage(wanted)) {
			// 默认语言（中文）同样依赖语言包（文案只存在于数据文件里，改文案不必重编译）；兜底是 key
			// 本身（qtTrId 对未知 id 原样返回）而非中文原文，所以内置包缺失会让界面露出 topbar_settings 这类代号
			const QString origin = installFrom(translationFileBase(wanted), dir);
			if (origin.isEmpty()) {
				qWarning().noquote() << QStringLiteral("[Translation] default pack for")
					<< wanted << QStringLiteral("unavailable -> UI will show raw ids");
			}
			return;
		}

		const QString fileBase = translationFileBase(wanted);
		const QString origin = installFrom(fileBase, dir);
		if (!origin.isEmpty())
			return;

		qInfo().noquote() << QStringLiteral("[Translation] no language pack for")   // 缺对应语言包：退回默认语言包（再退回 key）
			<< wanted << QStringLiteral("under") << dir
			<< QStringLiteral("-> falling back to the default language");
		g_activeCode = defaultLanguageCode();
		uninstall();
		installFrom(translationFileBase(defaultLanguageCode()), dir);
	}

	bool apply(const QString& languageCode)
	{
		const QString systemCode = QLocale::system().name();
		const QString wanted = resolvedCodeFor(languageCode, systemCode);

		const QString dir = translationsDir();   // 控件文本快照随 ui/TranslationUi.cpp 一起去掉，QML 侧切语言后文案由绑定自动重取
		QDir().mkpath(dir);
		releaseBuiltinPacks(dir);

		const QString origin = installFrom(translationFileBase(wanted), dir);   // 源语言与其它语言走同一条路径：能装上语言包就用它，装不上就退回代码原文
		const bool switched = !origin.isEmpty();

		if (!switched) {
			qWarning().noquote() << QStringLiteral("[Translation] language pack not found for")
				<< wanted << QStringLiteral("under") << dir
				<< QStringLiteral("-> falling back to the default language");
			uninstall();
			installFrom(translationFileBase(defaultLanguageCode()), dir);
		}

		const QString active = switched ? wanted : defaultLanguageCode();
		const bool changed = (active != g_activeCode);
		g_activeCode = active;

		// 装/卸 translator 时 Qt 会给所有控件发 LanguageChange，接了 changeEvent 的会自己刷新

		TranslationNotifier::instance().notifyLanguageChanged();   // 再通知一次非控件对象（重复刷新是幂等的，代价很小）

		return changed;
	}
}
