#include "ReminderService.h"
#include "../ConfigManager/ConfigManager.h"
#include "../ProfileManager/ProfileManager.h"
#include "../DateSchedule/DateSchedule.h"

#include <QScopeGuard>
#include <QTimeZone>
#include <QMap>
#include <algorithm>
#include <utility>

namespace {
constexpr qint64 kMaximumEventGapMs = 5000;
constexpr qint64 kMaxIdleIntervalMs = 2000;
constexpr qint64 kTimerSlackMs = 5;
constexpr qint64 kMidnightWaitMs = 50;

bool continuous(const QDateTime& previous, const QDateTime& now)
{
    if (!previous.isValid() || !now.isValid() || previous.timeZone() != now.timeZone()) return false;
    const auto elapsed = previous.msecsTo(now);
    return elapsed > 0 && elapsed <= kMaximumEventGapMs;
}

QString ruleKey(const ReminderRule& rule) { return QStringLiteral("rule/") + rule.id; }
QMap<QString, QJsonObject> signatures(const ReminderConfig& config, const QList<ReminderRule>& rules)
{
    QMap<QString, QJsonObject> result;
    result.insert(QStringLiteral("builtin/start"), {{QStringLiteral("enabled"), config.classStarted}, {QStringLiteral("text"), config.startedText}});
    result.insert(QStringLiteral("builtin/end"), {{QStringLiteral("enabled"), config.classEnded}, {QStringLiteral("text"), config.endedText}});
    result.insert(QStringLiteral("builtin/soon"), {{QStringLiteral("enabled"), config.startingSoon}, {QStringLiteral("text"), config.soonText}, {QStringLiteral("minutes"), config.advanceMinutes}});
    const auto audio = Reminders::toJson(config).value(QStringLiteral("audio")).toObject();
    const QStringList types{QStringLiteral("started"), QStringLiteral("ended"), QStringLiteral("soon")};
    const QStringList keys{QStringLiteral("builtin/start"), QStringLiteral("builtin/end"), QStringLiteral("builtin/soon")};
    for (int i = 0; i < 3; ++i) result[keys[i]].insert(QStringLiteral("audio"), audio.value(types[i]));
    for (const auto& rule : rules) result.insert(ruleKey(rule), Reminders::toJson(QList<ReminderRule>{rule}).first().toObject());
    return result;
}
}

ReminderService::ReminderService(CourseRefreshService* courses, QObject* parent)
    : ReminderService(courses, [] { return QDateTime::currentDateTime(); }, parent) {}

ReminderService::ReminderService(CourseRefreshService* courses, CourseRefreshService::Clock clock, QObject* parent)
    : QObject(parent), courses_(courses), clock_(std::move(clock)), timer_(new QTimer(this))
{
    if (!clock_) clock_ = [] { return QDateTime::currentDateTime(); };
    qRegisterMetaType<ReminderNotification>();
    timer_->setSingleShot(true);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &ReminderService::refresh);
    connect(courses_, &CourseRefreshService::tableChanged, this, &ReminderService::tableChanged);
    connect(&ConfigManager::instance(), &ConfigManager::committed, this, &ReminderService::reloadSettings);
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, &ReminderService::reloadSettings);
    reloadSettings();
}

void ReminderService::start()
{
    if (running_) return;
    running_ = true;
    const QDateTime now = clock_();
    previous_ = now;
    scheduleNextTimer(now);
}

void ReminderService::stop()
{
    running_ = false;
    timer_->stop();
    previous_ = {};
    emit invalidated({QStringLiteral("*")}, true);
}

void ReminderService::tableChanged()
{
    const auto& next = courses_->table();
    const bool changed = table_.date != next.date || table_.valid != next.valid ||
        table_.sourceWeekday != next.sourceWeekday || !DateSchedule::sameClasses(table_.classes, next.classes) ||
        table_.subjects.size() != next.subjects.size() ||
        !std::equal(table_.subjects.cbegin(), table_.subjects.cend(), next.subjects.cbegin(), next.subjects.cend(),
            [](const Subject& a, const Subject& b) { return a.name == b.name; });
    table_ = next;
    scheduleDirty_ = true;
    ++revision_;
    const auto now = clock_();
    // Preserve the unprocessed midnight boundary until both timers have advanced.
    if (previous_.date().addDays(1) != next.date || next.date != now.date() || !continuous(previous_, now))
        previous_ = now;
    if (changed) emit invalidated({QStringLiteral("*")}, true);
    if (running_ && refreshDepth_ == 0) scheduleNextTimer(now);
}

void ReminderService::reloadSettings()
{
    const auto& config = ConfigManager::instance().config();
    const auto& rules = ProfileManager::instance().profile().reminderRules;
    const auto before = signatures(config_, rules_);
    const auto after = signatures(config.reminderConfig, rules);
    config_.audio = config.reminderConfig.audio;
    if (before == after && config_.enable == config.reminderConfig.enable && barEnabled_ == config.courseBarConfig.enable) return;
    const bool globalChange = config_.enable != config.reminderConfig.enable || barEnabled_ != config.courseBarConfig.enable;
    config_ = config.reminderConfig;
    rules_ = rules;
    barEnabled_ = config.courseBarConfig.enable;
    scheduleDirty_ = true;
    const auto generation = ++revision_;
    const auto now = clock_();
    previous_ = now;
    if (globalChange)
        emit invalidated({QStringLiteral("*")}, true);
    for (auto it = before.cbegin(); it != before.cend(); ++it) {
        if (generation != revision_) return;
        if (!after.contains(it.key()) || after.value(it.key()) != it.value()) {
            const bool disabled = !after.contains(it.key()) || !after.value(it.key()).value(QStringLiteral("enabled")).toBool();
            emit invalidated({it.key()}, disabled);
        }
    }
    if (running_ && refreshDepth_ == 0) scheduleNextTimer(now);
}

QList<ReminderNotification> ReminderService::schedule(const CourseRefreshService::TableSnapshot& table,
    const ReminderConfig& config, const QList<ReminderRule>& rules, const QTimeZone& zone)
{
    QList<ReminderNotification> result;
    if (!config.enable || !table.valid || !table.date.isValid()) return result;
    const auto add = [&](const QString& key, const QString& text, const QDateTime& when, int index, int soundIndex = -1) {
        if (!when.isValid() || when.date() != table.date) return;
        QString occurrence = key + QLatin1Char('/') + table.date.toString(Qt::ISODate);
        if (index >= 0) {
            const auto& course = table.classes[index];
            occurrence += QLatin1Char('/') + course.startTime.toString(Qt::ISODate) + QLatin1Char('/') + course.endTime.toString(Qt::ISODate);
        }
        occurrence += QLatin1Char('/') + QString::number(when.toMSecsSinceEpoch());
        ReminderNotification item{key, occurrence, text, when, table.revision, 0, index};
        if (soundIndex >= 0) {
            item.soundIndex = soundIndex;
            const auto& t = config.audio.types[soundIndex];
            item.speechText = t.ttsText.trimmed().isEmpty() ? text :
                Reminders::render(t.ttsText, table.classes[index].subject, index + 1);
        }
        result.append(item);
    };
    for (qsizetype i = 0; i < table.classes.size(); ++i) {
        const auto& course = table.classes[i];
        const QDateTime start(table.date, course.startTime, zone), end(table.date, course.endTime, zone);
        if (config.classStarted) add(QStringLiteral("builtin/start"), Reminders::render(config.startedText, course.subject, int(i + 1)), start, int(i), 0);
        if (config.classEnded) add(QStringLiteral("builtin/end"), Reminders::render(config.endedText, course.subject, int(i + 1)), end, int(i), 1);
        if (config.startingSoon) add(QStringLiteral("builtin/soon"), Reminders::render(config.soonText, course.subject, int(i + 1)), start.addSecs(-config.advanceMinutes * 60), int(i), 2);
    }
    for (const auto& rule : rules) {
        if (!rule.enabled || !rule.weekdays.contains(table.sourceWeekday)) continue;
        if (rule.course == ReminderRule::Course::Subject &&
            std::none_of(table.subjects.cbegin(), table.subjects.cend(), [&](const Subject& s) { return s.name == rule.subject; })) continue;
        const auto matches = [&](qsizetype i) {
            return rule.course == ReminderRule::Course::Any ||
                (rule.course == ReminderRule::Course::Subject && table.classes[i].subject == rule.subject) ||
                (rule.course == ReminderRule::Course::Period && i + 1 == rule.period);
        };
        if (rule.timing == ReminderRule::Timing::Fixed) {
            bool matched = rule.course == ReminderRule::Course::Any;
            for (qsizetype i = 0; i < table.classes.size(); ++i) matched |= matches(i);
            if (matched) add(ruleKey(rule), rule.text, QDateTime(table.date, rule.time, zone), -1);
        } else {
            for (qsizetype i = 0; i < table.classes.size(); ++i) {
                if (!matches(i)) continue;
                const auto& c = table.classes[i];
                const QDateTime boundary(table.date, rule.timing == ReminderRule::Timing::Start ? c.startTime : c.endTime, zone);
                add(ruleKey(rule), Reminders::render(rule.text, c.subject, int(i + 1)), boundary.addSecs(rule.offsetMinutes * 60), int(i));
            }
        }
    }
    std::stable_sort(result.begin(), result.end(), [](const auto& a, const auto& b) { return a.scheduledTime < b.scheduledTime; });
    return result;
}

void ReminderService::ensureScheduleCache(const QDate& date, const QTimeZone& zone)
{
    const auto& currentTable = courses_->table();
    if (!scheduleDirty_ && cachedDate_ == date && cachedTableRevision_ == currentTable.revision &&
        cachedSettingsRevision_ == revision_ && cachedZone_ == zone)
        return;
    cachedSchedule_ = schedule(currentTable, config_, {}, zone);
    cachedDate_ = date;
    cachedTableRevision_ = currentTable.revision;
    cachedSettingsRevision_ = revision_;
    cachedZone_ = zone;
    scheduleDirty_ = false;
}

void ReminderService::scheduleNextTimer(const QDateTime& now, bool waitingForMidnightTable)
{
    if (!running_) return;
    if (waitingForMidnightTable) {
        timer_->setTimerType(Qt::PreciseTimer);
        timer_->start(static_cast<int>(kMidnightWaitMs));
        return;
    }
    if (!now.isValid()) {
        timer_->setTimerType(Qt::CoarseTimer);
        timer_->start(static_cast<int>(kMaxIdleIntervalMs));
        return;
    }

    qint64 delay = kMaxIdleIntervalMs;
    bool precise = false;
    auto consider = [&](qint64 ms) {
        if (ms <= 0) return;
        const qint64 target = ms + kTimerSlackMs;
        if (target <= delay) {
            delay = target;
            precise = true;
        }
    };

    const QDate date = now.date();
    const QDateTime nextMidnight(date.addDays(1), QTime(0, 0), now.timeZone());
    if (nextMidnight.isValid()) {
        const qint64 toMidnight = now.msecsTo(nextMidnight);
        if (toMidnight > 0 && toMidnight <= kMaximumEventGapMs)
            consider(toMidnight);
    }

    if (barEnabled_ && config_.enable && courses_->table().date == date) {
        ensureScheduleCache(date, now.timeZone());
        const auto& alreadyDelivered = delivered_.value(date);
        for (const auto& item : std::as_const(cachedSchedule_)) {
            if (item.scheduledTime <= now) continue;
            if (alreadyDelivered.contains(item.occurrence)) continue;
            const qint64 toItem = now.msecsTo(item.scheduledTime);
            if (toItem > 0 && toItem <= kMaximumEventGapMs) consider(toItem);
            break;
        }
    }

    timer_->setTimerType(precise ? Qt::PreciseTimer : Qt::CoarseTimer);
    timer_->start(static_cast<int>(qBound<qint64>(1, delay, kMaxIdleIntervalMs)));
}

void ReminderService::refresh()
{
    ++refreshDepth_;
    bool waitingForMidnightTable = false;
    const auto guard = qScopeGuard([this, &waitingForMidnightTable] {
        --refreshDepth_;
        if (refreshDepth_ == 0 && running_) scheduleNextTimer(clock_(), waitingForMidnightTable);
    });

    const QDateTime now = clock_();
    const auto previous = previous_;
    const auto date = now.date();
    // A brief clock correction across midnight must not erase the new day's deliveries.
    const bool nearMidnightRollback = date.addDays(1) == newestDate_ &&
        now.addMSecs(kMaximumEventGapMs).date() == newestDate_;
    if (date.isValid() && date != newestDate_ && !nearMidnightRollback) {
        newestDate_ = date;
        delivered_.removeIf([date](auto it) { return it.key() != date && it.key() != date.addDays(-1); });
    }
    const bool inRange = continuous(previous, now);
    if (inRange && previous.date().addDays(1) == date && courses_->table().date != date) {
        waitingForMidnightTable = true;
        return;
    }
    previous_ = now;
    if (!inRange || !barEnabled_ || courses_->table().date != date) return;
    const auto generation = revision_;
    const auto tableRevision = courses_->table().revision;
    ensureScheduleCache(date, now.timeZone());
    const auto pending = cachedSchedule_;
    for (auto item : pending) {
        if (generation != revision_ || tableRevision != courses_->table().revision) break;
        if (previous < item.scheduledTime && item.scheduledTime <= now && !delivered_[date].contains(item.occurrence)) {
            delivered_[date].insert(item.occurrence);
            item.revision = revision_;
            emit notification(item);
        }
    }
}
