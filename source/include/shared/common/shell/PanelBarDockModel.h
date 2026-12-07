#pragma once

// 面板坞块列表的领域模型（QAbstractListModel、无 QML 依赖）：增删/同类编号/活动索引收敛/关光回主界面。
// 块按打开顺序追加、关块不重排标题；close 仅在索引越界时收敛；QML 只按 viewFor 给出的值装机，不写 kind 字符串。

#include <QAbstractListModel>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVector>

class PanelBarDockModel : public QAbstractListModel
{
	Q_OBJECT
		Q_PROPERTY(int count READ rowCount NOTIFY countChanged)
		Q_PROPERTY(int activeIndex READ activeIndex NOTIFY activeIndexChanged)
		Q_PROPERTY(bool homeVisible READ homeVisible NOTIFY homeVisibleChanged)

		// 当前块：QML 的内容路由（Loader.sourceComponent）就认这三个 + 下面那组视图值。
		// ⚠️ 不能让 QML 自己写 `dock.at(activeIndex)` 建绑定：JS 函数调用是**一次性求值**，
		//  QML 追踪不到"模型行变了"，关掉活动块前面那块时路由会停在旧块上（内容与页签不一致）。
		Q_PROPERTY(QString activeKind READ activeKind NOTIFY activeChanged)
		Q_PROPERTY(QString activeTitle READ activeTitle NOTIFY activeChanged)

		// 活动块的**稳定 id**（块一旦开出来就不再变；索引会随关块前移，id 不会）。
		// 终端块用它当会话 key（Terminal.session(blockId)）：索引当 key 会在关掉前面那块时串台。
		Q_PROPERTY(QString activeBlockId READ activeBlockId NOTIFY activeChanged)

		// 当前块的内容视图 = `kind → 视图` 的映射结果（viewFor），QML 只按这组值装机：
		//  · activeViewPath 视图的逻辑路径（QML 侧过 Style.url，<exe>/ui/ 同名文件优先）；
		//  空 = 这个块没有视图，显示 activeViewDetail 的文案
		//  · activeViewBlockScoped 视图要拿到当前块的稳定 id（终端：切同类块时宿主不重建 item，
		//  靠它把新块推给面板）
		//  · activeViewDetail 没有视图时的说明（未接入 / 缺运行时依赖）
		Q_PROPERTY(QString activeViewPath READ activeViewPath NOTIFY activeViewChanged)
		Q_PROPERTY(bool activeViewBlockScoped READ activeViewBlockScoped NOTIFY activeViewChanged)
		Q_PROPERTY(QString activeViewDetail READ activeViewDetail NOTIFY activeViewChanged)

		// 活动块的**初始地址**（扩展面板用，见 openUrl）：空 = 这个块没有预设地址（用户自己开的
		// 浏览器块就是空，面板照旧显示"输入网址"的空态）。视图侧调用方是 WebBrowserPanel.startUrl。
		Q_PROPERTY(QString activeViewUrl READ activeViewUrl NOTIFY activeViewChanged)

	Q_PROPERTY(QVariantList launcherItems READ launcherItems NOTIFY launcherItemsChanged)  // 启动器目录（三种块的中文名与说明只有这一份，QML 不再拼）

	Q_PROPERTY(QStringList detachedBlocks READ detachedBlocks NOTIFY detachedBlocksChanged)  // 已脱离为独立窗口的块 id 列表（它们暂时不在面板栏标签条里）。

public:
	enum Role
	{
		KindRole = Qt::UserRole + 1,   // "terminal" | "browser" | "files" | "pluginUi"
		TitleRole,
		BlockIdRole                    // 稳定 id（"blk-1"…）；见 activeBlockId
	};

	struct ViewSpec  // 视图表的一行：逻辑路径（空 = 没有视图，看 detail）+ 要不要当前块 + 兜底文案
	{
		QString path;
		bool blockScoped = false;
		QString detail;
	};

	static PanelBarDockModel& instance();   // 程序级唯一实例；刻意不析构 —— QML 单例注册要求它活过引擎

	static QString kindLabel(const QString& kind);   // kind 的中文名；未知 kind 兜底成"文件浏览"

	// `kind → 视图` 的映射表。webEngineAvailable 参与解析：缺 WebEngine 时浏览器/终端降级成说明页。
	static ViewSpec viewFor(const QString& kind, bool webEngineAvailable);

	int activeIndex() const { return m_activeIndex; }
	bool homeVisible() const { return m_homeVisible; }
	QString activeKind() const;
	QString activeTitle() const;
	QString activeBlockId() const;
	QString activeViewPath() const;
	bool activeViewBlockScoped() const;
	QString activeViewDetail() const;
	QString activeViewUrl() const;
	QVariantList launcherItems() const;

	// 扩展登记自己的启动器行（宿主不预置任何插件专属入口）：kind 由扩展决定，
	// 点开等价于 open(kind)，视图由 kind 决定（如 pluginData → 宿主的空壳面板）。
	void registerLauncher(const QString& kind, const QString& label, const QString& hint);
	void unregisterLauncher(const QString& kind);

	// 宿主能力：本构建带不带 Qt WebEngine（vcxproj 的 webenginequick + main.cpp 的
	// QtWebEngineQuick::initialize，缺一都会在运行期崩而不是报错）。由 main.cpp 启动时注入。
	// 默认 false 是安全侧：忘了注入只会看到说明页，不会崩。
	bool webEngineAvailable() const { return m_webEngineAvailable; }
	void setWebEngineAvailable(bool available);

	void open(const QString& kind);  // 开一个块：追加 + 激活 + 离开主界面

	// 开一个**带初始地址的浏览器块**：与 open("browser") 走同一条路径（同类编号 / 追加即激活 /
	// 离开主界面），只多记一个初始地址并**返回它的稳定 id**（"blk-N"；url 为空则拒绝，返回空串）。
	// 调用方拿 id 就能用 closeBlock 关它 —— 谁开的谁记 id，模型不记"是谁开的"。
	QString openUrl(const QString& url, const QString& title);

	void setBlockUrl(const QString& blockId, const QString& url);  // 保存网页块当前地址（脱离/回附、切块后重新实例化时恢复原页面）。

	bool closeBlock(const QString& blockId);  // 按稳定 id 关一块（不存在/已关 = 什么都不做，返回 false）。与 close(index) 同一条收敛逻辑。

	QStringList blockIds() const;  // 当前所有块的稳定 id（按打开顺序）。给"我这块还开着吗"这类判断用。

	bool detachBlock(const QString& blockId);  // 单块脱离/回附：脱离后从面板栏标签条移除，blockInfo 仍可拿到视图路由给独立窗口。
	bool attachBlock(const QString& blockId);

	bool discardDetachedBlock(const QString& blockId);  // 关闭独立块窗口：丢弃已脱离的块，不回附面板栏。
	QVariantMap blockInfo(const QString& blockId) const;
	QStringList detachedBlocks() const;

	void close(int index);  // 关第 index 个块（越界忽略）；关光了回主界面，活动索引收敛到有效值

	void activate(int index);  // 切换到第 index 个块（越界忽略；切换同时离开主界面）

	void moveBlock(int from, int to);  // 拖动页签重排：from/to 都是当前行索引；活动块按稳定 id 跟随，不因换位丢失选中。

	void showHome();  // ⌂ 主界面：只切显示，块保留

	int rowCount(const QModelIndex& parent = QModelIndex()) const override;
	QVariant data(const QModelIndex& index, int role) const override;
	QHash<int, QByteArray> roleNames() const override;

signals:
	void countChanged();
	void activeIndexChanged();
	void homeVisibleChanged();
	void activeChanged();
	void activeViewChanged();
	void launcherItemsChanged();
	void detachedBlocksChanged();

private:
	struct Block
	{
		QString kind;
		QString title;
		QString id;    // 稳定 id（见 activeBlockId）；只增不重用
		QString url;   // 初始地址（openUrl 写进来的）；用户自己开的块为空（见 activeViewUrl）
	};

	explicit PanelBarDockModel(QObject* parent = nullptr);

	void setActiveIndex(int index);
	void setHomeVisible(bool visible);

	// open 与 openUrl 的共同路径：同类编号 → 追加 → 激活 → 离开主界面。
	// customTitle 非空则用它当块名（扩展面板），否则 kindLabel(kind) + " N"。
	QString appendBlock(const QString& kind, const QString& url, const QString& customTitle);

	QVariantList m_extraLaunchers;      // 扩展登记的启动器行
	QVector<Block> m_blocks;
	QVector<Block> m_detachedBlocks;
	int m_activeIndex = -1;   // -1 = 没有活动块
	bool m_homeVisible = true;           // 开局是主界面（启动器）
	bool m_webEngineAvailable = false;   // 宿主能力，见 setWebEngineAvailable
	int m_nextBlockSeq = 1;              // 稳定 id 的自增号
};
