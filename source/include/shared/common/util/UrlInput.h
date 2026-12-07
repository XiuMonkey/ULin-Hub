#pragma once

#include <QString>

// 地址栏输入规范化（QML 经 UrlInputBridge 转调）：去空白；带 scheme 原样返回；含点补 https://；其余拼 Bing 搜索词。
QString normalizeUrlInput(const QString& raw);
