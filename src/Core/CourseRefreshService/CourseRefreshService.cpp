#include "CourseRefreshService.h"
#include <QLoggingCategory>
#include "../ProfileManager/ProfileManager.h"
#include "../DateSchedule/DateSchedule.h"

#include <QScopeGuard>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcCourseRefresh, "ctx.coursebar")

// Keep idle wakes below kMaximumEventGapMs so clock jumps and sleep resume are noticed safely.
constexpr qint64 kMaxIdleIntervalMs = 2000;
constexpr qint64 kTimerSlackMs = 5;
constexpr qint64 kMaxSoonReminderSeconds = 86399;
// Resume and large clock corrections synchronize state without replaying events.
constexpr qint64 kMaximumEventGapMs = 5000;

bool sameState(const CourseRefreshService::State& left,
               const CourseRefreshService::State& right)
{
    return left.tableRevision == right.tableRevision && left.phase == right.phase &&
           left.currentClassIndex == right.currentClassIndex &&
           left.nextClassIndex == right.nextClassIndex &&
           left.countdownTarget == right.countdownTarget &&
           left.remainingSeconds == right.remainingSeconds &&
           left.durationSeconds == right.durationSeconds;
}
} // namespace

CourseRefreshService::CourseRefreshService(QObject* parent)
    : CourseRefreshService([] { return QDateTime::currentDateTime(); }, parent)
{
}

CourseRefreshService::CourseRefreshService(Clock clock, QObject* parent)
    : QObject(parent), timer_(new QTimer(this)), clock_(std::move(clock))
{
    if (!clock_) clock_ = [] { return QDateTime::currentDateTime(); };
    qRegisterMetaType<TableSnapshot>();
    qRegisterMetaType<State>();
    qRegisterMetaType<Event>();
    timer_->setSingleShot(true);
    timer_->setTimerType(Qt::PreciseTimer);
    connect(timer_, &QTimer::timeout, this, &CourseRefreshService::refresh);
}

void CourseRefreshService::setSoonReminderSeconds(qint64 seconds)
{
    Q_ASSERT(QThread::currentThread() == thread());
    const qint64 clamped = qBound<qint64>(0, seconds, kMaxSoonReminderSeconds);
    if (soonReminderSeconds_ == clamped) return;
    soonReminderSeconds_ = clamped;
    if (running_ && refreshDepth_ == 0) {
        const QDateTime now = clock_();
        if (now.isValid()) scheduleNextTick(now);
    }
}

void CourseRefreshService::setWeekScheduleIndex(int index)
{
    if (weekScheduleIndex_ == index) return;
    weekScheduleIndex_ = index;
    reloadTable();
}

void CourseRefreshService::setWeekReferenceDate(const QDate& date)
{
    const QDate monday = date.isValid() ? date.addDays(1 - date.dayOfWeek()) : QDate{};
    if (weekOneMonday_ == monday) return;
    weekOneMonday_ = monday;
    reloadTable();
}

void CourseRefreshService::setTemporaryWeekday(int weekday)
{
    if (weekday < 1 || weekday > 7) {
        reportError(QStringLiteral("Temporary weekday must be 1..7"), "invalid_weekday");
        return;
    }
    const QDateTime now = clock_();
    if (!now.isValid()) {
        reportError(QStringLiteral("Clock returned an invalid date/time"), "invalid_clock");
        return;
    }
    temporarySchedule_.reset();
    temporaryWeekday_ = weekday;
    temporaryDate_ = now.date();
    reloadTable();
}

void CourseRefreshService::setTemporarySchedule(const DaySchedule& schedule)
{
    const QDateTime now = clock_();
    if (!now.isValid()) {
        reportError(QStringLiteral("Clock returned an invalid date/time"), "invalid_clock");
        return;
    }
    temporaryWeekday_ = 0;
    temporarySchedule_ = schedule;
    temporaryDate_ = now.date();
    reloadTable();
}

void CourseRefreshService::clearTemporarySelection()
{
    if (!temporaryDate_.isValid()) return;
    temporarySchedule_.reset();
    temporaryWeekday_ = 0;
    temporaryDate_ = {};
    reloadTable();
}

void CourseRefreshService::start()
{
    Q_ASSERT(QThread::currentThread() == thread());
    if (running_) return;
    running_ = true;
    previousTime_ = {};
    // Read the manager and publish an initial snapshot after connecting UI.
    reloadTable();
}

void CourseRefreshService::stop()
{
    Q_ASSERT(QThread::currentThread() == thread());
    running_ = false;
    timer_->stop();
    previousTime_ = {};
}

void CourseRefreshService::reloadTable()
{
    Q_ASSERT(QThread::currentThread() == thread());
    tableDirty_ = true;
    refresh();
}

void CourseRefreshService::reportError(const QString& message, const char* reason)
{
    if (lastError_ == message) return;
    lastError_ = message;
    qCWarning(lcCourseRefresh) << "Course refresh failed, reason" << reason;
    emit errorOccurred(message);
}

CourseRefreshService::TableSnapshot CourseRefreshService::resolveTable(const QDate& date) const
{
    TableSnapshot result;
    const Profile& profile = std::as_const(ProfileManager::instance()).profile();
    result.date = date;
    result.sourceWeekday = date.dayOfWeek();
    result.subjects = profile.subjects;
    auto fail = [&result](const QString& error) {
        result.valid = false;
        result.error = error;
        result.classes.clear();
        return result;
    };

    if (temporarySchedule_) {
        result.sourceWeekday = temporarySchedule_->enableDay;
        result.name = temporarySchedule_->name;
        result.classes = DateSchedule::sorted(temporarySchedule_->classes);
        QString error;
        if (!DateSchedule::validateClasses(result.classes, &error)) return fail(error);
    } else {
        const auto resolved = DateSchedule::resolve(profile, date, {}, temporaryWeekday_,
                                                   weekScheduleIndex_, weekOneMonday_);
        if (!resolved.valid) return fail(resolved.error);
        result.name = resolved.name;
        result.weekScheduleIndex = resolved.weekScheduleIndex;
        result.sourceWeekday = resolved.sourceWeekday;
        result.classes = resolved.classes;
    }
    return result;
}

CourseRefreshService::State CourseRefreshService::calculateState(const QDateTime& now) const
{
    State result;
    result.tableRevision = table_.revision;
    if (!table_.valid) {
        result.phase = Phase::InvalidTable;
        return result;
    }
    if (table_.classes.isEmpty()) return result;

    for (qsizetype i = 0; i < table_.classes.size(); ++i) {
        const Class& course = table_.classes[i];
        const QDateTime start(table_.date, course.startTime, now.timeZone());
        const QDateTime end(table_.date, course.endTime, now.timeZone());
        if (now < start) {
            result.phase = i == 0 ? Phase::BeforeFirstClass : Phase::Break;
            result.nextClassIndex = static_cast<int>(i);
            result.countdownTarget = start;
            if (i > 0) {
                const QDateTime previousEnd(table_.date, table_.classes[i - 1].endTime, now.timeZone());
                result.durationSeconds = previousEnd.secsTo(start);
            }
        } else if (now < end) {
            result.phase = Phase::InClass;
            result.currentClassIndex = static_cast<int>(i);
            if (i + 1 < table_.classes.size()) result.nextClassIndex = static_cast<int>(i + 1);
            result.countdownTarget = end;
            result.durationSeconds = start.secsTo(end);
        } else {
            continue;
        }
        const qint64 milliseconds = now.msecsTo(result.countdownTarget);
        result.remainingSeconds = std::max<qint64>(0, (milliseconds + 999) / 1000);
        return result;
    }
    result.phase = Phase::Finished;
    return result;
}

QList<CourseRefreshService::Event> CourseRefreshService::detectEvents(const QDateTime& now)
{
    QList<Event> events;
    if (!table_.valid || !previousTime_.isValid()) return events;
    const qint64 elapsed = previousTime_.msecsTo(now);
    if (elapsed <= 0 || elapsed > kMaximumEventGapMs || previousTime_.timeZone() != now.timeZone())
        return events;

    auto append = [this, &events, &now](qsizetype index, EventType type, const QDateTime& boundary) {
        const quint64 key = static_cast<quint64>(index) * 3 + static_cast<quint64>(type);
        if (previousTime_ < boundary && now >= boundary && !deliveredEvents_.contains(key)) {
            deliveredEvents_.insert(key);
            events.append(Event{table_.revision, type, static_cast<int>(index),
                                table_.classes[index].subject, boundary});
        }
    };
    for (qsizetype i = 0; i < table_.classes.size(); ++i) {
        const Class& course = table_.classes[i];
        const QDateTime start(table_.date, course.startTime, now.timeZone());
        const QDateTime end(table_.date, course.endTime, now.timeZone());
        if (soonReminderSeconds_ > 0 && now < start) {
            const QDateTime boundary = start.addSecs(-soonReminderSeconds_);
            if (boundary.date() == table_.date)
                append(i, EventType::ClassStartingSoon, boundary);
        }
        if (now < end) append(i, EventType::ClassStarted, start);
        append(i, EventType::ClassEnded, end);
    }
    std::stable_sort(events.begin(), events.end(), [](const Event& left, const Event& right) {
        return left.scheduledTime < right.scheduledTime;
    });
    return events;
}

void CourseRefreshService::scheduleNextTick(const QDateTime& now)
{
    if (!running_) return;
    if (!now.isValid()) {
        timer_->setTimerType(Qt::CoarseTimer);
        timer_->start(static_cast<int>(kMaxIdleIntervalMs));
        return;
    }

    qint64 delay = kMaxIdleIntervalMs;
    bool precise = false;
    auto consider = [&](qint64 ms, bool needsPrecision) {
        if (ms <= 0) return;
        const qint64 target = ms + kTimerSlackMs;
        if (target < delay) {
            delay = target;
            precise = needsPrecision;
        } else if (target == delay && needsPrecision) {
            precise = true;
        }
    };

    const QDateTime nextMidnight(now.date().addDays(1), QTime(0, 0), now.timeZone());
    if (nextMidnight.isValid()) {
        const qint64 toMidnight = now.msecsTo(nextMidnight);
        if (toMidnight > 0 && toMidnight <= kMaximumEventGapMs)
            consider(toMidnight, true);
    }

    if (table_.valid && table_.date == now.date()) {
        for (const Class& course : table_.classes) {
            const QDateTime start(table_.date, course.startTime, now.timeZone());
            const QDateTime end(table_.date, course.endTime, now.timeZone());
            if (soonReminderSeconds_ > 0 && now < start) {
                const QDateTime soon = start.addSecs(-soonReminderSeconds_);
                if (soon.date() == table_.date) {
                    const qint64 toSoon = now.msecsTo(soon);
                    if (toSoon > 0 && toSoon <= kMaximumEventGapMs)
                        consider(toSoon, true);
                }
            }
            const qint64 toStart = now.msecsTo(start);
            if (toStart > 0 && toStart <= kMaximumEventGapMs)
                consider(toStart, true);
            const qint64 toEnd = now.msecsTo(end);
            if (toEnd > 0 && toEnd <= kMaximumEventGapMs)
                consider(toEnd, true);
        }
    }

    using Phase = CourseRefreshService::Phase;
    if (state_.countdownTarget.isValid() &&
        (state_.phase == Phase::BeforeFirstClass || state_.phase == Phase::InClass || state_.phase == Phase::Break)) {
        const qint64 remainingMs = now.msecsTo(state_.countdownTarget);
        if (remainingMs > 0) {
            // remainingSeconds = ceil(remainingMs / 1000.0); the next visible tick happens at the next whole second.
            const qint64 mod = remainingMs % 1000;
            const qint64 toNextSecond = mod == 0 ? 1000 : mod;
            consider(toNextSecond, true);
        }
    }

    timer_->setTimerType(precise ? Qt::PreciseTimer : Qt::CoarseTimer);
    timer_->start(static_cast<int>(qBound<qint64>(1, delay, kMaxIdleIntervalMs)));
}

void CourseRefreshService::refresh()
{
    Q_ASSERT(QThread::currentThread() == thread());
    ++refreshDepth_;
    const auto guard = qScopeGuard([this] {
        --refreshDepth_;
        if (refreshDepth_ == 0 && running_) scheduleNextTick(clock_());
    });

    const QDateTime now = clock_();
    if (!now.isValid()) {
        previousTime_ = {};
        reportError(QStringLiteral("Clock returned an invalid date/time"), "invalid_clock");
        return;
    }
    if (temporaryDate_.isValid() && temporaryDate_ != now.date()) {
        temporarySchedule_.reset();
        temporaryWeekday_ = 0;
        temporaryDate_ = {};
        tableDirty_ = true;
    }

    const bool rebuilt = tableDirty_ || table_.date != now.date();
    if (rebuilt) {
        table_ = resolveTable(now.date());
        table_.revision = ++revision_;
        tableDirty_ = false;
        deliveredEvents_.clear();
        // detectEvents still rejects long gaps, reverse jumps and time zone changes.
        if (previousTime_.date().addDays(1) != now.date()) previousTime_ = {};
    }
    const QList<Event> events = detectEvents(now);
    const State next = calculateState(now);
    const bool changed = !hasState_ || !sameState(state_, next);
    state_ = next;
    hasState_ = true;
    previousTime_ = now;

    // Copy publication data: a direct receiver may reload the table reentrantly.
    const TableSnapshot publishedTable = table_;
    const State publishedState = state_;
    if (rebuilt) emit tableChanged(publishedTable);
    if (table_.revision != publishedTable.revision) return;
    if (changed) emit stateChanged(publishedState);
    if (table_.revision != publishedTable.revision) return;
    if (!publishedTable.valid) {
        reportError(publishedTable.error, "invalid_schedule");
    } else {
        lastError_.clear();
        for (const Event& event : events) {
            emit eventOccurred(event);
            if (table_.revision != publishedTable.revision) return;
        }
    }
}
