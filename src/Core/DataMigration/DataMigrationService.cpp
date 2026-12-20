#include "DataMigrationService.h"
#include "../ProfileManager/ProfileManager.h"

namespace Migration {
using namespace Qt::StringLiterals;

QString MigrationReport::summary() const
{
    return u"%1 · %2 个科目 · %3 条时间线 · %4 张周课表"_s.arg(profile.name).arg(profile.subjects.size())
        .arg(profile.timeLines.size()).arg(profile.schedules.size()) +
        (warnings.isEmpty() ? QString() : u"\n注意："_s + warnings.join(u"\n"_s));
}

QString uniqueName(const QString& name, QSet<QString>& used)
{
    QString label = name;
    for (int i = 2; used.contains(label.toCaseFolded()); ++i) label = name + u" (%1)"_s.arg(i);
    used.insert(label.toCaseFolded());
    return label;
}

QStringList appendProfiles(const QList<Profile>& profiles)
{
    auto& manager = ProfileManager::instance();
    QSet<QString> used;
    QString error;
    for (const auto& item : manager.listProfiles(&error)) used.insert(item.name.toCaseFolded());
    require(error.isEmpty(), error);
    QStringList created;
    for (auto profile : profiles) {
        profile.name = uniqueName(profile.name, used);
        QString id;
        if (!manager.createProfile(profile, id, &error)) {
            for (const auto& previous : created) {
                QString message;
                if (!manager.removeProfile(previous, &message)) error += u"\n回滚失败："_s + previous + message;
            }
            throw error;
        }
        created.append(id);
    }
    return created;
}
}
