#pragma once

// DSH RPC 请求载荷的统一构造入口（纯 header + inline）：JSON payload 拼装收敛在本文件，控制器只负责编排。
// 约定：endpoint 是 `<namespace>/<method>`（斜杠，不是点号）；请求体恰好只有一个 `args` 对象，信封由 DshApiClient 包。
// 因此这些函数返回的都是 **args 的内容**，键名必须是描述符里的 wire 名（多数是 `request`，session/list 是 `_request`，
// 无参是空对象，agentPresets/select 是 `agentId` + `agentPreset`，commands/* 与 terminal/* 的 agent 作用域是平铺 `agentId`）。

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QString>
#include <QUuid>

namespace SessionCommands
{
	// 无参端点的 args：models/catalog、agentPresets/list、llm/listProviders、
	// llm/listConfigurableProviders、settings/describe 等
	inline QJsonObject emptyArgs()
	{
		return QJsonObject();
	}

	// session/list 的 args：wire 名是 _request（描述符里参数名就叫 _request）
	inline QJsonObject sessionList()
	{
		QJsonObject args;
		args.insert(QStringLiteral("_request"), QJsonObject());
		return args;
	}

	// session/projections -> args { request: { sessionId } }；用于读当前会话的权限预设
	// （values.permissions.currentValue，如 read-only / workspace-write / danger-full-access）。
	inline QJsonObject sessionProjections(const QString& sessionId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);
		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// workspace/create -> args { request: { path } }
	inline QJsonObject workspaceCreate(const QString& path)
	{
		QJsonObject request;
		request.insert(QStringLiteral("path"), path);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// workspace/delete -> args { request: { workspaceId } }；只把工作区从服务端注册表里移除（含写盘），
	// 不碰它底下的会话。id 未知时服务端回 workspace/not-found。
	inline QJsonObject workspaceDelete(const QString& workspaceId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("workspaceId"), workspaceId);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/create -> args { request: { workspaceId?, cwd?, sessionId?, agentPreset? } }
	inline QJsonObject sessionCreate(const QString& workspaceId = QString(), const QString& agentPreset = QString())
	{
		QJsonObject request;
		if (!workspaceId.isEmpty())
			request.insert(QStringLiteral("workspaceId"), workspaceId);
		if (!agentPreset.isEmpty())
			request.insert(QStringLiteral("agentPreset"), agentPreset);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/follow 与 session/page 共用的 address：
	//  · 普通会话 = { kind: "session", sessionId }
	//  · 子代理会话 = { kind: "subagent", parentSessionId, childSessionId, mode }
	// ⚠️ 子代理**不能**用 session 形状寻址：引擎 dsh-api-session-controller 的 validateAddress
	//  （lib/index.js: validateAddress）对 origin == "subagent" 的会话直接回
	//  `session/agent-busy`（"subagent Sessions require their durable parent address"）⇒ follow 流会开出来
	//  但一帧快照都不发，表现就是"点进子代理页签消息区全空"。parentSessionId 为空即普通会话。
	// mode 取 subagentCatalog 条目的 mode（one-shot / continuable）；取不到传空 = "unknown"
	// （引擎只在 mode != "unknown" 时校验它，空串兜底是安全的）。
	inline QJsonObject sessionAddress(const QString& sessionId, const QString& parentSessionId = QString(), const QString& mode = QString())
	{
		QJsonObject address;
		if (!parentSessionId.isEmpty()) {
			address.insert(QStringLiteral("kind"), QStringLiteral("subagent"));
			address.insert(QStringLiteral("parentSessionId"), parentSessionId);
			address.insert(QStringLiteral("childSessionId"), sessionId);
			address.insert(QStringLiteral("mode"), mode.isEmpty() ? QStringLiteral("unknown") : mode);
			return address;
		}

		address.insert(QStringLiteral("kind"), QStringLiteral("session"));
		address.insert(QStringLiteral("sessionId"), sessionId);
		return address;
	}

	// DSH 官方首屏/上翻历史窗口：至少 50 条 user/assistant 消息、跨 2 个 turn，
	// 500 只是上限；服务端在满足两个下限后的 turn 边界截断。
	inline constexpr int kHistoryMaxMessages = 500;
	inline constexpr int kHistoryMinMessages = 50;
	inline constexpr int kHistoryMinTurns = 2;

	// session/follow -> args { request: { address, assistantStream?, maxMessages?, turnWindow? } }。
	// assistantStream = true 才有实时分片（不带只发已提交的整段消息）；流的生命周期在 DshApiClient。
	inline QJsonObject sessionFollow(const QString& sessionId, const QString& parentSessionId = QString(), const QString& mode = QString(), bool assistantStream = true)
	{
		QJsonObject request;
		request.insert(QStringLiteral("address"), sessionAddress(sessionId, parentSessionId, mode));
		if (assistantStream)
			request.insert(QStringLiteral("assistantStream"), true);
		request.insert(QStringLiteral("maxMessages"), kHistoryMaxMessages);
		QJsonObject turnWindow;
		turnWindow.insert(QStringLiteral("minMessages"), kHistoryMinMessages);
		turnWindow.insert(QStringLiteral("minTurns"), kHistoryMinTurns);
		request.insert(QStringLiteral("turnWindow"), turnWindow);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/page -> args { request: { address, throughSeq, beforeSeq?, maxMessages?, turnWindow? } }。throughSeq 必填（缺则回 gateway/input-invalid），
	// 取 follow 快照的 cursor 或 session/list 行的 projections.asOfSeq（两者相等）；不传 beforeSeq = 预取"throughSeq 往前最近一页"，
	// 传 = 首屏上翻（取当前内容里最早一条的 seq）；maxMessages 数的是**消息**而不是事件。
	// parentSessionId 非空 = 子代理会话（见 sessionAddress 的说明）。
	inline QJsonObject sessionPage(const QString& sessionId, int throughSeq, int maxMessages = 0, int beforeSeq = 0, const QString& parentSessionId = QString(), const QString& mode = QString(), int minMessages = 0, int minTurns = 0)
	{
		QJsonObject request;
		request.insert(QStringLiteral("address"), sessionAddress(sessionId, parentSessionId, mode));
		request.insert(QStringLiteral("throughSeq"), throughSeq);
		if (maxMessages > 0)
			request.insert(QStringLiteral("maxMessages"), maxMessages);
		if (beforeSeq > 0)
			request.insert(QStringLiteral("beforeSeq"), beforeSeq);
		if (minMessages > 0 && minTurns > 0) {
			QJsonObject turnWindow;
			turnWindow.insert(QStringLiteral("minMessages"), minMessages);
			turnWindow.insert(QStringLiteral("minTurns"), minTurns);
			request.insert(QStringLiteral("turnWindow"), turnWindow);
		}

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/page 与 session/follow 的记录都是 {type:"event", event:{…}}，渲染路径只认裸事件对象，
	// 故统一在此取出内层事件。
	inline QJsonArray eventsFromRecords(const QJsonArray& records)
	{
		QSet<int> superseded;
		QSet<QString> supersededToolCalls;
		for (const auto& record : records) {
			const QJsonObject event = record.toObject().value(QStringLiteral("event")).toObject();
			const QJsonObject operation = event.value(QStringLiteral("surfaceOp")).toObject();
			if (operation.value(QStringLiteral("op")).toString() != QStringLiteral("replace"))
				continue;
			const int replacementSeq = event.value(QStringLiteral("seq")).toInt();
			const int startSeq = operation.value(QStringLiteral("startSeq")).toInt(-1);
			const int endSeq = operation.value(QStringLiteral("endSeq")).toInt(-1);
			const QJsonArray sources = event.value(QStringLiteral("sourceEventSeqs")).toArray();
			for (const auto& candidate : records) {
				const QJsonObject oldEvent = candidate.toObject().value(QStringLiteral("event")).toObject();
				const int seq = oldEvent.value(QStringLiteral("seq")).toInt();
				bool replaced = seq < replacementSeq && startSeq >= 0 && endSeq >= startSeq
					&& seq >= startSeq && seq <= endSeq;
				for (const auto& source : sources)
					replaced = replaced || (seq < replacementSeq && source.toInt(-1) == seq);
				if (!replaced)
					continue;
				superseded.insert(seq);
				if (oldEvent.value(QStringLiteral("type")).toString() == QStringLiteral("tool/result")) {
					const QJsonObject message = oldEvent.value(QStringLiteral("data")).toObject()
						.value(QStringLiteral("message")).toObject();
					const QString callId = message.value(QStringLiteral("toolCallId")).toString();
					if (!callId.isEmpty())
						supersededToolCalls.insert(callId);
				}
			}
		}

		QJsonArray events;
		for (const auto& record : records) {
			QJsonObject event = record.toObject().value(QStringLiteral("event")).toObject();
			if (event.isEmpty() || superseded.contains(event.value(QStringLiteral("seq")).toInt()))
				continue;
			if (event.value(QStringLiteral("type")).toString() == QStringLiteral("tool/call")
				&& supersededToolCalls.contains(event.value(QStringLiteral("data")).toObject()
					.value(QStringLiteral("callId")).toString()))
				continue;

			if (event.value(QStringLiteral("type")).toString() == QStringLiteral("tool/result")) {  // 服务端发的是结构化 message 对象，旧渲染器只吃字符串
				QJsonObject data = event.value(QStringLiteral("data")).toObject();
				const QJsonValue messageValue = data.value(QStringLiteral("message"));
				if (messageValue.isObject()) {
					const QJsonObject message = messageValue.toObject();
					QString text = message.value(QStringLiteral("content")).toString();
					if (text.isEmpty()) {
						const QJsonArray blocks = message.value(QStringLiteral("content")).toArray();
						QStringList parts;
						for (const auto& blockValue : blocks) {
							const QJsonObject block = blockValue.toObject();
							const QString blockText = block.value(QStringLiteral("text")).toString();
							parts.append(blockText.isEmpty()
								? QString::fromUtf8(QJsonDocument(block).toJson(QJsonDocument::Compact))
								: blockText);
						}
						text = parts.join(QLatin1Char('\n'));
					}
					const QString reason = data.value(QStringLiteral("error")).toObject()
						.value(QStringLiteral("reason")).toString();
					if (message.value(QStringLiteral("isError")).toBool() && !reason.isEmpty())
						text = QStringLiteral("[Tool error] %1\n%2").arg(reason, text);
					if (data.contains(QStringLiteral("meta")))
						text += QStringLiteral("\n\n[Tool details]\n%1").arg(QString::fromUtf8(QJsonDocument(data.value(QStringLiteral("meta")).toObject()).toJson(QJsonDocument::Indented)));
					data.insert(QStringLiteral("message"), text);
					event.insert(QStringLiteral("data"), data);
				}
			}
			if (event.value(QStringLiteral("type")).toString() == QStringLiteral("turn/end")) {
				const QJsonObject data = event.value(QStringLiteral("data")).toObject();
				const QJsonObject reason = data.value(QStringLiteral("reason")).toObject();
				if (reason.value(QStringLiteral("kind")).toString() == QStringLiteral("error")) {
					const QJsonObject failure = reason.value(QStringLiteral("error")).toObject();
					const QString code = failure.value(QStringLiteral("code")).toString();
					const QString detail = failure.value(QStringLiteral("message")).toString();
					const QString text = code.isEmpty()
						? QStringLiteral("[Request failed] %1").arg(detail)
						: QStringLiteral("[Request failed: %1] %2").arg(code, detail);

					// ⚠️ 失败回合：**保留 turn/end 本尊**，只额外补一条展示用的 assistant/message。
					// 以前这里把 turn/end 直接改成 assistant/message ⇒ 回合边界丢了，快照重放时
					// ChatController::rebuildFromRecords 会算出"最后一个回合还开着"，界面永久停在
					// "正在输出 / 停止键"，重启也没用（账本里本来就是这么记的）。
					// 合成事件不带 seq：调用方按 seq 去重，带上会和 turn/end 撞车把边界又吃掉。
					QJsonObject message;
					message.insert(QStringLiteral("content"), text);
					QJsonObject legacyData;
					legacyData.insert(QStringLiteral("message"), message);

					QJsonObject errorEvent;
					errorEvent.insert(QStringLiteral("type"), QStringLiteral("assistant/message"));
					errorEvent.insert(QStringLiteral("time"), event.value(QStringLiteral("time")));
					errorEvent.insert(QStringLiteral("data"), legacyData);
					events.append(errorEvent);
				}
			}
			event.remove(QStringLiteral("surfaceOp"));
			event.remove(QStringLiteral("sourceEventSeqs"));
			events.append(event);
		}
		return events;
	}

	// 归一化（eventsFromRecords）后再包回 {type:"event", event:{…}} 记录，供按记录消费的路径使用。
	inline QJsonArray legacyRecords(const QJsonArray& records)
	{
		QJsonArray normalized;
		for (const auto& event : eventsFromRecords(records)) {
			QJsonObject record;
			record.insert(QStringLiteral("type"), QStringLiteral("event"));
			record.insert(QStringLiteral("event"), event);
			normalized.append(record);
		}
		return normalized;
	}

	// session/prompt -> args { request: { requestId, sessionId, mode, content } }；requestId 必填，由客户端铸 id、
	// 服务端把它落到那条用户消息上。
	// images：已构造好的图片部件 [{type:"image", mediaType, data(base64), name}]。
	// 图片走**内联 base64**（协议 PromptContentPart 支持），不必先 upload。
	inline QJsonObject sessionPrompt(const QString& sessionId, const QString& text,
		const QJsonArray& images = QJsonArray())
	{
		QJsonArray content;

		// 与 DSH 客户端一致：图片附件在前，正文在后。
		for (const QJsonValue& image : images)
			content.append(image);
		if (!text.isEmpty()) {
			QJsonObject textPart;
			textPart.insert(QStringLiteral("type"), QStringLiteral("text"));
			textPart.insert(QStringLiteral("text"), text);
			content.append(textPart);
		}

		QJsonObject request;
		request.insert(QStringLiteral("requestId"), QUuid::createUuid().toString(QUuid::WithoutBraces));
		request.insert(QStringLiteral("sessionId"), sessionId);
		request.insert(QStringLiteral("mode"), QStringLiteral("queue"));
		request.insert(QStringLiteral("content"), content);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/attachment -> args { request: { sessionId, attachment: ImageAttachmentRef } }；
	// 0.3.0 起不再接收扁平的 attachmentId；回包 data 是 base64。
	inline QJsonObject sessionAttachment(const QString& sessionId, const QJsonObject& attachment)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);
		request.insert(QStringLiteral("attachment"), attachment);
		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/cancel -> args { request: { sessionId } }
	inline QJsonObject sessionCancel(const QString& sessionId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// workspace/archiveSession（删除会话）-> args { request: { sessionId } }
	inline QJsonObject sessionArchive(const QString& sessionId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// workspace/unarchiveSession（还原归档）-> args { request: { sessionId } }
	inline QJsonObject sessionUnarchive(const QString& sessionId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// session/delete（彻底删除）-> args { request: { sessionId } }；
	// 与 archive 不同：真正从服务端会话存储里删除。
	inline QJsonObject sessionDelete(const QString& sessionId)
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);
		return request;
	}

	// agentPresets/select -> args { agentId, agentPreset }（不是 `request` 包装，agentId 就是 sessionId）；
	// 只在会话空白期可用，跑过任一轮即永久锁定（服务端回 agent-preset/locked）；Hub 暂无调用点，保留作协议收录。
	inline QJsonObject agentPresetSelect(const QString& sessionId, const QString& presetId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("agentPreset"), presetId);
		return args;
	}

	// session/selectModel -> args { request: { sessionId, provider, model, reasoningEffort? } }；
	// 省略 reasoningEffort = 用提供方默认档位。
	inline QJsonObject sessionSelectModel(const QString& sessionId, const QString& provider, const QString& model, const QString& reasoningEffort = QString())
	{
		QJsonObject request;
		request.insert(QStringLiteral("sessionId"), sessionId);
		request.insert(QStringLiteral("provider"), provider);
		request.insert(QStringLiteral("model"), model);
		if (!reasoningEffort.isEmpty())
			request.insert(QStringLiteral("reasoningEffort"), reasoningEffort);

		QJsonObject args;
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// settings/mutate -> args { ns, ops, expectedRevision? }
	inline QJsonObject settingsMutate(const QString& ns, const QJsonArray& ops)
	{
		QJsonObject args;
		args.insert(QStringLiteral("ns"), ns);
		args.insert(QStringLiteral("ops"), ops);
		return args;
	}

	// settings/update -> args { ns, patch, expectedRevision? }；把 patch 浅合并进该 ns 的 user 段（与 mutate 的按
	// 路径寻址不同）；整条省掉 expectedRevision 即无条件写（描述符标了 acceptsUndefined，不做乐观并发校验）。
	inline QJsonObject settingsUpdate(const QString& ns, const QJsonObject& patch)
	{
		QJsonObject args;
		args.insert(QStringLiteral("ns"), ns);
		args.insert(QStringLiteral("patch"), patch);
		return args;
	}

	// llm/discoverModels -> args { settingsNs, request: { provider?, baseURL?, api?, apiKey? } }（两个平铺参数，不是
	// `request` 包一层）；settingsNs 决定由哪个命名空间的适配器回答，回包是**裸数组**
	// [{ id, name?, contextWindow?, maxTokens? }]，调用方要用 callMethodValue 接。
	inline QJsonObject llmDiscoverModels(const QString& settingsNs, const QJsonObject& request)
	{
		QJsonObject args;
		args.insert(QStringLiteral("settingsNs"), settingsNs);
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// credentials/describe -> args { refs: [ref, …] }
	inline QJsonObject credentialsDescribe(const QJsonArray& refs)
	{
		QJsonObject args;
		args.insert(QStringLiteral("refs"), refs);
		return args;
	}

	// credentials/set -> args { ref, value }
	inline QJsonObject credentialsSet(const QString& ref, const QString& value)
	{
		QJsonObject args;
		args.insert(QStringLiteral("ref"), ref);
		args.insert(QStringLiteral("value"), value);
		return args;
	}

	// commands/list -> args { agentId }
	inline QJsonObject commandsList(const QString& sessionId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		return args;
	}

	// commands/execute -> args { agentId, line, submittedAttachments }
	// `line` 是**整条斜杠命令行**（含前导斜杠与参数原文），解析在服务端；attachments 目前恒为空数组
	// （本客户端还没有附件上传；该键必填，省略会被严格 codec 拒掉）。
	inline QJsonObject commandsExecute(const QString& sessionId, const QString& line)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("line"), line);
		args.insert(QStringLiteral("submittedAttachments"), QJsonArray());
		return args;
	}

	// terminal/environment -> args { agentId }（回 cwd/maxInputBytes/maxCols/maxRows/scrollback）
	inline QJsonObject terminalEnvironment(const QString& sessionId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		return args;
	}

	// terminal/shells -> args { agentId }（回 [{ path, args, name }]，第一项是执行环境的默认 shell）
	inline QJsonObject terminalShells(const QString& sessionId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		return args;
	}

	// terminal/list -> args { sessionId }（回 WebTerminalInfo[]）
	inline QJsonObject terminalList(const QString& sessionId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("sessionId"), sessionId);
		return args;
	}

	// terminal/create -> args { agentId, request: { id, cols, rows, shellPath? } }；同 id 再 create 是幂等的
	// （回同一个终端），所以重连时可以拿同一个 id 去撞。省略 shellPath = 用执行环境的默认 shell。
	inline QJsonObject terminalCreate(const QString& sessionId, const QString& terminalId, int cols, int rows,
		const QString& shellPath = QString())
	{
		QJsonObject request;
		request.insert(QStringLiteral("id"), terminalId);
		request.insert(QStringLiteral("cols"), cols);
		request.insert(QStringLiteral("rows"), rows);
		if (!shellPath.isEmpty())
			request.insert(QStringLiteral("shellPath"), shellPath);

		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("request"), request);
		return args;
	}

	// terminal/write -> args { agentId, id, attachmentId, data }
	// ⚠️ data 里的**回车必须是 CR（\r）**：发 `"echo hi\n"` 只回显不执行，发 `"echo hi\r"` 才执行。
	// xterm.js 的 onData 对 Enter 原生发 \r，所以这条路不用自己转；自绘键盘处理才需要。
	inline QJsonObject terminalWrite(const QString& sessionId, const QString& terminalId,
		const QString& attachmentId, const QString& data)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("id"), terminalId);
		args.insert(QStringLiteral("attachmentId"), attachmentId);
		args.insert(QStringLiteral("data"), data);
		return args;
	}

	// terminal/resize -> args { agentId, id, attachmentId, cols, rows }；调用方负责按 environment 的
	// maxCols/maxRows 限幅，并在尺寸没变时不发。
	inline QJsonObject terminalResize(const QString& sessionId, const QString& terminalId,
		const QString& attachmentId, int cols, int rows)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("id"), terminalId);
		args.insert(QStringLiteral("attachmentId"), attachmentId);
		args.insert(QStringLiteral("cols"), cols);
		args.insert(QStringLiteral("rows"), rows);
		return args;
	}

	// terminal/rename -> args { agentId, id, title }（会给所有 attachment 推一帧 state）
	inline QJsonObject terminalRename(const QString& sessionId, const QString& terminalId, const QString& title)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("id"), terminalId);
		args.insert(QStringLiteral("title"), title);
		return args;
	}

	// terminal/close -> args { agentId, id }（关掉进程；之后 terminal/list 里就没有它了）
	inline QJsonObject terminalClose(const QString& sessionId, const QString& terminalId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("id"), terminalId);
		return args;
	}

	// terminal/attach（**流**，不是一元）-> open 帧的 args { agentId, id }。
	// DSH 0.2.1 起 terminal/follow 已被 attach/retain 取代；输入/resize 也改走同一条
	// stream 的 uplink item，而不是旧的 terminal/write|resize HTTP 方法。
	inline QJsonObject terminalAttach(const QString& sessionId, const QString& terminalId)
	{
		QJsonObject args;
		args.insert(QStringLiteral("agentId"), sessionId);
		args.insert(QStringLiteral("id"), terminalId);
		return args;
	}
}
