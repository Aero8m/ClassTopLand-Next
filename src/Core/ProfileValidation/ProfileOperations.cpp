#include "ProfileOperations.h"
#include "../DateSchedule/DateSchedule.h"
#include <utility>
namespace
{
bool fail(QString *e, const QString &m)
{
    if (e)
        *e = m;
    return false;
}
// Preserve the original source snapshot when composing date-specific edits.
void replaceDate(Profile &candidate, const Profile &original, const QDate &date,
                 const DateSchedule::Result &table, const DaySchedule &day)
{
    const auto *existing = DateSchedule::find(original, date);
    DateScheduleOverride record{date, table.sourceWeekScheduleId, table.sourceWeekday,
                                existing && table.special ? existing->sourceClasses
                                                          : DateSchedule::sorted(day.classes),
                                table.classes};
    for (qsizetype i = candidate.dateOverrides.size(); i-- > 0;)
        if (candidate.dateOverrides[i].date == date)
            candidate.dateOverrides.removeAt(i);
    candidate.dateOverrides.append(record);
}
} // namespace
void ProfileOperations::remapDateSubjects(QList<DateScheduleOverride> &records, const QHash<QString, QString> &names)
{
    if (names.isEmpty()) return;
    for (auto &record : records)
        for (auto *courses : {&record.classes, &record.sourceClasses})
            for (auto &course : *courses)
                course.subject = names.value(course.subject, course.subject);
}

void ProfileOperations::renameSubjectReferences(Profile &profile, const QString &oldName, const QString &newName)
{
    if (oldName == newName) return;
    for (auto &week : profile.schedules)
        for (auto &day : week.daySchedules)
            for (auto &course : day.classes)
                if (course.subject == oldName) course.subject = newName;
    remapDateSubjects(profile.dateOverrides, {{oldName, newName}});
    Reminders::renameSubject(profile.reminderRules, oldName, newName);
}

bool ProfileOperations::reschedule(Profile &profile, const QDate &date, const QString &weekId, int weekday,
                                   QString *error)
{
    if (!date.isValid() || date < QDate::currentDate())
        return fail(error, QStringLiteral("请选择今天或未来日期"));
    const auto *day = DateSchedule::sourceDay(profile, weekId, weekday);
    if (!day)
        return fail(error, QStringLiteral("请选择有效的来源课表和星期"));
    if (!DateSchedule::validateClasses(day->classes, error))
        return false;
    Profile candidate = profile;
    for (qsizetype i = candidate.dateOverrides.size(); i-- > 0;)
        if (candidate.dateOverrides[i].date == date)
            candidate.dateOverrides.removeAt(i);
    const auto courses = DateSchedule::sorted(day->classes);
    candidate.dateOverrides.append({date, weekId, weekday, courses, courses});
    profile = std::move(candidate);
    return true;
}

bool ProfileOperations::swap(Profile &profile, const QDate &firstDate, const QString &firstWeekId, int first,
                             const QDate &secondDate, const QString &secondWeekId, int second, QString *error)
{
    if (error)
        error->clear();
    const auto today = QDate::currentDate();
    if (!firstDate.isValid() || !secondDate.isValid() || firstDate < today || secondDate < today)
        return fail(error, QStringLiteral("请选择今天或未来日期"));
    auto left = DateSchedule::resolve(profile, firstDate, firstWeekId);
    auto right = DateSchedule::resolve(profile, secondDate, secondWeekId);
    if (!left.valid)
        return fail(error, left.error);
    if (!right.valid)
        return fail(error, right.error);
    const bool sameDate = firstDate == secondDate;
    if (sameDate && (left.sourceWeekScheduleId != right.sourceWeekScheduleId ||
                     left.sourceWeekday != right.sourceWeekday))
        return fail(error, QStringLiteral("同一日期必须使用相同的来源课表"));
    if (first < 0 || second < 0 || first >= left.classes.size() || second >= right.classes.size() ||
        (sameDate && first == second))
        return fail(error, QStringLiteral("请选择两节不同的课程"));
    if (left.classes[first].subject == right.classes[second].subject)
        return fail(error, QStringLiteral("两节课的科目相同，无需交换"));
    const auto *leftDay = DateSchedule::sourceDay(profile, left.sourceWeekScheduleId, left.sourceWeekday);
    const auto *rightDay = DateSchedule::sourceDay(profile, right.sourceWeekScheduleId, right.sourceWeekday);
    if (!leftDay || !rightDay)
        return fail(error, QStringLiteral("来源日课表不存在"));
    if (sameDate)
        std::swap(left.classes[first].subject, left.classes[second].subject);
    else
        std::swap(left.classes[first].subject, right.classes[second].subject);

    Profile candidate = profile;
    replaceDate(candidate, profile, firstDate, left, *leftDay);
    if (!sameDate)
        replaceDate(candidate, profile, secondDate, right, *rightDay);
    // Both endpoints are published only after the single atomic write succeeds.
    profile = std::move(candidate);
    return true;
}

bool ProfileOperations::substitute(Profile &profile, const QDate &date, const QString &weekId,
                                   int classIndex, const QString &subject, QString *error)
{
    if (error) error->clear();
    if (!date.isValid() || date < QDate::currentDate())
        return fail(error, QStringLiteral("请选择今天或未来日期"));
    bool subjectExists = false;
    for (const auto &item : profile.subjects)
        if (!item.name.trimmed().isEmpty() && item.name == subject) { subjectExists = true; break; }
    if (!subjectExists)
        return fail(error, QStringLiteral("请选择当前档案中已有的科目"));
    auto table = DateSchedule::resolve(profile, date, weekId);
    if (!table.valid)
        return fail(error, table.error);
    if (classIndex < 0 || classIndex >= table.classes.size())
        return fail(error, QStringLiteral("请选择有效的课程"));
    if (table.classes[classIndex].subject == subject)
        return fail(error, QStringLiteral("科目相同，无需代课"));
    const auto *day = DateSchedule::sourceDay(profile, table.sourceWeekScheduleId, table.sourceWeekday);
    if (!day)
        return fail(error, QStringLiteral("来源日课表不存在"));
    table.classes[classIndex].subject = subject;
    Profile candidate = profile;
    replaceDate(candidate, profile, date, table, *day);
    profile = std::move(candidate);
    return true;
}

bool ProfileOperations::restore(Profile &profile, const QDate &date, QString *error)
{
    if (error)
        error->clear();
    if (!date.isValid())
        return fail(error, QStringLiteral("恢复日期无效"));
    if (!DateSchedule::find(profile, date))
        return true;
    Profile candidate = profile;
    for (qsizetype i = candidate.dateOverrides.size(); i-- > 0;)
        if (candidate.dateOverrides[i].date == date)
            candidate.dateOverrides.removeAt(i);
    profile = std::move(candidate);
    return true;
}
