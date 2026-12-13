#include "Converters.h"

namespace Migration {
using namespace Qt::StringLiterals;
namespace {
Array daysOf(const Object& object)
{
    const auto days = object["dayOfWeek"];
    if (days.isUndefined() || days.isNull()) return {1, 2, 3, 4, 5, 6, 7};
    const auto result = days.isArray() ? days.toArray() : Array{days};
    for (const auto& day : result) require(day.toInt() >= 1 && day.toInt() <= 7, u"星期必须为 1 至 7"_s);
    return result;
}

int mask(const QJsonValue& rule, int cycle, Conversion& c)
{
    if (rule.isUndefined() || rule.isNull() || rule == "all") return 3;
    if (rule == "odd") return 1;
    if (rule == "even") return 2;
    if (rule.isDouble() && cycle == 2 && (rule.toInt() == 1 || rule.toInt() == 2)) return rule.toInt();
    if (rule.isDouble() || rule.isArray()) {
        c.warn(u"跳过指定学期周次或多周循环规则，请先选择代表周以保留对应课程"_s);
        return 0;
    }
    throw u"无法识别的周次规则"_s;
}
}

void readWidgets2(const Object& root, Conversion& c)
{
    const auto meta = root["meta"].toObject();
    require(meta["version"].toInt(-1) == 1 && root["days"].isArray() && root["subjects"].isArray() &&
            (!root.contains("overrides") || root["overrides"].isArray()), u"不支持的 Class Widgets 2 版本或结构"_s);
    c.profile.semesterStartDate = QDate::fromString(meta["startDate"].toString(), Qt::ISODate);
    require(c.profile.semesterStartDate.isValid(), u"学期开始日期无效"_s);
    const int cycle = meta["maxWeekCycle"].toInt(2);
    for (const QJsonValue item : root["subjects"].toArray()) {
        c.addSubject(item["id"].toString(), item["name"].toString(), item["simplifiedName"].toString(), item["teacher"].toString());
        if (!item["location"].toString().isEmpty() || !item["color"].toString().isEmpty() || !item["icon"].toString().isEmpty())
            c.warn(u"科目教室、颜色及图标不保留"_s);
    }
    QMap<QString, QList<Object>> overrides;
    for (const QJsonValue item : root["overrides"].toArray()) {
        require(!item["entryId"].toString().isEmpty(), u"课程覆盖缺少引用"_s);
        overrides[item["entryId"].toString()].append(item.toObject());
    }
    QSet<QString> entries;
    for (const auto& value : root["days"].toArray()) {
        const auto day = value.toObject();
        require(day["entries"].isArray(), u"时间线缺少 entries"_s);
        int weekMask = mask(day["weeks"], cycle, c);
        if (!day["date"].toString().isEmpty()) {
            c.warn(u"已跳过指定日期的独立作息"_s);
            weekMask = 0;
        }
        const auto nodes = day["entries"].toArray();
        bool split = weekMask != 3;
        for (const QJsonValue node : nodes) {
            const auto id = node["id"].toString();
            require(node["type"].isString() && node["id"].isString(), u"时间点类型或 ID 缺失"_s);
            if (id.isEmpty()) {
                c.warn(u"空 ID 时间点按独立节点导入，不应用覆盖"_s);
                continue;
            }
            require(!entries.contains(id), u"时间点 ID 重复"_s);
            entries.insert(id);
            for (const auto& patch : overrides.value(id))
                if (mask(patch["weeks"], cycle, c) != 3) split = true;
        }
        for (const auto& d : daysOf(day)) {
            for (const int parity : {1, 2}) {
                if (!(parity & weekMask) || (!split && parity == 2)) continue;
                QList<Class> lessons;
                QList<TimeLinePoint> points;
                for (const QJsonValue node : nodes) {
                    if (node["type"] != "class") {
                        c.warn(u"课间、活动及其他非课程节点仅保留课程间隔"_s);
                        continue;
                    }
                    auto effective = node.toObject();
                    for (const auto& patch : overrides.value(node["id"].toString())) {
                        if (!daysOf(patch).contains(d) || !(mask(patch["weeks"], cycle, c) & parity)) continue;
                        for (auto key : {"subjectId", "startTime", "endTime"})
                            if (patch[key].isString()) effective[key] = patch[key];
                    }
                    const auto start = QTime::fromString(effective["startTime"].toString(), Qt::ISODate);
                    const auto end = QTime::fromString(effective["endTime"].toString(), Qt::ISODate);
                    points.append(TimeLinePoint(start, end));
                    const auto subject = effective["subjectId"].toString();
                    if (subject.isEmpty()) c.warn(u"空课程仅保留时间点"_s);
                    else lessons.append(Class(c.subject(subject), start, end));
                }
                c.addLine(points);
                c.addDay(split ? Mode(parity) : Mode::All, d.toInt(), lessons);
            }
        }
    }
    for (const auto& id : overrides.keys()) require(entries.contains(id), u"找不到被覆盖的时间点：%1"_s.arg(id));
}

Object writeWidgets2(Conversion& c)
{
    require(c.profile.semesterStartDate.isValid(), u"请填写学期开始日期"_s);
    Array subjects, days;
    for (const auto& s : std::as_const(c.profile.subjects))
        subjects.append(Object{{"id", c.subject(s.name)}, {"name", s.name}, {"simplifiedName", s.simplifiedName}, {"teacher", s.teacher}});
    for (const auto& week : std::as_const(c.profile.schedules)) {
        const QString rule = week.mode == Mode::All ? u"all"_s : week.mode == Mode::Odd ? u"odd"_s : u"even"_s;
        for (const auto& day : week.daySchedules) {
            Array entries;
            for (const auto& item : day.classes)
                entries.append(Object{{"id", uuid()}, {"type", "class"}, {"subjectId", c.subject(item.subject)},
                                      {"startTime", item.startTime.toString(u"HH:mm"_s)}, {"endTime", item.endTime.toString(u"HH:mm"_s)}});
            days.append(Object{{"id", uuid()}, {"dayOfWeek", Array{day.enableDay}}, {"weeks", rule}, {"entries", entries}});
        }
    }
    Object meta{{"id", uuid()}, {"version", 1}, {"maxWeekCycle", 2}, {"startDate", c.profile.semesterStartDate.toString(Qt::ISODate)}};
    return {{"meta", meta}, {"subjects", subjects}, {"days", days}, {"overrides", Array{}}};
}
}
