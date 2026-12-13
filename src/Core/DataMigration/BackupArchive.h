#pragma once
#include "Converters.h"
#include "../Model/Config.h"
#include <QDir>
#include <functional>

namespace Migration {
using Files = QMap<QString, QByteArray>;
struct Backup {
    Files files;
    QString created, build;
    QStringList warnings;
    Config config;
    QMap<QString, Profile> profiles;
    QMap<QString, QString> pluginFolders;
};

struct Options {
    bool profiles = true, settings = false, current = false, plugins = false;
    bool agent = false, credentials = false, cloud = false, other = false;
    QSet<QString> replace;
};

using RestoreJob = std::function<QString()>;
QString checkedPath(const QDir& directory, const QString& relative);
void atomicWrite(const QString& path, const QByteArray& data);
QByteArray seal(const Files& files, const QString& password, bool undo = false);
Backup openArchive(const QString& path, const QString& password, bool undo = false);
Backup capture(const QDir& directory);
void inspect(Backup& backup);
bool credentialsMatch(const Backup& backup, const Config& target);
QString restore(const QDir& directory, const Backup& backup, const Options& options, const QString& password);
QString recover(const QDir& directory, const QString& password);
inline QString journal(const QDir& root) { return root.filePath(QStringLiteral(".migration-rollback")); }
}
