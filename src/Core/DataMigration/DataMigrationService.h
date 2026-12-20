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
}
