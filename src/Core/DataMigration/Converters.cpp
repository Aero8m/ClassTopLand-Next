#include "Converters.h"
#include <QJsonDocument>
#include <algorithm>

namespace Migration {
using namespace Qt::StringLiterals;

void Conversion::addSubject(const QString& id, const QString& name, const QString& initial, const QString& teacher)
{
    require(!id.isEmpty() && !subjects.contains(id) && !name.trimmed().isEmpty(), u"科目 ID 重复、缺失或名称为空"_s);
    auto label = name.trimmed();
    if (!subjects.key(label).isEmpty()) {
        int i = 2;
        while (!subjects.key(label).isEmpty()) label = name.trimmed() + u" (%1)"_s.arg(i++);
        warn(u"同名科目已添加序号"_s);
    }
    subjects.insert(id, label);
    profile.subjects.append(Subject(label, initial, teacher));
}

QString Conversion::subject(const QString& id) const
{
    require(subjects.contains(id), u"引用的科目不存在：%1"_s.arg(id));
    return subjects.value(id);
}

void Conversion::addLine(const QList<TimeLinePoint>& points, const QString& name)
{
    if (points.isEmpty()) return;
    for (const auto& line : std::as_const(profile.timeLines))
        if (line.timePoints.size() == points.size() && std::equal(points.begin(), points.end(), line.timePoints.begin(),
                [](const auto& a, const auto& b) { return a.startTime == b.startTime && a.endTime == b.endTime; })) return;
    TimeLine line(name.isEmpty() ? u"作息 %1"_s.arg(profile.timeLines.size() + 1) : name);
    line.timePoints = points;
    profile.timeLines.append(line);
}

void Conversion::addDay(Mode mode, int weekday, const QList<Class>& lessons, const QString& name)
{
    require(weekday >= 1 && weekday <= 7, u"星期编号无效"_s);
    QList<TimeLinePoint> points;
    for (const auto& item : lessons) points.append(TimeLinePoint(item.startTime, item.endTime));
    addLine(points);
    auto& weeks = profile.schedules;
    int index = -1;
    for (int i = 0; i < weeks.size(); ++i) {
        if (weeks[i].mode == mode) index = i;
        if (weeks[i].mode != mode && weeks[i].mode != Mode::All && mode != Mode::All) continue;
        for (const auto& day : std::as_const(weeks[i].daySchedules))
            require(day.enableDay != weekday, u"星期 %1 有多套重叠课表，请先选择分组或周次"_s.arg(weekday));
    }
    if (index < 0) {
        index = weeks.size();
        weeks.append(WeekSchedule(mode == Mode::All ? u"每周"_s : mode == Mode::Odd ? u"单周"_s : u"双周"_s, mode));
    }
    DaySchedule day(name.isEmpty() ? u"星期 %1"_s.arg(weekday) : name, weekday);
    day.classes = lessons;
    weeks[index].daySchedules.append(day);
}

bool conflicts(const Profile& profile)
{
    QSet<int> seen;
    for (const auto& week : profile.schedules)
        for (const auto& day : week.daySchedules)
            for (int parity : {1, 2}) {
                if (week.mode != Mode::All && int(week.mode) != parity) continue;
                const int key = parity * 10 + day.enableDay;
                if (seen.contains(key)) return true;
                seen.insert(key);
            }
    return false;
}

bool decode(const QByteArray& bytes, Format format, Profile& result, QStringList* warnings, QString* error)
{
    try {
        const auto doc = QJsonDocument::fromJson(bytes);
        require(doc.isObject(), u"课表 JSON 无效"_s);
        Conversion c;
        c.profile.name = u"未命名"_s;
        if (format == Format::ClassIsland) readIsland(doc.object(), c);
        else if (format == Format::ClassWidgets1) readWidgets1(doc.object(), c);
        else readWidgets2(doc.object(), c);
        require(!c.profile.schedules.isEmpty() || !c.profile.timeLines.isEmpty(), u"没有可转换的课表或作息"_s);
        if (!ProfileExchange::validateTransfer(c.profile, error)) return false;
        result = std::move(c.profile);
        if (warnings) *warnings = c.warnings;
        return true;
    } catch (const QString& message) {
        if (error) *error = message;
        return false;
    }
}

bool encode(const Profile& profile, Format format, QByteArray& bytes, QStringList* warnings, QString* error)
{
    if (!ProfileExchange::validateTransfer(profile, error)) return false;
    try {
        Conversion c;
        c.profile = profile;
        require(!profile.schedules.isEmpty(), u"请先添加周课表"_s);
        if (!profile.reminderRules.isEmpty() || !profile.dateOverrides.isEmpty() || !profile.activeWeekScheduleId.isEmpty())
            c.warn(u"提醒、特殊日期安排和手动选择的课表不会导出"_s);
        if (!profile.timeLines.isEmpty()) c.warn(u"按每天实际课程生成作息，独立时间线名称和未使用的模板不保留"_s);
        if (format != Format::ClassWidgets2 && profile.semesterStartDate.isValid()) c.warn(u"请在目标应用中重新设置学期起始日期"_s);
        for (const auto& s : profile.subjects) c.subjects.insert(s.name, uuid());
        QSet<int> occupied;
        for (auto& week : c.profile.schedules) {
            for (auto& day : week.daySchedules) {
                for (int parity : {1, 2}) {
                    if (week.mode != Mode::All && parity != int(week.mode)) continue;
                    const int key = parity * 10 + day.enableDay;
                    require(!occupied.contains(key), u"周课表存在重叠，请选择一套导出"_s);
                    occupied.insert(key);
                }
                std::sort(day.classes.begin(), day.classes.end(), [](const Class& a, const Class& b) { return a.startTime < b.startTime; });
                for (const auto& lesson : std::as_const(day.classes)) {
                    if (!c.subjects.contains(lesson.subject)) {
                        c.subjects.insert(lesson.subject, uuid());
                        c.profile.subjects.append(Subject(lesson.subject));
                    }
                    if (format != Format::ClassIsland)
                        require(!lesson.startTime.second() && !lesson.endTime.second(), u"目标格式仅支持整分钟，请调整课程时间"_s);
                }
            }
        }
        const auto root = format == Format::ClassIsland ? writeIsland(c) :
                          format == Format::ClassWidgets1 ? writeWidgets1(c) : writeWidgets2(c);
        bytes = QJsonDocument(root).toJson();
        if (warnings) *warnings = c.warnings;
        return true;
    } catch (const QString& message) {
        if (error) *error = message;
        return false;
    }
}
}
