#pragma once
#include "../ProfileManager/ProfileExchange.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMap>
#include <QSet>

namespace Migration {
using Format = ProfileExchange::Format;
using Mode = WeekScheduleMode;
using Object = QJsonObject;
using Array = QJsonArray;

inline bool external(Format f)
{
    return f == Format::ClassIsland || f == Format::ClassWidgets1 || f == Format::ClassWidgets2;
}
inline QString uuid() { return QUuid::createUuid().toString(QUuid::WithoutBraces); }
inline void require(bool valid, const QString& reason)
{
    if (!valid) throw reason;
}

struct Conversion {
    Profile profile;
    QStringList warnings;
    QMap<QString, QString> subjects;
    void addSubject(const QString& id, const QString& name, const QString& initial = {}, const QString& teacher = {});
    void addDay(Mode mode, int weekday, const QList<Class>& lessons, const QString& name = {});
    void addLine(const QList<TimeLinePoint>& points, const QString& name = {});
    QString subject(const QString& id) const;
    void warn(const QString& message) { if (!warnings.contains(message)) warnings.append(message); }
};

void readIsland(const Object&, Conversion&);
Object writeIsland(Conversion&);
void readWidgets1(const Object&, Conversion&);
Object writeWidgets1(Conversion&);
void readWidgets2(const Object&, Conversion&);
Object writeWidgets2(Conversion&);
bool conflicts(const Profile&);
bool decode(const QByteArray&, Format, Profile&, QStringList*, QString*);
bool encode(const Profile&, Format, QByteArray&, QStringList*, QString*);
}
