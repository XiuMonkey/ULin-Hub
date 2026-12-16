#include "qmlbridge/BrowserBridge.h"

#include "common/shell/PanelBarDockModel.h"

#include <QtGlobal>

BrowserBridge& BrowserBridge::instance()
{
	static BrowserBridge bridge;
	return bridge;
}

BrowserBridge::BrowserBridge(QObject* parent)
	: QObject(parent)
{
}

bool BrowserBridge::isAppView(const QString& url) const
{
	return url.contains(QLatin1String("chrome=0"));
}

void BrowserBridge::persistBlockUrl(const QString& blockId, const QString& url) const
{
	if (blockId.isEmpty() || url.isEmpty())
		return;
	PanelBarDockModel::instance().setBlockUrl(blockId, url);
}

QString BrowserBridge::extractionScript(qreal x, qreal y) const
{
	return QStringLiteral(R"JS((function(){
    const cap = (value, limit) => (typeof value === "string" && value.length > limit)
        ? value.slice(0, limit) : (value || "");
    const el = document.elementFromPoint(%1, %2);
    const sel = window.getSelection() ? window.getSelection().toString() : "";
    function cssPath(node) {
        if (!node || node.nodeType !== 1) return "";
        const parts = [];
        let cur = node;
        while (cur && cur.nodeType === 1 && parts.length < 8) {
            let part = cur.tagName.toLowerCase();
            if (cur.id) { part += "#" + cur.id; parts.unshift(part); break; }
            if (cur.classList && cur.classList.length > 0)
                part += "." + Array.from(cur.classList).slice(0, 3).join(".");
            const parent = cur.parentElement;
            if (parent) part += ":nth-child(" + (Array.from(parent.children).indexOf(cur) + 1) + ")";
            parts.unshift(part);
            cur = parent;
        }
        return parts.join(" > ");
    }
    return {
        url: location.href,
        title: document.title,
        selector: el ? cssPath(el) : "",
        selectedText: sel,
        text: cap(el ? el.innerText : "", 60000),
        html: cap(el ? el.outerHTML : "", 60000),
        pageText: cap(document.body ? document.body.innerText : "", 60000),
        pageHtml: cap(document.documentElement ? document.documentElement.outerHTML : "", 60000)
    };
})())JS").arg(qRound(x)).arg(qRound(y));
}

qreal BrowserBridge::clampZoom(qreal factor) const
{
	return qBound(zoomMin(), factor, zoomMax());
}

qreal BrowserBridge::stepZoom(qreal current, qreal delta) const
{
	return clampZoom(qRound((current + delta) * 10.0) / 10.0);
}
