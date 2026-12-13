#include "DataMigrationService.h"
#include "../ProfileManager/ProfileManager.h"
#include <QJsonDocument>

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

QList<MigrationReport> readSchedules(const QStringList& paths, const QMap<QString, QByteArray>& selections)
{
    QList<MigrationReport> results;
    for (const auto& path : paths) {
        MigrationReport item;
        QString error;
        Format format;
        if (selections.contains(path)) {
            const auto data = selections.value(path);
            format = QJsonDocument::fromJson(data).object().contains("ClassPlans") ? Format::ClassIsland : Format::ClassWidgets2;
            if (!ProfileExchange::decode(data, format, item.profile, &item.warnings, &error)) throw path + '\n' + error;
            if (item.profile.name == u"未命名"_s) item.profile.name = QFileInfo(path).completeBaseName();
            item.warnings.append(u"已按选择的分组或周次筛选课表"_s);
        } else if (!ProfileExchange::readImportFile(path, item.profile, format, &item.warnings, &error)) throw path + '\n' + error;
        results.append(item);
    }
    return results;
}

QList<MigrationReport> convertSchedules(const QList<Profile>& profiles, Format format)
{
    QList<MigrationReport> results;
    for (const auto& profile : profiles) {
        MigrationReport item;
        item.profile = profile;
        QString error;
        if (!ProfileExchange::serialize(profile, format, item.contents, &item.warnings, &error)) throw profile.name + '\n' + error;
        results.append(item);
    }
    return results;
}
}
