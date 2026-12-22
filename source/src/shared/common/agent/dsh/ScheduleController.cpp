#include "common/agent/dsh/ScheduleController.h"

#include "common/agent/dsh/DshApiClient.h"
#include "common/appearance/TranslationManager.h"
#include "common/session/SessionListModel.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QStringList>
#include <QVariantMap>

#include <algorithm>

namespace
{
QString scheduleDurationText(qint64 seconds)
{
	if (seconds >= 3600) {
		const double hours = seconds / 3600.0;
		const QString hoursText = hours < 10.0 ? QString::number(hours, 'g', 2)
			: QString::number(qRound64(hours));
		return qtTrId("schedule_duration_hours_fmt").arg(hoursText);
	}
	if (seconds >= 60)
		return qtTrId("schedule_duration_minutes_fmt").arg(qRound64(seconds / 60.0));
	return qtTrId("schedule_duration_seconds_fmt").arg(seconds);
}

QString scheduleWeekdaysText(const QJsonArray& days)
{
	QStringList parts;
	for (const QJsonValue& value : days) {
		const int day = value.toInt();
		if (day == 1)
			parts << qtTrId("schedule_weekday_monday");
		else if (day == 2)
			parts << qtTrId("schedule_weekday_tuesday");
		else if (day == 3)
			parts << qtTrId("schedule_weekday_wednesday");
		else if (day == 4)
			parts << qtTrId("schedule_weekday_thursday");
		else if (day == 5)
			parts << qtTrId("schedule_weekday_friday");
		else if (day == 6)
			parts << qtTrId("schedule_weekday_saturday");
		else if (day == 7)
			parts << qtTrId("schedule_weekday_sunday");
	}
	return parts.join(qtTrId("schedule_weekdays_separator"));
}

QString scheduleRuleText(const QJsonObject& item)
{
	const QString kind = item.value(QStringLiteral("kind")).toString();
	if (kind == QLatin1String("after"))
		return qtTrId("schedule_rule_after_fmt")
			.arg(scheduleDurationText(item.value(QStringLiteral("afterSeconds")).toInteger()));
	if (kind == QLatin1String("at"))
		return qtTrId("schedule_rule_at");
	if (kind == QLatin1String("every"))
		return qtTrId("schedule_rule_every_fmt")
			.arg(scheduleDurationText(item.value(QStringLiteral("everySeconds")).toInteger()));
	if (kind == QLatin1String("daily")) {
		const QString time = item.value(QStringLiteral("time")).toString().left(5);
		return qtTrId("schedule_rule_daily_fmt").arg(time);
	}
	if (kind == QLatin1String("weekly")) {
		const QString time = item.value(QStringLiteral("time")).toString().left(5);
		const QString days = scheduleWeekdaysText(item.value(QStringLiteral("weekdays")).toArray());
		return qtTrId("schedule_rule_weekly_fmt").arg(days, time);
	}
	if (kind == QLatin1String("cron"))
		return qtTrId("schedule_rule_cron_fmt").arg(item.value(QStringLiteral("expression")).toString(),
			item.value(QStringLiteral("timeZone")).toString());
	if (kind == QLatin1String("rrule"))
		return item.value(QStringLiteral("rrule")).toString();
	return kind;
}

QString scheduleRelativeText(const QDateTime& when)
{
	if (!when.isValid())
		return QString();
	const qint64 seconds = QDateTime::currentDateTime().secsTo(when);
	if (seconds < 0)
		return qtTrId("schedule_relative_expired");
	if (seconds < 60)
		return qtTrId("schedule_relative_seconds_fmt").arg(seconds);
	if (seconds < 3600)
		return qtTrId("schedule_relative_minutes_fmt").arg(seconds / 60);
	if (seconds < 86400)
		return qtTrId("schedule_relative_hours_fmt").arg(seconds / 3600);
	return qtTrId("schedule_relative_days_fmt").arg(seconds / 86400);
}
}   // namespace

ScheduleController::ScheduleController(DshApiClient* api, SessionListModel* sessions, QObject* parent)
	: QObject(parent)
	, m_api(api)
	, m_sessions(sessions)
{
}

void ScheduleController::refresh()
{
	if (!m_api) {
		m_tasks.clear();
		m_busy = false;
		m_status = qtTrId("schedule_server_not_ready");
		emit changed();
		return;
	}

	m_busy = true;
	m_status = qtTrId("schedule_loading");
	emit changed();

	m_api->callMethodValue(QStringLiteral("schedule/catalog"), {},
		[this](const QJsonValue& value) {
			const QJsonArray items = value.toArray();
			QVariantList list;
			list.reserve(items.size());
			for (const QJsonValue& raw : items) {
				const QJsonObject item = raw.toObject();
				// 0.3.0：目标会话放在 target 里（旧服务端仍在顶层 sessionId）。
				QString sessionId = item.value(QStringLiteral("target")).toObject()
					.value(QStringLiteral("sessionId")).toString();
				if (sessionId.isEmpty())
					sessionId = item.value(QStringLiteral("sessionId")).toString();
				QString sessionTitle;
				if (m_sessions) {
					for (int row = 0; row < m_sessions->rowCount(); ++row) {
						const QModelIndex index = m_sessions->index(row, 0);
						if (m_sessions->data(index, SessionListModel::SessionIdRole).toString() == sessionId) {
							sessionTitle = m_sessions->data(index, SessionListModel::TitleRole).toString();
							break;
						}
					}
				}

				const QString status = item.value(QStringLiteral("status")).toString();
				const bool active = status == QLatin1String("active");
				const QDateTime utc = QDateTime::fromString(item.value(QStringLiteral("scheduledAt")).toString(), Qt::ISODate);
				const QDateTime local = utc.toLocalTime();
				const QString dateFormat = qtTrId("schedule_datetime_fmt");

				QVariantMap row;
				row.insert(QStringLiteral("id"), item.value(QStringLiteral("id")).toString());
				row.insert(QStringLiteral("kind"), item.value(QStringLiteral("kind")).toString());
				row.insert(QStringLiteral("title"), item.value(QStringLiteral("title")).toString());
				row.insert(QStringLiteral("prompt"), item.value(QStringLiteral("prompt")).toString());
				row.insert(QStringLiteral("sessionId"), sessionId);
				row.insert(QStringLiteral("sessionTitle"),
					sessionTitle.isEmpty() ? qtTrId("schedule_untitled_session") : sessionTitle);
				row.insert(QStringLiteral("status"), status);
				row.insert(QStringLiteral("active"), active);
				row.insert(QStringLiteral("statusText"),
					active ? qtTrId("schedule_status_active") : qtTrId("schedule_status_inactive"));
				row.insert(QStringLiteral("ruleText"), scheduleRuleText(item));
				row.insert(QStringLiteral("scheduledAt"), item.value(QStringLiteral("scheduledAt")).toString());
				row.insert(QStringLiteral("nextText"),
					local.isValid() ? local.toString(dateFormat) : QString());
				row.insert(QStringLiteral("nextRelative"),
					active ? scheduleRelativeText(local) : qtTrId("schedule_status_inactive"));
				const QJsonObject last = item.value(QStringLiteral("lastDelivery")).toObject();
				const QString deliveredAt = last.value(QStringLiteral("deliveredAt")).toString();
				const QDateTime delivered = QDateTime::fromString(deliveredAt, Qt::ISODate);
				row.insert(QStringLiteral("lastDeliveryText"),
					delivered.isValid() ? delivered.toLocalTime().toString(dateFormat) : QString());
				list.append(row);
			}

			std::sort(list.begin(), list.end(), [](const QVariant& a, const QVariant& b) {
				const QVariantMap left = a.toMap();
				const QVariantMap right = b.toMap();
				const bool leftActive = left.value(QStringLiteral("active")).toBool();
				const bool rightActive = right.value(QStringLiteral("active")).toBool();
				if (leftActive != rightActive)
					return leftActive;
				return left.value(QStringLiteral("scheduledAt")).toString()
					< right.value(QStringLiteral("scheduledAt")).toString();
			});

			m_tasks = list;
			m_busy = false;
			m_status = list.isEmpty() ? qtTrId("schedule_empty") : QString();
			emit changed();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Schedule] schedule/catalog failed:" << error.code << error.message;
			m_busy = false;
			m_status = qtTrId("schedule_load_failed");
			emit changed();
		});
}

void ScheduleController::removeTask(const QString& id, const QString& sessionId)
{
	Q_UNUSED(sessionId);   // 0.3.0 的 schedule 管理按 id 寻址宿主任务，不再按会话删除
	if (id.isEmpty() || !m_api)
		return;

	QJsonObject request;
	request.insert(QStringLiteral("id"), id);
	request.insert(QStringLiteral("action"), QStringLiteral("delete"));
	QJsonObject args;
	args.insert(QStringLiteral("request"), request);

	m_busy = true;
	emit changed();
	m_api->callMethod(QStringLiteral("schedule/edit"), args,
		[this](const QJsonObject&) {
			m_busy = false;
			refresh();
		},
		[this](const DshApiClient::RpcError& error) {
			qWarning().noquote() << "[Schedule] schedule/edit(delete) failed:" << error.code << error.message;
			m_busy = false;
			m_status = qtTrId("schedule_delete_failed");
			emit changed();
		});
}
