#pragma once
#include "../Model/Profile.h"
#include <QHash>
namespace ProfileOperations
{
void remapDateSubjects(QList<DateScheduleOverride> &records, const QHash<QString, QString> &names);
void renameSubjectReferences(Profile &profile, const QString &oldName, const QString &newName);
bool reschedule(Profile &profile, const QDate &date, const QString &weekId, int weekday, QString *error);
bool swap(Profile &profile, const QDate &firstDate, const QString &firstWeekId, int first,
          const QDate &secondDate, const QString &secondWeekId, int second, QString *error);
bool substitute(Profile &profile, const QDate &date, const QString &weekId, int classIndex,
                const QString &subject, QString *error);
bool restore(Profile &profile, const QDate &date, QString *error);
} // namespace ProfileOperations
