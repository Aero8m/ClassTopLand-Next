#include "Converters.h"
#include <QRegularExpression>

namespace Migration {
using namespace Qt::StringLiterals;
namespace {
// Legacy timelines use a<part><lesson> and f<part><lesson> keys.
// QJsonObject sorts keys, so restore the chronological part and lesson order.
Array entries(const QJsonValue& data)
{
    if (data.isArray()) return data.toArray();
    require(data.isObject(), u"Class Widgets 1 时间线无效"_s);
    QMap<int, Array> ordered;
    const auto object = data.toObject();
    const QRegularExpression pattern(u"^([af])([0-9])([0-9]{1,3})$"_s);
    for (auto it = object.begin(); it != object.end(); ++it) {
        const auto m = pattern.match(it.key());
        require(m.hasMatch(), u"未知时间线节点：%1"_s.arg(it.key()));
        const int pause = m.captured(1) == u"f"_s, index = m.captured(3).toInt();
        ordered[m.captured(2).toInt() * 2000 + index * 2 + pause] = {pause, m.captured(2), index, it.value()};
    }
    Array result;
    for (const auto& item : ordered) result.append(item);
    return result;
}
}

void readWidgets1(const Object& root, Conversion& c)
{
    require(root["part"].isObject() && root["schedule"].isObject() && root["timeline"].isObject(), u"Class Widgets 1 缺少分段或课表"_s);
    const auto parts = root["part"].toObject();
    const auto even = root["schedule_even"].toObject();
    const bool split = !even.isEmpty() && (even != root["schedule"].toObject() ||
            (!root["timeline_even"].toObject().isEmpty() && root["timeline_even"] != root["timeline"]));
    for (int parity = 0; parity <= int(split); ++parity) {
        auto timeline = root[parity ? "timeline_even" : "timeline"].toObject();
        if (timeline.isEmpty()) timeline = root["timeline"].toObject();
        const auto schedule = parity ? even : root["schedule"].toObject();
        for (int d = 0; d < 7; ++d) {
            const auto key = QString::number(d);
            if (!schedule.contains(key)) continue;
            require(schedule[key].isArray(), u"每日课程应为数组"_s);
            const auto names = schedule[key].toArray();
            auto nodes = timeline.contains(key) ? entries(timeline[key]) : Array{};
            if (nodes.isEmpty() && timeline.contains("default")) nodes = entries(timeline["default"]);
            if (parity && nodes.isEmpty() && !names.isEmpty()) {
                const auto base = root["timeline"].toObject();
                if (base.contains(key)) nodes = entries(base[key]);
                if (nodes.isEmpty() && base.contains("default")) nodes = entries(base["default"]);
                c.warn(u"缺少双周时间线，使用单周作息"_s);
            }
            if (nodes.isEmpty() && names.isEmpty()) continue;
            QList<Class> lessons;
            QList<TimeLinePoint> points;
            QString previous;
            QTime start;
            int count = 0;
            int partIndex = 0;
            for (const auto& node : nodes) {
                const auto row = node.toArray();
                const auto part = row.at(1).toVariant().toString();
                const int minutes = row.at(3).toInt(-1), kind = row.at(0).toInt(-1);
                require(row.size() == 4 && (kind == 0 || kind == 1) && minutes > 0 && minutes < 1440 && parts.contains(part),
                        u"无效的时间段或时长"_s);
                if (part != previous) {
                    partIndex = 0;
                    const auto clock = parts[part].toArray();
                    start = QTime(clock.at(0).toInt(-1), clock.at(1).toInt(-1));
                    previous = part;
                }
                const auto end = start.addSecs(minutes * 60);
                require(start.isValid() && end > start, u"无效或跨日的时间节点"_s);
                if (!kind) {
                    require(row.at(2).toInt(-1) == ++partIndex, u"分段课程编号不连续"_s);
                    points.append(TimeLinePoint(start, end));
                    require(count >= names.size() || names.at(count).isString() || names.at(count).isNull(), u"课程名称无效"_s);
                    const auto name = names.at(count++).toString().trimmed();
                    if (!name.isEmpty() && name != u"未添加"_s) {
                        if (!c.subjects.contains(name)) c.addSubject(name, name);
                        lessons.append(Class(name, start, end));
                    } else c.warn(u"空课程仅保留时间点"_s);
                }
                start = end;
            }
            require(count >= names.size(), u"课程数量超过时间线容量"_s);
            c.addLine(points);
            c.addDay(split ? (parity ? Mode::Even : Mode::Odd) : Mode::All, d + 1, lessons);
        }
    }
    if (split) c.warn(u"请核对单双周及学期起始日期"_s);
}

Object writeWidgets1(Conversion& c)
{
    Object parts, labels, root;
    QList<QTime> starts;
    for (const auto& week : std::as_const(c.profile.schedules))
        for (const auto& day : week.daySchedules)
            if (!day.classes.isEmpty() && !starts.contains(day.classes.first().startTime)) starts.append(day.classes.first().startTime);
    std::sort(starts.begin(), starts.end());
    require(!starts.isEmpty(), u"没有可导出的课程"_s);
    for (int i = 0; i < starts.size(); ++i) {
        parts[QString::number(i)] = Array{starts[i].hour(), starts[i].minute(), "part"};
        labels[QString::number(i)] = u"时段 %1"_s.arg(i + 1);
    }
    root["part"] = parts;
    root["part_name"] = labels;
    root["url"] = u""_s;
    for (int parity : {1, 2}) {
        Object schedule, timeline{{"default", Array{}}};
        for (int d = 0; d < 7; ++d) {
            Array nodes, names;
            for (const auto& week : std::as_const(c.profile.schedules)) {
                if (week.mode != Mode::All && int(week.mode) != parity) continue;
                for (const auto& day : week.daySchedules) {
                    if (day.enableDay != d + 1 || day.classes.isEmpty()) continue;
                    auto clock = day.classes.first().startTime;
                    const auto part = QString::number(starts.indexOf(clock));
                    for (const auto& lesson : day.classes) {
                        if (clock < lesson.startTime) nodes.append(Array{1, part, names.size(), clock.secsTo(lesson.startTime) / 60});
                        names.append(lesson.subject);
                        nodes.append(Array{0, part, names.size(), lesson.startTime.secsTo(lesson.endTime) / 60});
                        clock = lesson.endTime;
                    }
                }
            }
            schedule[QString::number(d)] = names;
            timeline[QString::number(d)] = nodes;
        }
        root[parity == 1 ? "schedule" : "schedule_even"] = schedule;
        root[parity == 1 ? "timeline" : "timeline_even"] = timeline;
    }
    c.warn(u"Class Widgets 1 仅保留已排课科目名称与上课时间，课间按间隔生成"_s);
    return root;
}
}
