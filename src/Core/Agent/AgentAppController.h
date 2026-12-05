#pragma once

#include <QJsonObject>
#include <QMap>
#include <QString>
#include <functional>

struct Profile;
class CloudSyncService;
class PluginManager;
class UpdateService;
class WindowInterceptionService;

struct AgentHostBindings
{
    WindowInterceptionService *windowInterception = nullptr;
    CloudSyncService *cloud = nullptr;
    UpdateService *update = nullptr;
    std::function<QMap<QString, QString>()> availableComponentTypes;
    std::function<bool()> editorDirty;
    std::function<void()> reloadDesktopCountdown;
    std::function<void()> refreshSettingsProfiles;
    std::function<void()> refreshSettingsCloudAndCountdown;
    std::function<QString(const QString &profileId)> switchProfile;
    std::function<QString(bool enabled)> setUiAccess;
    std::function<QString(const QString &, std::function<QString(const QString &)>,
                          std::function<void(const QJsonObject &, const QString &)>)> installPluginPackage;
    std::function<void(const QString &text)> notifyProfileCanceledDates;
};

namespace AgentAppController
{
QJsonObject readSettings(const QString &section, const AgentHostBindings &host, QString *error);
bool applySettings(const QString &expectedRevision, const QJsonObject &changes, const AgentHostBindings &host,
                   QJsonObject &result, QString *error);
bool executeWindowInterception(const QJsonObject &args, const AgentHostBindings &host,
                               QJsonObject &result, QString *error);
bool executeCloudSync(const QJsonObject &args, const AgentHostBindings &host,
                      QJsonObject &result, QString *error);
bool executeUpdates(const QJsonObject &args, const AgentHostBindings &host,
                    QJsonObject &result, QString *error);
QJsonObject serializeProfileFull(const Profile &profile);
}
