#pragma once

// QML 暴露面：浏览器面板的页面提取脚本、应用视图判定、地址持久化与缩放范围。
// 这里只接线；块 URL 的存储仍在 common/shell/PanelBarDockModel。

#include <QObject>
#include <QString>

class BrowserBridge : public QObject
{
	Q_OBJECT
	Q_PROPERTY(qreal zoomMin READ zoomMin CONSTANT)
	Q_PROPERTY(qreal zoomMax READ zoomMax CONSTANT)

public:
	static BrowserBridge& instance();

	qreal zoomMin() const { return 0.25; }
	qreal zoomMax() const { return 3.0; }

	Q_INVOKABLE bool isAppView(const QString& url) const;
	Q_INVOKABLE void persistBlockUrl(const QString& blockId, const QString& url) const;
	Q_INVOKABLE QString extractionScript(qreal x, qreal y) const;
	Q_INVOKABLE qreal clampZoom(qreal factor) const;
	Q_INVOKABLE qreal stepZoom(qreal current, qreal delta) const;

private:
	explicit BrowserBridge(QObject* parent = nullptr);
	BrowserBridge(const BrowserBridge&) = delete;
	BrowserBridge& operator=(const BrowserBridge&) = delete;
};
