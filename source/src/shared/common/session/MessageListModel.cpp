// 见 MessageListModel.h：会话消息列表模型。

#include "common/session/MessageListModel.h"

#include "common/util/Format.h"

#include "common/util/MarkdownSegmenter.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>
#include <QtMath>

namespace
{
	// 高频日志开关：会话重建/流式时每秒可打几万行，默认关；排查时设 ULIN_CHAT_TRACE=1。
	bool chatTraceEnabled()
	{
		static const bool enabled = qEnvironmentVariableIsSet("ULIN_CHAT_TRACE");
		return enabled;
	}

	QString textDigest(const QString& text)
	{
		return QString::fromLatin1(QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha1).toHex().left(12));
	}
	QString normalizedForDedup(const QString& text)
	{
		return text.simplified();
	}

	// 过程思考有时会把同一段带不同空白的快照重复追加。只对 thinking 做
	// “相邻重复段落”折叠，不能动最终 reply，否则会改用户可见正文。
	QString dedupeThinkingParagraphs(const QString& text)
	{
		if (text.trimmed().isEmpty())
			return text;
		const QStringList parts = text.split(QRegularExpression(QStringLiteral("\\n\\s*\\n")), Qt::KeepEmptyParts);
		QStringList out;
		QString previous;
		for (const QString& part : parts) {
			const QString normalized = normalizedForDedup(part);
			if (!normalized.isEmpty() && normalized == previous)
				continue;
			out.append(part);
			if (!normalized.isEmpty())
				previous = normalized;
		}
		return out.join(QStringLiteral("\n\n"));
	}

	QString kindName(int kind)
	{
		switch (kind) {
		case MessageListModel::User:
			return QStringLiteral("user");
		case MessageListModel::System:
			return QStringLiteral("system");
		default:
			return QStringLiteral("agent");
		}
	}

	QString removeTrailingWhitespace(QString text)
	{
		while (!text.isEmpty() && text.at(text.size() - 1).isSpace())
			text.chop(1);
		return text;
	}

	QString formatCompactNumber(double number)
	{
		const qint64 value = qMax<qint64>(0, qRound64(number));
		auto withUnit = [value](double unit, const char* suffix) {
			QString text = QString::number(value / unit, 'f', 1);
			if (text.endsWith(QLatin1String(".0")))
				text.chop(2);
			return text + QLatin1String(suffix);
		};
		if (value >= 1000000000LL)
			return withUnit(1000000000.0, "B");
		if (value >= 1000000LL)
			return withUnit(1000000.0, "M");
		if (value >= 1000LL)
			return withUnit(1000.0, "k");
		return QString::number(value);
	}

	QString formatFullNumber(double number)
	{
		const qint64 value = qMax<qint64>(0, qRound64(number));
		const QString digits = QString::number(value);
		QString out;
		for (int i = 0; i < digits.size(); ++i) {
			if (i > 0 && (digits.size() - i) % 3 == 0)
				out += QLatin1Char(',');
			out += digits.at(i);
		}
		return out;
	}

	double usageNumber(const QJsonObject& usage, const QString& key)
	{
		return qMax(0.0, usage.value(key).toDouble(0));
	}

	QString firstLine(const QString& text)
	{
		if (text.isEmpty())
			return QString();
		const int newline = text.indexOf(QLatin1Char('\n'));
		return newline == -1 ? text : text.left(newline);
	}

	QString latestParagraphFirstLine(const QString& text)
	{
		if (text.isEmpty())
			return QString();
		const QRegularExpression separator(QStringLiteral("\\r?\\n(?:[\\t ]*\\r?\\n)+"));
		QString summary;
		int paragraphStart = 0;
		auto it = separator.globalMatch(text);
		while (true) {
			const QRegularExpressionMatch match = it.hasNext() ? it.next() : QRegularExpressionMatch();
			const int paragraphEnd = match.hasMatch() ? match.capturedStart() : text.size();
			const QString chunk = text.mid(paragraphStart, paragraphEnd - paragraphStart);
			const int newline = chunk.indexOf(QLatin1Char('\n'));
			if (newline != -1) {
				const QString candidate = chunk.left(newline).trimmed();
				if (!candidate.isEmpty())
					summary = candidate;
			}
			if (!match.hasMatch())
				return summary;
			paragraphStart = match.capturedStart() + match.capturedLength();
		}
	}

	QString thinkingSummary(const QString& text, bool running)
	{
		QString line = running ? latestParagraphFirstLine(text) : firstLine(text);
		line.remove(QStringLiteral("**"));
		return line;
	}

	QString toolArgsSummary(const QString& text)
	{
		if (text.isEmpty())
			return QString();
		static const QString marker = QStringLiteral("\n\n--- 结果 ---\n");
		const int cut = text.indexOf(marker);
		QString args = (cut == -1 ? text : text.left(cut)).trimmed();
		if (args.startsWith(QLatin1Char('{')))
			args.remove(0, 1);
		if (args.endsWith(QLatin1Char('}')))
			args.chop(1);
		return args.simplified();
	}
}

MessageListModel::MessageListModel(QObject* parent)
	: QAbstractListModel(parent)
{
}

QVariantList MessageListModel::turnMarkers() const
{
	QVariantList markers;
	for (int row = 0; row < m_rows.size(); ++row) {
		const Row& message = m_rows.at(row);
		if (message.kind != User)
			continue;
		QVariantMap marker;
		marker.insert(QStringLiteral("row"), row);
		const QString preview = message.text.left(320).simplified();
		marker.insert(QStringLiteral("preview"), preview.isEmpty()
			? QStringLiteral("图片消息") : preview.left(160));
		markers.append(marker);
	}
	return markers;
}

// 悬停时才读取这一轮的答复，跳过思考、工具和系统消息。
QString MessageListModel::turnReplyPreview(int userRow) const
{
	if (userRow < 0 || userRow >= m_rows.size() || m_rows.at(userRow).kind != User)
		return {};
	QString excerpt;
	for (int i = userRow + 1; i < m_rows.size() && m_rows.at(i).kind != User; ++i) {
		const Row& row = m_rows.at(i);
		if (row.kind != Agent)
			continue;
		for (const Segment& part : row.segments) {
			if (part.type == QLatin1String("reply") && !part.text.isEmpty())
				excerpt = part.text.left(320);
		}
		if (!row.replyTail.isEmpty())
			excerpt = row.replyTail.left(320);
	}
	return excerpt.simplified();
}

void MessageListModel::beginBatchRebuild()
{
	beginResetModel();
	m_rows.clear();
	m_batchRebuild = true;
}

void MessageListModel::endBatchRebuild()
{
	m_batchRebuild = false;
	endResetModel();
	emit countChanged();
}

void MessageListModel::clear()
{
	beginResetModel();
	m_rows.clear();
	m_capturedTail.clear();
	endResetModel();
	emit countChanged();
}

void MessageListModel::removeFirstRows(int count)
{
	if (count <= 0 || m_rows.isEmpty())
		return;
	count = qMin(count, m_rows.size());
	if (m_batchRebuild) {
		m_rows.remove(0, count);
		return;
	}
	beginRemoveRows(QModelIndex(), 0, count - 1);
	m_rows.remove(0, count);
	endRemoveRows();
	emit countChanged();
}

int MessageListModel::captureTailRows(int firstRow)
{
	m_capturedTail.clear();
	if (firstRow < 0 || firstRow >= m_rows.size())
		return 0;
	m_capturedTail = m_rows.mid(firstRow);
	return m_capturedTail.size();
}

int MessageListModel::appendCapturedTailRows()
{
	if (m_capturedTail.isEmpty())
		return -1;
	const int first = m_rows.size();
	if (m_batchRebuild) {
		m_rows += m_capturedTail;
		m_capturedTail.clear();
		return first;
	}
	beginInsertRows(QModelIndex(), first, first + m_capturedTail.size() - 1);
	m_rows += m_capturedTail;
	m_capturedTail.clear();
	endInsertRows();
	emit countChanged();
	return first;
}

void MessageListModel::clearCapturedTailRows()
{
	m_capturedTail.clear();
}

int MessageListModel::lastUserRow() const
{
	for (int row = m_rows.size() - 1; row >= 0; --row) {
		if (m_rows.at(row).kind == User)
			return row;
	}
	return -1;
}

bool MessageListModel::lastRowIsUser(const QString& text, const QVector<ImageRef>& images) const
{
	if (m_rows.isEmpty())
		return false;
	const Row& last = m_rows.last();
	if (last.kind != User || last.text != text || last.images.size() != images.size())
		return false;
	for (int i = 0; i < images.size(); ++i) {
		if (last.images.at(i).attachmentId != images.at(i).attachmentId
			|| last.images.at(i).mediaType != images.at(i).mediaType)
			return false;
	}
	return true;
}

bool MessageListModel::containsUser(const QString& text) const
{
	const QString wanted = text.trimmed();
	if (wanted.isEmpty())
		return false;
	for (const Row& row : m_rows) {
		if (row.kind == User && row.text.trimmed() == wanted)
			return true;
	}
	return false;
}

int MessageListModel::appendUserWithImages(const QString& text, const QVector<ImageRef>& images)
{
	const int row = appendRow(User, text);
	if (row >= 0 && row < m_rows.size()) {
		m_rows[row].images = images;   // 图片引用在插入后才写回，需补发一次 ImagesRole，否则 QML delegate 首次读到的是空数组
		if (!images.isEmpty()) {
			const QModelIndex idx = index(row, 0);
			emit dataChanged(idx, idx, { ImagesRole });
		}
	}
	return row;
}

int MessageListModel::appendUser(const QString& text) { return appendRow(User, text); }
int MessageListModel::appendSystem(const QString& text) { return appendRow(System, text); }
int MessageListModel::appendAgent() { return appendRow(Agent, QString()); }

void MessageListModel::appendDeliverables(int row, const QVector<DeliverableRef>& files)
{
	if (row < 0 || row >= m_rows.size() || files.isEmpty())
		return;
	Row& target = m_rows[row];
	bool changed = false;
	for (const DeliverableRef& file : files) {
		if (file.path.trimmed().isEmpty())
			continue;
		bool found = false;
		for (DeliverableRef& existing : target.deliverables) {
			if (existing.path == file.path) {
				if (!file.description.isEmpty() && existing.description != file.description) {
					existing.description = file.description;
					changed = true;
				}
				found = true;
				break;
			}
		}
		if (!found) {
			target.deliverables.append(file);
			changed = true;
		}
	}
	if (changed && !m_batchRebuild) {
		const QModelIndex idx = index(row, 0);
		emit dataChanged(idx, idx, { DeliverablesRole });
	}
}

void MessageListModel::addUsage(int row, const QJsonObject& usage)
{
	if (row < 0 || row >= m_rows.size() || usage.isEmpty())
		return;

	auto addNumber = [&usage](QJsonObject& target, const QString& targetKey, const QStringList& sourceKeys) {
		double value = target.value(targetKey).toDouble(0);
		for (const QString& key : sourceKeys) {
			if (usage.contains(key)) {
				value += usage.value(key).toDouble(0);
				break;
			}
		}
		if (value != 0 || !target.contains(targetKey))
			target.insert(targetKey, value);
	};

	Row& target = m_rows[row];
	QJsonObject merged = target.usage;
	addNumber(merged, QStringLiteral("inputTokens"), { QStringLiteral("inputTokens"), QStringLiteral("promptTokens") });
	addNumber(merged, QStringLiteral("outputTokens"), { QStringLiteral("outputTokens"), QStringLiteral("completionTokens") });
	addNumber(merged, QStringLiteral("cacheReadTokens"), { QStringLiteral("cacheReadTokens"), QStringLiteral("cacheReadInputTokens") });
	addNumber(merged, QStringLiteral("cacheWriteTokens"), { QStringLiteral("cacheWriteTokens"), QStringLiteral("cacheWriteInputTokens") });
	addNumber(merged, QStringLiteral("reasoningTokens"), { QStringLiteral("reasoningTokens") });
	addNumber(merged, QStringLiteral("totalTokens"), { QStringLiteral("totalTokens"), QStringLiteral("total") });

	if (!merged.contains(QStringLiteral("totalTokens"))) {
		const double input = merged.value(QStringLiteral("inputTokens")).toDouble(0)
			+ merged.value(QStringLiteral("cacheReadTokens")).toDouble(0)
			+ merged.value(QStringLiteral("cacheWriteTokens")).toDouble(0);
		merged.insert(QStringLiteral("totalTokens"), input + merged.value(QStringLiteral("outputTokens")).toDouble(0));
	}

	target.usage = merged;
	if (!m_batchRebuild) {
		const QModelIndex idx = index(row, 0);
		emit dataChanged(idx, idx, { UsageRole, UsageSummaryTextRole, HasUsageRole, UsageRowsRole });
	}
}

void MessageListModel::addDurationMs(int row, qint64 ms)
{
	if (row < 0 || row >= m_rows.size() || ms <= 0)
		return;
	Row& target = m_rows[row];
	target.durationMs += ms;
	if (!m_batchRebuild) {
		const QModelIndex idx = index(row, 0);
		emit dataChanged(idx, idx, { DurationTextRole });
	}
}

// 上面三个的公共动作：占行号 → beginInsertRows → 追加 → endInsertRows → 报数
int MessageListModel::appendRow(int kind, const QString& text)
{
	const int row = m_rows.size();
	if (m_batchRebuild) {
		Row entry;
		entry.kind = kind;
		entry.text = text;
		m_rows.append(entry);
		return row;
	}

	beginInsertRows(QModelIndex(), row, row);
	Row entry;
	entry.kind = kind;
	entry.text = text;
	m_rows.append(entry);
	endInsertRows();
	emit countChanged();
	return row;
}

void MessageListModel::appendChunk(int row, const QString& type, const QString& text, const QString& toolName)
{
	if (row < 0 || row >= m_rows.size() || text.isEmpty())
		return;

	Row& entry = m_rows[row];
	if (chatTraceEnabled())
		qDebug().noquote() << "[ChatChunk] in"
		<< "row=" << row << "type=" << type
		<< "len=" << text.size() << textDigest(text)
		<< "streaming=" << entry.streaming
		<< "segments=" << entry.segments.size()
		<< "replyTail=" << entry.replyTail.size();

	// 只有"最终 reply"走增量尾：流式期间只发 ReplyTailRole，稳定段与过程组一个都不重建。
	// 占位段放在末尾是因为它确实是当前最新的段；AgentBubble 始终按 segments 原序渲染，不做重排。
	if (entry.streaming && type == QLatin1String("reply")) {
		appendReplyTail(row, text);
		return;
	}

	// 任何非 reply 内容到来都说明当前正文段落已经结束：先把尾文本落回稳定段（同时清掉 QML 的流式尾），
	// 再走下面的既有追加逻辑。
	commitReplyTail(row, true);

	QString incoming = text;
	if (type == QLatin1String("thinking"))
		incoming = dedupeThinkingParagraphs(text);
	const QString incomingNorm = normalizedForDedup(incoming);

	// 重连/历史回放时，同一个 thinking/reply 快照可能隔着工具或正文再次出现。
	// 只比较“最近一段同类型”会漏掉这种跨段重复，导致同一个分析出现两个过程组。
	// thinking/reply 的重复直接丢弃；空白差异也按同一段处理。
	if (type == QLatin1String("thinking") || type == QLatin1String("reply")) {
		for (const Segment& existing : entry.segments) {
			if (existing.type == type
					&& (existing.text == incoming
						|| normalizedForDedup(existing.text) == incomingNorm)) {
				if (chatTraceEnabled())
					qDebug().noquote() << "[ChatChunk] drop-exact"
					<< "row=" << row << "type=" << type << textDigest(incoming);
				return;
			}
		}
	}

	// 引擎的 assistant/message 有时是整段快照而不是增量（同一 turn 的工具前后会重复发）。
	// 若本次文本与同类上一段相同/是其前缀，跳过；若是它的累积版本，直接替换，避免正文重复两遍。
	for (int i = entry.segments.size() - 1; i >= 0; --i) {
		Segment& previous = entry.segments[i];
		if (previous.type != type) {
			// 工具调用是完整事件；中间夹了思考/正文就是另一次调用，不能跨段去重。
			if (type == QLatin1String("toolCall"))
				break;
			continue;
		}
		if (type == QLatin1String("toolCall") && previous.toolName != toolName)
			continue;
		const QString previousNorm = normalizedForDedup(previous.text);
		if (previous.text == incoming || previousNorm == incomingNorm
				|| previousNorm.startsWith(incomingNorm)) {
			if (chatTraceEnabled())
				qDebug().noquote() << "[ChatChunk] drop-prefix"
				<< "row=" << row << "type=" << type << textDigest(incoming)
				<< "prev=" << previous.text.size() << textDigest(previous.text);
			return;
		}
		if (incomingNorm.startsWith(previousNorm)) {
			if (chatTraceEnabled())
				qDebug().noquote() << "[ChatChunk] replace-grow"
				<< "row=" << row << "type=" << type
				<< "prev=" << previous.text.size() << "next=" << incoming.size();
			previous.text = type == QLatin1String("thinking")
				? dedupeThinkingParagraphs(incoming) : incoming;
			previous.partsReady = false;
			touchRow(row);
			return;
		}
		break;   // 只看最近一段同类型；中间隔了工具卡时，新回复本来就该新开段
	}

	// 与上一段同类型就续写（流式 chunk 连着来），否则新开一段：段顺序即"交错出现"的顺序
	if (!entry.segments.isEmpty()) {
		Segment& last = entry.segments.last();

		// 工具调用是完整事件：紧邻的完全重复才丢弃，参数相同但语义不同（如定义/调用）不能合并。
		if (type == QLatin1String("toolCall") && last.type == type
				&& last.toolName == toolName && last.text == incoming) {
			return;
		}
		if (last.type == type && type != QLatin1String("toolCall")) {
			const QString lastNorm = normalizedForDedup(last.text);
			if (type == QLatin1String("thinking")) {
				// 同一份思考快照被重复追加，而不是真正的增量。
				if (!incomingNorm.isEmpty() && lastNorm.endsWith(incomingNorm)) {
					if (chatTraceEnabled())
						qDebug().noquote() << "[ChatChunk] drop-tail-dup"
						<< "row=" << row << "type=" << type << textDigest(incoming);
					return;
				}
				last.text = dedupeThinkingParagraphs(last.text + incoming);
			} else {
				last.text += incoming;
			}
			if (chatTraceEnabled())
				qDebug().noquote() << "[ChatChunk] append-last"
				<< "row=" << row << "type=" << type
				<< "len=" << incoming.size() << "total=" << last.text.size();
			last.partsReady = false;  // text 变了 ⇒ 缓存的 markdown 切分作废（见 Segment::parts）
			touchRow(row);
			return;
		}
	}

	Segment segment;
	segment.type = type;
	segment.text = incoming;
	segment.toolName = toolName;
	entry.segments.append(segment);
	if (chatTraceEnabled())
		qDebug().noquote() << "[ChatChunk] new-segment"
		<< "row=" << row << "type=" << type
		<< "len=" << incoming.size() << "segments=" << entry.segments.size();
	touchRow(row);
}

void MessageListModel::replaceThinkingSnapshot(int row, const QString& text)
{
	if (row < 0 || row >= m_rows.size() || text.isEmpty())
		return;

	Row& entry = m_rows[row];
	const QString incoming = dedupeThinkingParagraphs(text);
	const QString incomingNorm = normalizedForDedup(incoming);
	for (int i = entry.segments.size() - 1; i >= 0; --i) {
		Segment& segment = entry.segments[i];
		if (segment.type != QLatin1String("thinking"))
			continue;
		if (segment.text == incoming
				|| normalizedForDedup(segment.text) == incomingNorm) {
			if (chatTraceEnabled())
				qDebug().noquote() << "[ChatChunk] drop-thinking-snapshot"
				<< "row=" << row << textDigest(incoming);
			return;
		}
		if (chatTraceEnabled())
			qDebug().noquote() << "[ChatChunk] replace-thinking"
			<< "row=" << row
			<< "prev=" << segment.text.size() << textDigest(segment.text)
			<< "next=" << incoming.size() << textDigest(incoming);
		segment.text = incoming;
		segment.partsReady = false;
		touchRow(row);
		return;
	}

	// 当前 step 还没有 thinking 段（例如只收到最终快照），按普通追加落段。
	appendChunk(row, QStringLiteral("thinking"), incoming);
}

void MessageListModel::appendReplyTail(int row, const QString& text)
{
	Row& entry = m_rows[row];
	if (chatTraceEnabled())
		qDebug().noquote() << "[ReplyTail] in"
		<< "row=" << row
		<< "len=" << text.size() << textDigest(text)
		<< "streaming=" << entry.streaming
		<< "segments=" << entry.segments.size()
		<< "tail=" << entry.replyTail.size() << textDigest(entry.replyTail);

	// 尾文本必须挂在最后一段 reply 上；最后一段是思考/工具时先补一个空 reply 占位，
	// 这样段顺序仍是真实输出顺序，AgentBubble 不需要做任何重排。
	const bool created = entry.segments.isEmpty()
		|| entry.segments.last().type != QLatin1String("reply");
	if (created) {
		Segment placeholder;
		placeholder.type = QLatin1String("reply");
		placeholder.partsReady = true;   // 空文本，避免 segmentsFor 在这里切分
		entry.segments.append(placeholder);
		if (chatTraceEnabled())
			qDebug().noquote() << "[ReplyTail] create-placeholder"
			<< "row=" << row << "segments=" << entry.segments.size();
	}

	Segment& reply = entry.segments.last();
	const QString base = entry.replyTail.isEmpty() ? reply.text : entry.replyTail;
	if (base == text || base.startsWith(text)) {
		if (chatTraceEnabled())
			qDebug().noquote() << "[ReplyTail] drop"
			<< "row=" << row
			<< "base=" << base.size() << textDigest(base)
			<< "incoming=" << text.size() << textDigest(text);
		return;   // 同一快照重复到达 / 迟到的更短快照
	}

	const QString oldTail = entry.replyTail;
	entry.replyTail = text.startsWith(base) ? text : (base + text);
	if (chatTraceEnabled())
		qDebug().noquote() << "[ReplyTail] set"
		<< "row=" << row
		<< "old=" << oldTail.size() << textDigest(oldTail)
		<< "base=" << base.size() << textDigest(base)
		<< "new=" << entry.replyTail.size() << textDigest(entry.replyTail)
		<< "replace=" << text.startsWith(base);
	entry.tailPartsReady = false;
	const QModelIndex idx = index(row, 0);
	if (created)
		emit dataChanged(idx, idx, { SegmentsRole, ReplyTailRole, ReplyTailPartsRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
	else
		emit dataChanged(idx, idx, { ReplyTailRole, ReplyTailPartsRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
}

bool MessageListModel::commitReplyTail(int row, bool notify)
{
	if (row < 0 || row >= m_rows.size())
		return false;
	Row& entry = m_rows[row];
	if (entry.replyTail.isEmpty()) {
		if (chatTraceEnabled())
			qDebug().noquote() << "[ReplyTail] commit-skip"
			<< "row=" << row << "reason=empty-tail";
		return false;
	}
	if (chatTraceEnabled())
		qDebug().noquote() << "[ReplyTail] commit-in"
		<< "row=" << row
		<< "tail=" << entry.replyTail.size() << textDigest(entry.replyTail)
		<< "segments=" << entry.segments.size();

	int replyIndex = -1;
	for (int i = entry.segments.size() - 1; i >= 0; --i) {
		if (entry.segments.at(i).type == QLatin1String("reply")) {
			replyIndex = i;
			break;
		}
	}
	const int oldReplySize = replyIndex >= 0 ? entry.segments.at(replyIndex).text.size() : 0;
	const QString oldReplyHash = replyIndex >= 0 ? textDigest(entry.segments.at(replyIndex).text) : QString();

	if (replyIndex < 0) {
		// 防御：正常路径下 appendReplyTail 已经建好占位段。
		Segment reply;
		reply.type = QLatin1String("reply");
		reply.text = entry.replyTail;
		reply.partsReady = false;
		entry.segments.append(reply);
	} else {
		Segment& reply = entry.segments[replyIndex];
		reply.text = entry.replyTail;
		reply.partsReady = false;
	}
	entry.replyTail.clear();
	entry.tailParts.clear();
	entry.tailPartsReady = false;
	if (chatTraceEnabled())
		qDebug().noquote() << "[ReplyTail] commit-done"
		<< "row=" << row
		<< "replyIndex=" << replyIndex
		<< "prev=" << oldReplySize << oldReplyHash
		<< "next=" << (replyIndex >= 0 ? entry.segments.at(replyIndex).text.size() : 0)
		<< "segments=" << entry.segments.size();

	if (notify) {
		const QModelIndex idx = index(row, 0);
		emit dataChanged(idx, idx, { SegmentsRole, ReplyTailRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
	}
	return true;
}

void MessageListModel::appendIntentResult(int row, const QString& text)
{
	if (row < 0 || row >= m_rows.size() || text.isEmpty())
		return;

	commitReplyTail(row, true);
	Row& entry = m_rows[row];

	for (int i = entry.segments.size() - 1; i >= 0; --i) {
		if (entry.segments.at(i).type == QLatin1String("toolCall")) {
			Segment& segment = entry.segments[i];
			if (segment.text.contains(QLatin1String("\n\n--- 结果 ---\n")))
				segment.text += QLatin1Char('\n') + text;   // 同一调用多段结果就继续接
			else
				segment.text += QStringLiteral("\n\n--- 结果 ---\n") + text;   // 数据分隔符而非界面文案：不能进 ID-based 翻译（否则接不上历史里已存的标记）
			segment.partsReady = false;  // text 变了 ⇒ 缓存的 markdown 切分作废（见 Segment::parts）
			touchRow(row);
			return;
		}
	}

	appendChunk(row, QStringLiteral("toolResult"), text);
}

void MessageListModel::setStreaming(int row, bool streaming)
{
	if (row < 0 || row >= m_rows.size())
		return;

	Row& entry = m_rows[row];
	bool tailCommitted = false;
	if (!streaming)
		tailCommitted = commitReplyTail(row, false);

	if (entry.streaming == streaming) {
		// 正常不会走到这里；若收到"已经是 false、但还残留尾文本"的异常收尾，也要把稳定段推给 QML。
		if (tailCommitted && !m_batchRebuild) {
			const QModelIndex idx = index(row, 0);
			emit dataChanged(idx, idx, { SegmentsRole, ReplyTailRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
		}
		return;
	}

	entry.streaming = streaming;
	if (m_batchRebuild)
		return;
	const QModelIndex idx = index(row, 0);
	if (streaming) {
		emit dataChanged(idx, idx, { StreamingRole, SegmentsRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
		return;
	}

	// 收尾：commitReplyTail 已把尾文本写进稳定 reply 段，必须同时通知 SegmentsRole，
	// 否则 QML 只清掉 tail、不重新取 segments，最终正文会消失。
	emit dataChanged(idx, idx, { StreamingRole, ReplyTailRole, SegmentsRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
}

int MessageListModel::lastAgentRow() const
{
	if (m_rows.isEmpty())
		return -1;
	return m_rows.last().kind == Agent ? m_rows.size() - 1 : -1;
}

// 段的 QML 视图：正文段按代码围栏切成单元（正文与代码块按出现顺序排布）。
// 切分结果缓存在段里（见 Segment::parts）：纯函数、只依赖 text，而 data(SegmentsRole) 会被 QML 反复取；
// partsReady 被打回 false 时才在这里重算，避免每次都重切全文。
QVariantList MessageListModel::segmentsFor(const Row& row) const
{
	QVariantList list;
	for (int index = 0; index < row.segments.size(); ++index) {
		const Segment& segment = row.segments.at(index);
		QVariantMap map;
		map.insert(QStringLiteral("type"), segment.type);
		map.insert(QStringLiteral("text"), segment.text);
		map.insert(QStringLiteral("toolName"), segment.toolName);

		if (segment.type == QLatin1String("reply")) {
			if (!segment.partsReady) {
				segment.parts = MarkdownSegmenter::split(segment.text);
				segment.partsReady = true;
			}
			map.insert(QStringLiteral("parts"), segment.parts);
		}
		else {
			const bool thinking = segment.type == QLatin1String("thinking");
			QString title = thinking
				? qtTrId("chat_thinking_title")
				: (segment.type == QLatin1String("toolCall") ? segment.toolName : qtTrId("chat_tool_result_label"));
			if (title.size() > 64)
				title = title.left(64) + QStringLiteral("…");
			const bool running = row.streaming && index == row.segments.size() - 1;
			map.insert(QStringLiteral("title"), title);
			map.insert(QStringLiteral("summary"), thinking
				? thinkingSummary(segment.text, running)
				: toolArgsSummary(segment.text));
		}

		list.append(map);
	}
	return list;
}

QVariantList MessageListModel::blocksFor(const Row& row) const
{
	QVariantList blocks;
	int lastReply = -1;
	for (int i = 0; i < row.segments.size(); ++i) {
		if (row.segments.at(i).type == QLatin1String("reply"))
			lastReply = i;
	}
	const bool hasTail = !row.replyTail.isEmpty();

	int i = 0;
	while (i < row.segments.size()) {
		const Segment& segment = row.segments.at(i);
		if (segment.type == QLatin1String("reply")) {
			if (segment.text.isEmpty() && !(i == lastReply && hasTail)) {
				++i;
				continue;
			}
			QVariantMap block;
			block.insert(QStringLiteral("kind"), QStringLiteral("reply"));
			block.insert(QStringLiteral("start"), i);
			block.insert(QStringLiteral("count"), 1);
			block.insert(QStringLiteral("final"), i == lastReply);
			blocks.append(block);
			++i;
			continue;
		}

		const int start = i;
		bool hasThinking = false;
		bool hasTool = false;
		while (i < row.segments.size() && row.segments.at(i).type != QLatin1String("reply")) {
			const QString& type = row.segments.at(i).type;
			if (type == QLatin1String("thinking"))
				hasThinking = true;
			else if (type == QLatin1String("toolCall") || type == QLatin1String("toolResult"))
				hasTool = true;
			++i;
		}
		QVariantMap block;
		block.insert(QStringLiteral("kind"), QStringLiteral("process"));
		block.insert(QStringLiteral("start"), start);
		block.insert(QStringLiteral("count"), i - start);
		block.insert(QStringLiteral("final"), false);
		block.insert(QStringLiteral("activity"), hasThinking || !hasTool ? QStringLiteral("think") : QStringLiteral("tool"));
		blocks.append(block);
	}
	return blocks;
}

QString MessageListModel::copyTextFor(const Row& row, bool replyOnly) const
{
	int finalReplyIndex = -1;
	for (int i = 0; i < row.segments.size(); ++i) {
		if (row.segments.at(i).type == QLatin1String("reply"))
			finalReplyIndex = i;
	}
	QStringList replies;
	QStringList all;
	for (int i = 0; i < row.segments.size(); ++i) {
		const Segment& segment = row.segments.at(i);
		const QString text = (i == finalReplyIndex && !row.replyTail.isEmpty())
			? row.replyTail
			: segment.text;
		if (text.isEmpty())
			continue;
		if (!replyOnly)
			all.append(text);
		if (segment.type == QLatin1String("reply"))
			replies.append(text);
	}
	if (replyOnly)
		return replies.join(QStringLiteral("\n\n"));
	return (replies.isEmpty() ? all : replies).join(QStringLiteral("\n\n"));
}

bool MessageListModel::hasCopyTextFor(const Row& row) const
{
	if (!row.replyTail.isEmpty())
		return true;
	for (const Segment& segment : row.segments) {
		if (segment.type == QLatin1String("reply") && !segment.text.isEmpty())
			return true;
	}
	return false;
}

QString MessageListModel::usageSummaryFor(const Row& row) const
{
	if (!hasUsageFor(row))
		return QString();
	const QString input = formatCompactNumber(usageNumber(row.usage, QStringLiteral("inputTokens")));
	const QString output = formatCompactNumber(usageNumber(row.usage, QStringLiteral("outputTokens")));
	return qtTrId("chat_usage_summary_fmt").arg(input, output);
}

bool MessageListModel::hasUsageFor(const Row& row) const
{
	return usageNumber(row.usage, QStringLiteral("inputTokens"))
		+ usageNumber(row.usage, QStringLiteral("outputTokens"))
		+ usageNumber(row.usage, QStringLiteral("cacheReadTokens"))
		+ usageNumber(row.usage, QStringLiteral("cacheWriteTokens"))
		+ usageNumber(row.usage, QStringLiteral("reasoningTokens")) > 0;
}

QVariantList MessageListModel::usageRowsFor(const Row& row) const
{
	QVariantList rows;
	auto appendRow = [&rows, &row](const QString& label, const QString& key) {
		QVariantMap map;
		map.insert(QStringLiteral("label"), label);
		map.insert(QStringLiteral("valueText"), formatFullNumber(usageNumber(row.usage, key)));
		rows.append(map);
	};
	appendRow(qtTrId("chat_usage_input"), QStringLiteral("inputTokens"));
	appendRow(qtTrId("chat_usage_output"), QStringLiteral("outputTokens"));
	appendRow(qtTrId("chat_usage_cache_read"), QStringLiteral("cacheReadTokens"));
	appendRow(qtTrId("chat_usage_cache_write"), QStringLiteral("cacheWriteTokens"));
	appendRow(qtTrId("chat_usage_reasoning"), QStringLiteral("reasoningTokens"));
	appendRow(qtTrId("chat_usage_total"), QStringLiteral("totalTokens"));
	return rows;
}

void MessageListModel::ensureUserParsed(const Row& row) const
{
	if (row.userParsed)
		return;
	row.userParsed = true;

	QString source = row.text;
	const QString browserMarker = QStringLiteral("[浏览器上下文] ");
	const QString attachmentMarker = QStringLiteral("附件：\n");

	// 引用：Markdown blockquote 块整段摘成卡片，剩余正文两端裁空白。
	{
		const QRegularExpression quoteRe(QStringLiteral("^ {0,3}>[^\\n]*(?:\\n {0,3}>[^\\n]*)*"), QRegularExpression::MultilineOption);
		const QRegularExpression quotePrefix(QStringLiteral("^ {0,3}>[ \\t]?"), QRegularExpression::MultilineOption);
		QString remain;
		int lastEnd = 0;
		auto it = quoteRe.globalMatch(source);
		while (it.hasNext()) {
			const QRegularExpressionMatch match = it.next();
			remain += source.mid(lastEnd, match.capturedStart() - lastEnd);
			lastEnd = match.capturedEnd();
			QString text = match.captured(0);
			text.replace(quotePrefix, QString());
			text = removeTrailingWhitespace(text);
			if (!text.trimmed().isEmpty()) {
				QVariantMap card;
				card.insert(QStringLiteral("isQuote"), true);
				card.insert(QStringLiteral("title"), qtTrId("composer_quote_text"));
				card.insert(QStringLiteral("text"), text);
				card.insert(QStringLiteral("url"), QString());
				card.insert(QStringLiteral("selector"), qtTrId("user_bubble_quote_meta"));
				card.insert(QStringLiteral("ref"), QString());
				card.insert(QStringLiteral("displayTitle"), qtTrId("composer_quote_text"));
				card.insert(QStringLiteral("subtitle"), text);
				card.insert(QStringLiteral("selectorText"), qtTrId("user_bubble_quote_meta"));
				row.userQuotes.append(card);
			}
		}
		remain += source.mid(lastEnd);
		source = remain.trimmed();
	}

	// 浏览器上下文：只认行首标记，块内读标题、URL、位置、ref。
	{
		QString remain = source;
		int searchFrom = 0;
		while (searchFrom < remain.size()) {
			const int start = remain.indexOf(browserMarker, searchFrom);
			if (start < 0)
				break;
			if (start > 0 && remain.at(start - 1) != QLatin1Char('\n')) {
				searchFrom = start + browserMarker.size();
				continue;
			}
			const int next = remain.indexOf(QStringLiteral("\n") + browserMarker, start + browserMarker.size());
			const int end = next >= 0 ? next : remain.size();
			const QString block = remain.mid(start, end - start);
			const QStringList lines = block.split(QLatin1Char('\n'));
			const QString title = lines.value(0).mid(browserMarker.size()).trimmed();
			QString url;
			QString selector;
			QString ref;
			const QRegularExpression refRe(QStringLiteral("ref:\\s*([^）。\\n]+)"));
			for (int i = 1; i < lines.size(); ++i) {
				const QString& line = lines.at(i);
				if (line.startsWith(QStringLiteral("URL: ")))
					url = line.mid(5).trimmed();
				else if (line.startsWith(QStringLiteral("位置: ")))
					selector = line.mid(4).trimmed();
				const QRegularExpressionMatch refMatch = refRe.match(line);
				if (refMatch.hasMatch())
					ref = refMatch.captured(1).trimmed();
			}
			if (!title.isEmpty() || !url.isEmpty()) {
				QVariantMap card;
				card.insert(QStringLiteral("title"), title);
				card.insert(QStringLiteral("url"), url);
				card.insert(QStringLiteral("selector"), selector);
				card.insert(QStringLiteral("ref"), ref);
				card.insert(QStringLiteral("displayTitle"), title.isEmpty() ? url : title);
				card.insert(QStringLiteral("subtitle"), url);
				card.insert(QStringLiteral("selectorText"), selector);
				row.userBrowsers.append(card);
			}
			remain = remain.left(start) + remain.mid(end);
			searchFrom = start;
		}
		source = removeTrailingWhitespace(remain);
	}

	row.userBrowsers = row.userQuotes + row.userBrowsers;

	// 附件清单：位于正文末尾的 "附件：\n- 名字 (路径)"；解析失败则原样保留正文。
	const int marker = source.lastIndexOf(attachmentMarker);
	if (marker >= 0) {
		const bool validPrefix = marker == 0 || source.mid(qMax(0, marker - 2), 2) == QStringLiteral("\n\n");
		if (validPrefix) {
			const QString body = source.mid(marker + attachmentMarker.size());
			const QStringList lines = body.split(QLatin1Char('\n'));
			const QRegularExpression fileRe(QStringLiteral("^- (.+?) \\((.*)\\)$"));
			QVariantList parsed;
			bool valid = true;
			for (const QString& line : lines) {
				if (line.isEmpty())
					continue;
				const QRegularExpressionMatch match = fileRe.match(line);
				if (!match.hasMatch()) {
					valid = false;
					break;
				}
				const QString path = match.captured(2);
				const int dot = path.lastIndexOf(QLatin1Char('.'));
				const QString suffix = dot >= 0 ? path.mid(dot + 1).toLower() : QString();
				QVariantMap file;
				file.insert(QStringLiteral("name"), match.captured(1));
				file.insert(QStringLiteral("path"), path);
				file.insert(QStringLiteral("suffix"), suffix);
				file.insert(QStringLiteral("suffixLabel"), suffix.isEmpty()
					? qtTrId("chat_file_type_fallback") : suffix.toUpper());
				parsed.append(file);
			}
			if (valid && !parsed.isEmpty()) {
				row.userFiles = parsed;
				source = removeTrailingWhitespace(source.left(marker));
			}
		}
	}
	row.userDisplayText = source;
}

void MessageListModel::touchRow(int row)
{
	if (m_batchRebuild)
		return;
	const QModelIndex idx = index(row, 0);
	emit dataChanged(idx, idx, { SegmentsRole, TextRole, BlocksRole, CopyTextRole, ReplyCopyTextRole, HasCopyTextRole });
}

void MessageListModel::invalidateSegmentParts()
{
	if (m_rows.isEmpty())
		return;

	bool touched = false;
	for (Row& row : m_rows) {
		for (Segment& segment : row.segments) {
			if (!segment.partsReady)
				continue;
			segment.partsReady = false;
			segment.parts.clear();
			touched = true;
		}
	}
	if (!touched)
		return;

	// 不能 beginResetModel：本模型的更新策略是"只发 dataChanged"，reset 会丢滚动位置与 delegate。
	emit dataChanged(index(0, 0), index(m_rows.size() - 1, 0), { SegmentsRole });
}

int MessageListModel::rowCount(const QModelIndex& parent) const
{
	if (parent.isValid())
		return 0;
	return m_rows.size();
}

QVariant MessageListModel::data(const QModelIndex& index, int role) const
{
	if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size())
		return QVariant();

	const Row& row = m_rows.at(index.row());
	switch (role) {
	case KindRole:
		return kindName(row.kind);
	case TextRole:
		return row.text;
	case SegmentsRole:
		return segmentsFor(row);
	case ReplyTailRole:
		return row.replyTail;
	case ReplyTailPartsRole:
		if (!row.tailPartsReady) {
			row.tailParts = row.replyTail.isEmpty() ? QVariantList()
				: MarkdownSegmenter::split(row.replyTail);
			row.tailPartsReady = true;
		}
		return row.tailParts;
	case ImagesRole: {
		QVariantList images;
		for (const ImageRef& image : row.images) {
			QVariantMap map;
			map.insert(QStringLiteral("id"), image.attachmentId);
			map.insert(QStringLiteral("mediaType"), image.mediaType);
			map.insert(QStringLiteral("preview"), image.previewUrl);
			images.append(map);
		}
		return images;
	}
	case DeliverablesRole: {
		QVariantList files;
		for (const DeliverableRef& file : row.deliverables) {
			const QFileInfo info(file.path);
			QVariantMap map;
			map.insert(QStringLiteral("path"), file.path);
			map.insert(QStringLiteral("name"), info.fileName().isEmpty() ? file.path : info.fileName());
			map.insert(QStringLiteral("suffix"), info.suffix().toLower());
			map.insert(QStringLiteral("description"), file.description);
			files.append(map);
		}
		return files;
	}
	case StreamingRole:
		return row.streaming;
	case UsageRole:
		return row.usage.toVariantMap();
	case DurationTextRole:
		return formatDurationInteger(row.durationMs);
	case DisplayTextRole:
		if (row.kind == User) {
			ensureUserParsed(row);
			return row.userDisplayText;
		}
		return row.text;
	case QuotesRole:
		if (row.kind == User) {
			ensureUserParsed(row);
			return row.userQuotes;
		}
		return QVariantList();
	case FilesRole:
		if (row.kind == User) {
			ensureUserParsed(row);
			return row.userFiles;
		}
		return QVariantList();
	case BrowsersRole:
		if (row.kind == User) {
			ensureUserParsed(row);
			return row.userBrowsers;
		}
		return QVariantList();
	case BlocksRole:
		return row.kind == Agent ? blocksFor(row) : QVariantList();
	case CopyTextRole:
		return row.kind == Agent ? copyTextFor(row, false) : row.text;
	case ReplyCopyTextRole:
		return row.kind == Agent ? copyTextFor(row, true) : QString();
	case HasCopyTextRole:
		return row.kind == Agent && hasCopyTextFor(row);
	case UsageSummaryTextRole:
		return row.kind == Agent ? usageSummaryFor(row) : QString();
	case HasUsageRole:
		return row.kind == Agent && hasUsageFor(row);
	case UsageRowsRole:
		return row.kind == Agent ? usageRowsFor(row) : QVariantList();
	default:
		return QVariant();
	}
}

QHash<int, QByteArray> MessageListModel::roleNames() const
{
	QHash<int, QByteArray> names;
	names.insert(KindRole, "kind");
	names.insert(TextRole, "text");
	names.insert(ImagesRole, "images");
	names.insert(SegmentsRole, "segments");
	names.insert(ReplyTailRole, "replyTail");
	names.insert(ReplyTailPartsRole, "replyTailParts");
	names.insert(StreamingRole, "streaming");
	names.insert(DeliverablesRole, "deliverables");
	names.insert(UsageRole, "usage");
	names.insert(DurationTextRole, "durationText");
	names.insert(DisplayTextRole, "displayText");
	names.insert(QuotesRole, "quotes");
	names.insert(FilesRole, "files");
	names.insert(BrowsersRole, "browsers");
	names.insert(BlocksRole, "blocks");
	names.insert(CopyTextRole, "copyText");
	names.insert(ReplyCopyTextRole, "replyCopyText");
	names.insert(HasCopyTextRole, "hasCopyText");
	names.insert(UsageSummaryTextRole, "usageSummaryText");
	names.insert(HasUsageRole, "hasUsage");
	names.insert(UsageRowsRole, "usageRows");
	return names;
}
