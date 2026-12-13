#pragma once
#include "BackupArchive.h"

namespace Migration {
struct MigrationReport {
    Profile profile;
    QStringList warnings;
    QByteArray contents;
    QString summary() const;
};
QString uniqueName(const QString& name, QSet<QString>& used);
QStringList appendProfiles(const QList<Profile>& profiles);
QList<MigrationReport> readSchedules(const QStringList& paths, const QMap<QString, QByteArray>& selections);
QList<MigrationReport> convertSchedules(const QList<Profile>& profiles, Format format);
bool conflicts(const Profile& profile);
}
