#include "AutomationService.h"
#include "AutomationRun.h"
#include "Platform.h"
#include "../Plugins/PluginActionRegistry.h"
#include "../ProfileManager/ProfileManager.h"
#include "../Reminders/ReminderService.h"
#include <QApplication>
#include <QWidget>
#include <utility>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <wtsapi32.h>
#endif

AutomationService::AutomationService(CourseRefreshService* courses, PluginActionRegistry* plugins, QWidget* window)
    : courses_(courses), plugins_(plugins), window_(window)
{
    connect(&timer_, &QTimer::timeout, this, &AutomationService::tick);
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, &AutomationService::reload);
}
AutomationService::~AutomationService()
{
    qApp->removeNativeEventFilter(this);
    shortcuts(false);
#ifdef Q_OS_WIN
    WTSUnRegisterSessionNotification(reinterpret_cast<HWND>(window_->winId()));
#endif
    cancel();
}
void AutomationService::start(bool switched)
{
    reload();
    qApp->installNativeEventFilter(this);
#ifdef Q_OS_WIN
    if (!WTSRegisterSessionNotification(reinterpret_cast<HWND>(window_->winId()), NOTIFY_FOR_THIS_SESSION))
        report(tr("无法监听锁屏与解锁事件"));
#endif
    timer_.start(250);
    QTimer::singleShot(0, this, [this, switched] {
        eventRules("start");
        if (switched) eventRules("switch");
    });
}
void AutomationService::report(const QString& message)
{
    qWarning().noquote() << "Automation:" << message;
    emit status(message);
}
QJsonArray AutomationService::options() const { return plugins_ ? plugins_->list() : QJsonArray{}; }
void AutomationService::reload()
{
    if (exiting_) return;
    const auto& current = ProfileManager::instance().profile().reminderRules;
    const auto updated = Reminders::toJson(current);
    const auto old = Reminders::toJson(rules_);
    if (epoch_ && updated == old) return;
    // A change to one rule must not interrupt other rules waiting for a result.
    QHash<QString, QJsonObject> signatures;
    for (const auto& item : updated) signatures.insert(item.toObject().value("id").toString(), item.toObject());
    for (const auto& item : old) {
        const auto id = item.toObject().value("id").toString();
        if (signatures.value(id) == item.toObject()) continue;
        if (auto* run = runs_.take(id)) run->cancel();
        next_.remove(id);
        last_.remove(id);
    }
    delete epoch_;
    epoch_ = new QObject(this);
    polling_.clear();
    previous_ = QDateTime::currentDateTime();
    rules_ = current;
    shortcuts(true);
}
void AutomationService::cancel()
{
    for (auto* run : std::exchange(runs_, {}))
        run->cancel();
    delete epoch_;
    epoch_ = new QObject(this);
    polling_.clear();
    next_.clear();
    last_.clear();
    previous_ = QDateTime::currentDateTime();
    scan_ = 0;
}
void AutomationService::shutdown(bool switching, std::function<void()> done)
{
    exiting_ = true;
    timer_.stop();
    shortcuts(false);
    cancel();
    done_ = std::move(done);
    if (!switching) eventRules("exit");
    if (runs_.isEmpty())
        completeExit();
    else
        QTimer::singleShot(5000, Qt::PreciseTimer, this, &AutomationService::completeExit);
}
void AutomationService::completeExit()
{
    if (!done_) return;
    cancel();
    auto done = std::exchange(done_, {});
    QTimer::singleShot(0, this, std::move(done));
}
void AutomationService::finish(AutomationRun* run)
{
    if (runs_.value(run->id) != run) return;
    runs_.remove(run->id);
    run->cancel();
    if (exiting_ && runs_.isEmpty()) completeExit();
}
void AutomationService::launch(const ReminderRule& rule, int index)
{
    if (!rule.enabled) return;
    if (runs_.contains(rule.id) || runs_.size() >= 64) {
        report(rule.name + tr("：规则正在运行或并发数已达上限"));
        return;
    }
    const auto& table = courses_->table();
    const auto flow = Automation::flow(rule);
    const auto type = flow.value("event").toString();
    if ((exiting_ && type != "exit") || (asleep_ && type != "sleep")) return;
    if (type != "schedule") {
        if (!rule.weekdays.contains(table.valid && table.date == QDate::currentDate()
                                        ? table.sourceWeekday
                                        : QDate::currentDate().dayOfWeek()))
            return;
        if (index < 0) index = courses_->state().currentClassIndex;
        if (rule.course == ReminderRule::Course::Subject &&
            (index < 0 || index >= table.classes.size() || table.classes[index].subject != rule.subject))
            return;
        if (rule.course == ReminderRule::Course::Period && index + 1 != rule.period) return;
    }
    auto* run = new AutomationRun(this, rule, index);
    runs_.insert(rule.id, run);
    emit status(rule.name + tr("：开始执行"));
    if (asleep_)
        run->runBeforeSleep();
    else
        QTimer::singleShot(0, run, &AutomationRun::step);
}
bool AutomationService::runPublished(const QJsonObject& expected, std::function<void(bool)> done)
{
    const auto id = expected.value(QStringLiteral("id")).toString();
    if (exiting_ || asleep_ || runs_.contains(id)) return false;
    for (const auto& rule : rules_) {
        if (rule.id != id || !rule.enabled || Reminders::toJson(QList<ReminderRule>{rule}).first().toObject() != expected)
            continue;
        manual(id);
        if (auto* run = runs_.value(id)) {
            run->completed = std::move(done);
            return true;
        }
    }
    return false;
}

void AutomationService::manual(const QString& id)
{
    for (const auto& r : rules_)
        if (r.id == id) {
            launch(r, courses_->state().currentClassIndex);
            return;
        }
}
void AutomationService::eventRules(const QString& type)
{
    const auto copy = rules_;
    for (const auto& r : copy)
        if (r.enabled && Automation::flow(r).value("event") == type) launch(r);
}
void AutomationService::poll(const ReminderRule& rule)
{
    if (!plugins_ || polling_.contains(rule.id)) return;
    const auto f = Automation::flow(rule);
    polling_.insert(rule.id);
    plugins_->invoke(
        f.value("plugin").toString(), f.value("id").toString(), f.value("args"), epoch_,
        [this, rule](const QJsonObject& error, const QJsonValue& result) {
            polling_.remove(rule.id);
            if (!error.isEmpty() || !result.isBool()) {
                if (!last_.contains(rule.id)) report(rule.name + tr("：插件触发器不可用或返回类型错误"));
                last_.insert(rule.id, false);
                return;
            }
            const bool edge = !last_.value(rule.id) && result.toBool();
            last_.insert(rule.id, result.toBool());
            if (edge) launch(rule);
        },
        "automation", "trigger");
}
void AutomationService::monitor()
{
    std::optional<Automation::Processes> snapshot;
    for (const auto& r : rules_) {
        if (!r.enabled) continue;
        const auto f = Automation::flow(r);
        const auto t = f.value("event").toString();
        if (t == "plugin") {
            poll(r);
            continue;
        }
        if (t != "opened" && t != "closed" && t != "fullscreen") continue;
        if (!snapshot) snapshot = Automation::processes();
        if (!snapshot->valid) continue;
        const bool on = (t == "fullscreen" ? snapshot->fullscreen : snapshot->running)
                            .contains(f.value("a").toString().toLower());
        if (last_.contains(r.id) && last_.value(r.id) != on && on == (t != "closed")) launch(r);
        last_.insert(r.id, on);
    }
}
void AutomationService::tick()
{
    if (asleep_ || exiting_) return;
    const auto now = QDateTime::currentDateTime();
    const auto previous = previous_;
    previous_ = now;
    const auto ms = now.toMSecsSinceEpoch();
    if (ms >= scan_ || scan_ - ms > 1000) {
        scan_ = ms + 1000;
        monitor();
    }
    const auto& table = courses_->table();
    // Keep the last day's keys during a short clock rollback across midnight.
    if (!deliveryDate_.isValid() || deliveryDate_ < now.date() || now.date().daysTo(deliveryDate_) > 1 ||
        (now.date() < deliveryDate_ && now.time() < QTime(23, 59, 55))) {
        deliveryDate_ = now.date();
        delivered_.clear();
    }
    if (previous.date() < now.date() && table.date != now.date() && previous.msecsTo(now) <= 5000) {
        previous_ = previous;
        return;
    }
    const bool continuous = previous < now && previous.msecsTo(now) <= 5000;
    ReminderConfig clock;
    clock.classStarted = clock.classEnded = clock.startingSoon = false;
    for (const auto& r : rules_) {
        if (!r.enabled) continue;
        const auto f = Automation::flow(r);
        const auto t = f.value("event").toString();
        const auto arg = f.value("a").toString();
        if (t == "interval") {
            bool ok = false;
            const int seconds = arg.toInt(&ok);
            if (!ok || seconds <= 0 || seconds > 86400 * 365) continue;
            const qint64 stepMs = seconds * 1000LL;
            if (!continuous || !next_.contains(r.id)) next_[r.id] = ms + stepMs;
            if (ms >= next_[r.id]) {
                next_[r.id] = ms + stepMs;
                launch(r);
            }
            continue;
        }
        if (!continuous) continue;
        auto fire = [&](QDateTime at, int index, const QString& key) {
            if (previous < at && at <= now && deliveryDate_ == now.date() && !delivered_.contains(key)) {
                delivered_.insert(key);
                launch(r, index);
            }
        };
        if (t == "date") {
            fire(QDateTime(QDate::fromString(arg, Qt::ISODate), r.time), -1, r.id);
            continue;
        }
        if (!table.valid || table.date != now.date()) continue;
        if (t == "schedule") {
            for (const auto& item : ReminderService::schedule(table, clock, {r}, now.timeZone()))
                fire(item.scheduledTime, item.classIndex, item.occurrence);
        } else if (t == "first" || t == "last" || t == "break") {
            for (int i = 0; i < table.classes.size(); ++i) {
                if (t == "first" && i != 0) continue;
                if (t == "last" && i + 1 != table.classes.size()) continue;
                if (t == "break" &&
                    (i + 1 == table.classes.size() || table.classes[i].endTime >= table.classes[i + 1].startTime))
                    continue;
                const auto time = t == "first" ? table.classes[i].startTime : table.classes[i].endTime;
                fire(QDateTime(table.date, time), i, r.id + "/" + time.toString(Qt::ISODate));
            }
        }
    }
}
