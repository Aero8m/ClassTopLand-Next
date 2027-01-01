#include "ProfileEditSession.h"
#include "../Core/Model/Automation.h"
#include "../Core/DateSchedule/DateSchedule.h"
#include "../Core/ProfileValidation/ProfileOperations.h"
#include <QSet>
#include <algorithm>

namespace {
bool fail(QString* error, const QString& text)
{
    if (error) *error = text;
    return false;
}

bool equal(const Profile& a, const Profile& b)
{
    if (Reminders::toJson(a.reminderRules) != Reminders::toJson(b.reminderRules)) return false;
    if (a.name != b.name || a.semesterStartDate != b.semesterStartDate ||
        a.activeWeekScheduleId != b.activeWeekScheduleId || a.subjects.size() != b.subjects.size() ||
        a.timeLines.size() != b.timeLines.size() || a.schedules.size() != b.schedules.size() ||
        a.dateOverrides.size() != b.dateOverrides.size()) return false;
    for (qsizetype i = 0; i < a.dateOverrides.size(); ++i) {
        const auto& x = a.dateOverrides[i]; const auto& y = b.dateOverrides[i];
        if (x.date != y.date || x.sourceWeekScheduleId != y.sourceWeekScheduleId || x.sourceWeekday != y.sourceWeekday ||
            !DateSchedule::sameClasses(x.sourceClasses, y.sourceClasses) || !DateSchedule::sameClasses(x.classes, y.classes))
            return false;
    }
    for (qsizetype i = 0; i < a.subjects.size(); ++i) {
        const auto& x = a.subjects[i]; const auto& y = b.subjects[i];
        if (x.name != y.name || x.simplifiedName != y.simplifiedName || x.teacher != y.teacher) return false;
    }
    for (qsizetype i = 0; i < a.timeLines.size(); ++i) {
        const auto& x = a.timeLines[i]; const auto& y = b.timeLines[i];
        if (x.name != y.name || x.timePoints.size() != y.timePoints.size()) return false;
        for (qsizetype j = 0; j < x.timePoints.size(); ++j)
            if (x.timePoints[j].startTime != y.timePoints[j].startTime || x.timePoints[j].endTime != y.timePoints[j].endTime) return false;
    }
    for (qsizetype i = 0; i < a.schedules.size(); ++i) {
        const auto& x = a.schedules[i]; const auto& y = b.schedules[i];
        if (x.id != y.id || x.name != y.name || x.mode != y.mode || x.daySchedules.size() != y.daySchedules.size()) return false;
        for (qsizetype j = 0; j < x.daySchedules.size(); ++j) {
            const auto& xd = x.daySchedules[j]; const auto& yd = y.daySchedules[j];
            if (xd.name != yd.name || xd.enableDay != yd.enableDay || xd.classes.size() != yd.classes.size()) return false;
            for (qsizetype k = 0; k < xd.classes.size(); ++k)
                if (xd.classes[k].subject != yd.classes[k].subject || xd.classes[k].startTime != yd.classes[k].startTime ||
                    xd.classes[k].endTime != yd.classes[k].endTime) return false;
        }
    }
    return true;
}
bool validRange(const QTime& start, const QTime& end) { return start.isValid() && end.isValid() && start < end; }

QList<TimeLinePoint> sortedPoints(QList<TimeLinePoint> points)
{
    std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) {
        return a.startTime != b.startTime ? a.startTime < b.startTime : a.endTime < b.endTime;
    });
    return points;
}

QString weekdayShortName(int weekday)
{
    static const QString names[] = {
        QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"),
        QStringLiteral("周四"), QStringLiteral("周五"), QStringLiteral("周六"), QStringLiteral("周日")
    };
    return weekday >= 1 && weekday <= 7 ? names[weekday - 1] : QStringLiteral("星期 %1").arg(weekday);
}

QString formatWeekdays(QList<int> days)
{
    std::sort(days.begin(), days.end());
    days.erase(std::unique(days.begin(), days.end()), days.end());
    QStringList parts;
    for (int i = 0; i < days.size();) {
        int j = i;
        while (j + 1 < days.size() && days[j + 1] == days[j] + 1) ++j;
        const int length = j - i + 1;
        if (length >= 3)
            parts.append(ProfileEditSession::tr("%1至%2").arg(weekdayShortName(days[i]), weekdayShortName(days[j])));
        else
            for (int k = i; k <= j; ++k) parts.append(weekdayShortName(days[k]));
        i = j + 1;
    }
    return parts.join(QStringLiteral("、"));
}

QString weekDisplayName(const WeekSchedule& week, int index)
{
    const QString name = week.name.trimmed();
    return name.isEmpty() ? ProfileEditSession::tr("未命名课表 %1").arg(index + 1) : name;
}
}

ProfileEditSession::ProfileEditSession(QObject* parent) : QObject(parent) {}

void ProfileEditSession::notifyChanged()
{
    // Draft deletion has no effect on the live profile until the draft is saved.
    const bool selectedExists = std::any_of(draft_.schedules.cbegin(), draft_.schedules.cend(),
        [this](const auto& week) { return week.id == draft_.activeWeekScheduleId; });
    if (!selectedExists) draft_.activeWeekScheduleId.clear();
    dirty_ = !equal(draft_, saved_);
    emit changed();
}

void ProfileEditSession::reset(const Profile& profile)
{
    ++resetRevision_;
    subjectRenames_.clear();
    saved_ = draft_ = profile;
    dirty_ = false;
    emit changed();
    emit draftReset();
}

void ProfileEditSession::markSaved() { saved_ = draft_; subjectRenames_.clear(); dirty_ = false; emit changed(); }
void ProfileEditSession::discard() { reset(saved_); }

void ProfileEditSession::syncActiveWeekSchedule(const QString& id)
{
    saved_.activeWeekScheduleId = id;
    draft_.activeWeekScheduleId = id;
    notifyChanged();
}

void ProfileEditSession::syncDateOverrides(const QList<DateScheduleOverride>& records)
{
    saved_.dateOverrides = records;
    draft_.dateOverrides = records;
    ProfileOperations::remapDateSubjects(draft_.dateOverrides, subjectRenames_);
    notifyChanged();
}

void ProfileEditSession::syncReminderRules(const QList<ReminderRule>& rules)
{
    saved_.reminderRules = rules;
    draft_.reminderRules = rules;
    // Remap once against saved names: chained renames and swaps must not cascade.
    for (auto& rule : draft_.reminderRules) {
        Automation::rename(rule.automation, subjectRenames_);
        if (rule.course == ReminderRule::Course::Subject && subjectRenames_.contains(rule.subject))
            rule.subject = subjectRenames_.value(rule.subject);
    }
    notifyChanged();
}

bool ProfileEditSession::validateTimePoints(const QList<TimeLinePoint>& points, QString* error)
{
    if (error) error->clear();
    auto sorted = points;
    for (const auto& point : sorted)
        if (!validRange(point.startTime, point.endTime)) return fail(error, tr("开始时间必须早于结束时间，且不能跨日"));
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.startTime < b.startTime; });
    for (int i = 1; i < sorted.size(); ++i)
        if (sorted[i].startTime < sorted[i - 1].endTime) return fail(error, tr("时间线时段重叠"));
    return true;
}

bool ProfileEditSession::equivalentTimePoints(const QList<TimeLinePoint>& a, const QList<TimeLinePoint>& b)
{
    if (a.size() != b.size()) return false;
    const auto left = sortedPoints(a);
    const auto right = sortedPoints(b);
    for (qsizetype i = 0; i < left.size(); ++i) {
        if (left[i].startTime != right[i].startTime || left[i].endTime != right[i].endTime) return false;
    }
    return true;
}

QString ProfileEditSession::suggestUniqueTimeLineName(const QList<TimeLine>& existing, const QString& baseName)
{
    QSet<QString> names;
    for (const auto& line : existing) names.insert(line.name.trimmed());
    const QString base = baseName.trimmed().isEmpty() ? tr("时间线") : baseName.trimmed();
    if (!names.contains(base)) return base;
    for (int suffix = 2; ; ++suffix) {
        const QString candidate = tr("%1 %2").arg(base).arg(suffix);
        if (!names.contains(candidate)) return candidate;
    }
}

bool ProfileEditSession::suggestDuplicatedPoint(const QList<TimeLinePoint>& points, int sourceIndex,
                                                TimeLinePoint* out, QString* error)
{
    if (!out) return fail(error, tr("内部参数无效"));
    if (sourceIndex < 0 || sourceIndex >= points.size()) return fail(error, tr("请选择要复制的时段"));
    if (!validateTimePoints(points, error)) return false;

    const auto& source = points[sourceIndex];
    const int duration = source.startTime.secsTo(source.endTime);
    const int sourceStart = QTime(0, 0).secsTo(source.startTime);
    const int sourceEnd = QTime(0, 0).secsTo(source.endTime);
    constexpr int maxSecond = 86399;

    const auto sorted = sortedPoints(points);
    // Prefer the first free gap at or after the selected period's end.
    int candidateStart = sourceEnd;
    for (const auto& point : sorted) {
        const int s = QTime(0, 0).secsTo(point.startTime);
        const int e = QTime(0, 0).secsTo(point.endTime);
        if (e <= candidateStart) continue;
        if (s >= candidateStart + duration) {
            *out = TimeLinePoint(QTime(0, 0).addSecs(candidateStart),
                                 QTime(0, 0).addSecs(candidateStart + duration));
            return true;
        }
        candidateStart = qMax(candidateStart, e);
    }
    if (candidateStart + duration <= maxSecond) {
        *out = TimeLinePoint(QTime(0, 0).addSecs(candidateStart),
                             QTime(0, 0).addSecs(candidateStart + duration));
        return true;
    }

    // Fall back to the free gap closest before the selected period's start.
    int cursor = 0;
    int bestEnd = -1;
    for (const auto& point : sorted) {
        const int s = QTime(0, 0).secsTo(point.startTime);
        const int e = QTime(0, 0).secsTo(point.endTime);
        if (s >= sourceStart) break;
        if (s - cursor >= duration) bestEnd = s;
        cursor = qMax(cursor, e);
    }
    if (sourceStart - cursor >= duration) bestEnd = sourceStart;
    if (bestEnd >= duration) {
        *out = TimeLinePoint(QTime(0, 0).addSecs(bestEnd - duration),
                             QTime(0, 0).addSecs(bestEnd));
        return true;
    }
    return fail(error, tr("当天剩余空间不足，无法按原时长复制该时段"));
}

ProfileEditSession::TimeLineBuildResult ProfileEditSession::previewTimeLinesFromSchedules(const Profile& profile,
                                                                                          int weekIndex)
{
    TimeLineBuildResult result;
    int startWeek = 0;
    int endWeek = int(profile.schedules.size());
    if (weekIndex != -1) {
        if (weekIndex < 0 || weekIndex >= profile.schedules.size()) return result;
        startWeek = weekIndex;
        endWeek = weekIndex + 1;
    }
    const bool multiWeek = (endWeek - startWeek) > 1;

    struct WeekDays
    {
        int week = 0;
        QList<int> days;
    };
    struct Group
    {
        QList<TimeLinePoint> points;
        QList<WeekDays> weekDays;
    };
    QList<Group> groups;

    for (int w = startWeek; w < endWeek; ++w) {
        const auto& week = profile.schedules[w];
        const QString weekName = weekDisplayName(week, w);
        QList<int> dayOrder;
        dayOrder.reserve(week.daySchedules.size());
        for (int d = 0; d < week.daySchedules.size(); ++d) dayOrder.append(d);
        std::stable_sort(dayOrder.begin(), dayOrder.end(), [&week](int a, int b) {
            return week.daySchedules[a].enableDay < week.daySchedules[b].enableDay;
        });

        for (int d : dayOrder) {
            const auto& day = week.daySchedules[d];
            if (day.enableDay < 1 || day.enableDay > 7) {
                result.skippedDays.append(tr("%1 · %2：星期编号无效").arg(weekName, day.name.trimmed().isEmpty()
                    ? tr("未命名日课表") : day.name.trimmed()));
                continue;
            }
            if (day.classes.isEmpty()) {
                ++result.emptyDayCount;
                continue;
            }
            QList<TimeLinePoint> points;
            points.reserve(day.classes.size());
            for (const auto& course : day.classes) points.append(TimeLinePoint(course.startTime, course.endTime));
            QString reason;
            if (!validateTimePoints(points, &reason)) {
                result.skippedDays.append(tr("%1 · %2：%3").arg(weekName, weekdayShortName(day.enableDay), reason));
                continue;
            }
            points = sortedPoints(std::move(points));
            int match = -1;
            for (int g = 0; g < groups.size(); ++g) {
                if (equivalentTimePoints(groups[g].points, points)) {
                    match = g;
                    break;
                }
            }
            if (match < 0) {
                match = int(groups.size());
                groups.append({std::move(points), {}});
            }
            auto& weekDays = groups[match].weekDays;
            if (!weekDays.isEmpty() && weekDays.last().week == w) {
                if (!weekDays.last().days.contains(day.enableDay))
                    weekDays.last().days.append(day.enableDay);
            } else {
                weekDays.append(WeekDays{w, {day.enableDay}});
            }
        }
    }

    QList<TimeLine> reservedNames = profile.timeLines;
    QList<TimeLine> batchNames;
    for (int i = 0; i < groups.size(); ++i) {
        const auto& group = groups[i];
        BuiltTimeLineCandidate candidate;
        candidate.timePoints = group.points;
        for (const auto& existing : profile.timeLines) {
            if (equivalentTimePoints(existing.timePoints, group.points)) {
                candidate.existsInDraft = true;
                candidate.existingName = existing.name;
                break;
            }
        }

        for (const auto& entry : group.weekDays) {
            const QString dayRange = formatWeekdays(entry.days);
            if (multiWeek)
                candidate.sources.append(tr("%1 · %2").arg(weekDisplayName(profile.schedules[entry.week], entry.week), dayRange));
            else
                candidate.sources.append(dayRange);
        }

        QString baseName;
        if (group.weekDays.size() == 1) {
            const auto& only = group.weekDays.first();
            const QString dayRange = formatWeekdays(only.days);
            baseName = multiWeek
                ? tr("%1 · %2").arg(weekDisplayName(profile.schedules[only.week], only.week), dayRange)
                : dayRange;
        } else {
            auto firstDays = group.weekDays.first().days;
            std::sort(firstDays.begin(), firstDays.end());
            bool sameDays = true;
            for (int k = 1; k < group.weekDays.size(); ++k) {
                auto otherDays = group.weekDays[k].days;
                std::sort(otherDays.begin(), otherDays.end());
                if (otherDays != firstDays) {
                    sameDays = false;
                    break;
                }
            }
            baseName = sameDays ? formatWeekdays(firstDays) : tr("作息 %1").arg(i + 1);
        }

        if (candidate.existsInDraft) {
            candidate.suggestedName = suggestUniqueTimeLineName(batchNames, baseName);
        } else {
            candidate.suggestedName = suggestUniqueTimeLineName(reservedNames, baseName);
            reservedNames.append(TimeLine(candidate.suggestedName));
        }
        batchNames.append(TimeLine(candidate.suggestedName));
        result.candidates.append(std::move(candidate));
    }
    return result;
}

bool ProfileEditSession::duplicateTimeLine(int sourceIndex, const QString& newName, QString* error)
{
    if (sourceIndex < 0 || sourceIndex >= draft_.timeLines.size()) return fail(error, tr("时间线不存在"));
    const QString name = newName.trimmed();
    if (name.isEmpty()) return fail(error, tr("时间线名称不能为空"));
    TimeLine copy(name);
    copy.timePoints = draft_.timeLines[sourceIndex].timePoints;
    draft_.timeLines.append(std::move(copy));
    notifyChanged();
    return true;
}

bool ProfileEditSession::applyBuiltTimeLines(const QList<TimeLine>& lines, bool replaceAll, QString* error)
{
    if (lines.isEmpty()) return fail(error, tr("请至少选择一条时间线"));
    QList<TimeLine> normalized;
    normalized.reserve(lines.size());
    for (const auto& line : lines) {
        const QString name = line.name.trimmed();
        if (name.isEmpty()) return fail(error, tr("时间线名称不能为空"));
        if (!validateTimePoints(line.timePoints, error)) return false;
        TimeLine item(name);
        item.timePoints = sortedPoints(line.timePoints);
        normalized.append(std::move(item));
    }
    if (replaceAll)
        draft_.timeLines = std::move(normalized);
    else
        draft_.timeLines.append(normalized);
    notifyChanged();
    return true;
}

bool ProfileEditSession::replaceTimePoints(int lineIndex, const QList<TimeLinePoint>& points, QString* error)
{
    if (lineIndex < 0 || lineIndex >= draft_.timeLines.size()) return fail(error, tr("时间线不存在"));
    if (!validateTimePoints(points, error)) return false;
    draft_.timeLines[lineIndex].timePoints = points;
    notifyChanged();
    return true;
}

bool ProfileEditSession::updateSubject(int index, const Subject& subject, QString* error)
{
    if (index < -1 || index >= draft_.subjects.size()) return fail(error, tr("科目不存在"));
    const QString name = subject.name.trimmed();
    if (name.isEmpty()) return fail(error, tr("科目名称不能为空"));
    for (qsizetype i = 0; i < draft_.subjects.size(); ++i)
        if (i != index && draft_.subjects[i].name.trimmed() == name) return fail(error, tr("科目名称已存在"));
    Subject updated(name, subject.simplifiedName.trimmed(), subject.teacher.trimmed());
    if (index == -1) draft_.subjects.append(updated);
    else {
        const QString oldName = draft_.subjects[index].name;
        bool tracked = false;
        for (auto it = subjectRenames_.begin(); it != subjectRenames_.end(); ++it) {
            if (it.value() == oldName) { it.value() = name; tracked = true; }
        }
        if (!tracked) subjectRenames_.insert(oldName, name);
        ProfileOperations::renameSubjectReferences(draft_, oldName, name);
        draft_.subjects[index] = updated;
    }
    notifyChanged();
    return true;
}

bool ProfileEditSession::removeSubject(int index, QString* error)
{
    if (index < 0 || index >= draft_.subjects.size()) return fail(error, tr("科目不存在"));
    for (const auto& week : draft_.schedules) for (const auto& day : week.daySchedules) for (const auto& course : day.classes)
        if (course.subject == draft_.subjects[index].name) return fail(error, tr("科目正在被课表使用，请先修改对应课程"));
    for (const auto& record : draft_.dateOverrides) for (const auto& course : record.classes)
        if (course.subject == draft_.subjects[index].name)
            return fail(error, tr("科目正在被特殊安排使用，请先修改对应课程或恢复日期安排"));
    const QString removedName = draft_.subjects[index].name;
    draft_.subjects.removeAt(index);
    for (auto it = subjectRenames_.begin(); it != subjectRenames_.end(); ) {
        if (it.value() == removedName) it = subjectRenames_.erase(it);
        else ++it;
    }
    notifyChanged();
    return true;
}

bool ProfileEditSession::applyTimeLine(int weekIndex, int weekday, int lineIndex, QString* error)
{
    if (weekIndex < 0 || weekIndex >= draft_.schedules.size() || lineIndex < 0 || lineIndex >= draft_.timeLines.size() ||
        weekday < 1 || weekday > 7) return fail(error, tr("请选择课表、星期和时间线"));
    auto points = draft_.timeLines[lineIndex].timePoints;
    std::stable_sort(points.begin(), points.end(), [](const auto& a, const auto& b) { return a.startTime < b.startTime; });
    for (qsizetype i = 0; i < points.size(); ++i) {
        if (!validRange(points[i].startTime, points[i].endTime)) return fail(error, tr("时间线包含无效时段"));
        if (i && points[i].startTime < points[i - 1].endTime) return fail(error, tr("时间线时段重叠"));
    }
    auto& days = draft_.schedules[weekIndex].daySchedules;
    auto it = std::find_if(days.begin(), days.end(), [weekday](const auto& day) { return day.enableDay == weekday; });
    if (it == days.end()) { days.append(DaySchedule(tr("星期 %1").arg(weekday), weekday)); it = days.end() - 1; }
    auto old = it->classes;
    std::stable_sort(old.begin(), old.end(), [](const auto& a, const auto& b) { return a.startTime < b.startTime; });
    it->classes.clear();
    for (qsizetype i = 0; i < points.size(); ++i)
        it->classes.append(Class(i < old.size() ? old[i].subject : QString(), points[i].startTime, points[i].endTime));
    notifyChanged();
    return true;
}

ProfileEditSession::ValidationError ProfileEditSession::validate(const Profile& profile)
{
    return ProfileValidation::validate(profile);
}

ProfileEditSession::ValidationError ProfileEditSession::validateForSave() const
{
    if (auto failure = validate(draft_)) return failure;
    QSet<QString> known, available;
    for (const auto& subject : saved_.subjects) known.insert(subject.name);
    for (const auto& name : subjectRenames_) known.insert(name);
    for (const auto& subject : draft_.subjects) available.insert(subject.name);
    // A date edit can arrive after a subject was deleted in this draft. Keep the
    // draft intact, but prevent saving that deletion over a newly persisted use.
    // Pre-existing undefined names remain compatible with imported profiles.
    for (const auto& record : draft_.dateOverrides) for (const auto& course : record.classes)
        if (known.contains(course.subject) && !available.contains(course.subject))
            return {tr("科目“%1”正在被特殊安排使用，请恢复该科目或修改对应日期安排").arg(course.subject), Page::Subjects};
    return {};
}

QList<QDate> ProfileEditSession::mismatchedOverrides() const
{
    return DateSchedule::mismatchedOverrideDates(draft_, QDate::currentDate());
}

QStringList ProfileEditSession::warnings() const
{
    QStringList result;
    QSet<QString> names;
    for (const auto& subject : draft_.subjects) names.insert(subject.name);
    bool oddEven = false, unknown = false, conflict = false;
    for (int i = 0; i < draft_.schedules.size(); ++i) {
        const auto& week = draft_.schedules[i];
        oddEven |= week.mode != WeekScheduleMode::All;
        for (const auto& day : week.daySchedules) {
            for (const auto& course : day.classes) unknown |= !names.contains(course.subject);
            for (int j = 0; j < i; ++j) {
                const auto& other = draft_.schedules[j];
                if (week.mode != other.mode && week.mode != WeekScheduleMode::All && other.mode != WeekScheduleMode::All) continue;
                for (const auto& otherDay : other.daySchedules) conflict |= day.enableDay == otherDay.enableDay;
            }
        }
    }
    if (oddEven && !draft_.semesterStartDate.isValid())
        result.append(tr("单双周自动运行需要在“基本信息”中设置学期第一天。"));
    if (conflict) result.append(tr("多个周课表适用于同一星期，课程栏自动选择可能冲突。"));
    if (unknown) result.append(tr("部分课程使用未定义科目名称，课程栏将使用原名称。"));
    const auto affected = mismatchedOverrides();
    if (!affected.isEmpty()) {
        QStringList dates;
        for (const auto& date : affected) dates.append(date.toString(Qt::ISODate));
        result.append(tr("以下日期的调休、换课或代课因来源日课程变动已失效，保存后将被取消：%1")
                          .arg(dates.join(QStringLiteral("、"))));
    }
    return result;
}
