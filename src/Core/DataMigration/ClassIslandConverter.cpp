#include "Converters.h"

namespace Migration {
using namespace Qt::StringLiterals;
namespace {
QString guid(const QString& id)
{
    require(!QUuid(id).isNull(), u"ClassIsland 引用无效：%1"_s.arg(id));
    return QUuid(id).toString(QUuid::WithoutBraces);
}

QTime time(const QJsonValue& value)
{
    const auto t = QTime::fromString(value.toString(), Qt::ISODateWithMs);
    require(t.isValid(), u"ClassIsland 时间无效"_s);
    return t;
}
}

void readIsland(const Object& root, Conversion& c)
{
    require(root["Subjects"].isObject() && root["TimeLayouts"].isObject() && root["ClassPlans"].isObject(),
            u"ClassIsland 缺少科目、时间表或课表"_s);
    if (!root["Name"].toString().trimmed().isEmpty()) c.profile.name = root["Name"].toString();
    const auto subjects = root["Subjects"].toObject();
    for (auto it = subjects.begin(); it != subjects.end(); ++it) {
        const auto s = it.value().toObject();
        c.addSubject(guid(it.key()), s["Name"].toString(), s["Initial"].toString(), s["TeacherName"].toString());
    }
    QMap<QString, QList<TimeLinePoint>> lines;
    QMap<QString, QStringList> defaults;
    const auto layouts = root["TimeLayouts"].toObject();
    for (auto it = layouts.begin(); it != layouts.end(); ++it) {
        const auto id = guid(it.key());
        const auto layout = it.value().toObject();
        require(layout["Layouts"].isArray(), u"时间表缺少 Layouts"_s);
        auto& points = lines[id];
        for (const QJsonValue item : layout["Layouts"].toArray()) {
            require(item.isObject(), u"无效的时间点"_s);
            if (item["TimeType"].toInt() != 0) {
                c.warn(u"课间、分割线与自动化行动仅保留课程间隔"_s);
                continue;
            }
            points.append(TimeLinePoint(time(item["StartTime"]), time(item["EndTime"])));
            defaults[id].append(item["DefaultClassId"].toString());
        }
        c.addLine(points, layout["Name"].toString());
    }
    const auto plans = root["ClassPlans"].toObject();
    for (const auto& value : plans) {
        const auto plan = value.toObject();
        if (!plan["IsEnabled"].toBool(true) || plan["IsOverlay"].toBool()) {
            c.warn(u"已跳过停用或临时覆盖的课表"_s);
            continue;
        }
        const auto id = guid(plan["TimeLayoutId"].toString());
        require(lines.contains(id) && plan["Classes"].isArray() && plan["TimeRule"].isObject(), u"课表缺失时间表引用、课程或触发规则"_s);
        const auto rule = plan["TimeRule"].toObject();
        const int weekday = rule["WeekDay"].toInt(-1), week = rule["WeekCountDiv"].toInt();
        require(weekday >= 0 && weekday <= 6, u"ClassIsland 星期无效"_s);
        require(week == 0 || (rule["WeekCountDivTotal"].toInt(2) == 2 && (week == 1 || week == 2)), u"多周轮换需要先选择周次"_s);
        const auto classes = plan["Classes"].toArray();
        const auto& points = lines[id];
        require(classes.size() <= points.size(), u"课程数量超过上课时间点"_s);
        QList<Class> lessons;
        for (int i = 0; i < points.size(); ++i) {
            require(i >= classes.size() || classes.at(i).isObject() || classes.at(i).isNull(), u"课表中的课程结构无效"_s);
            auto subject = classes.at(i)["SubjectId"].toString();
            if (subject.isEmpty() || subject == u"00000000-0000-0000-0000-000000000000"_s) subject = defaults[id][i];
            if (subject.isEmpty() || subject == u"00000000-0000-0000-0000-000000000000"_s) {
                c.warn(u"空课程只保留时间点"_s);
                continue;
            }
            lessons.append(Class(c.subject(guid(subject)), points[i].startTime, points[i].endTime));
        }
        c.addDay(Mode(week), weekday ? weekday : 7, lessons, plan["Name"].toString());
    }
    c.warn(u"附加设置和临时安排不导入。请核对学期起始日期和单双周"_s);
}

Object writeIsland(Conversion& c)
{
    Object subjects, plans, layouts;
    for (const auto& s : std::as_const(c.profile.subjects))
        subjects[c.subject(s.name)] = Object{{"Name", s.name}, {"Initial", s.simplifiedName}, {"TeacherName", s.teacher}};
    for (const auto& week : std::as_const(c.profile.schedules)) {
        for (const auto& day : week.daySchedules) {
            Array points, classes;
            for (const auto& lesson : day.classes) {
                points.append(Object{{"TimeType", 0}, {"StartTime", lesson.startTime.toString(Qt::ISODate)},
                                     {"EndTime", lesson.endTime.toString(Qt::ISODate)}});
                classes.append(Object{{"SubjectId", c.subject(lesson.subject)}, {"Index", classes.size()}});
            }
            const auto id = uuid();
            const auto name = week.name + u" "_s + day.name;
            layouts[id] = Object{{"Name", name}, {"Layouts", points}};
            const Object rule{{"WeekDay", day.enableDay % 7}, {"WeekCountDiv", int(week.mode)}, {"WeekCountDivTotal", 2}};
            plans[uuid()] = Object{{"Name", name}, {"TimeLayoutId", id}, {"Classes", classes}, {"TimeRule", rule}, {"IsEnabled", true}};
        }
    }
    return {{"Id", uuid()}, {"Name", c.profile.name}, {"Subjects", subjects}, {"TimeLayouts", layouts}, {"ClassPlans", plans}};
}
}
