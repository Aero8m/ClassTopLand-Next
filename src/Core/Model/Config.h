#ifndef CLASSTOPLAND_NEXT_CONFIG_H
#define CLASSTOPLAND_NEXT_CONFIG_H
#include<QString>
#include<QStringList>
#include"CourseBarConfig.h"
#include "AppearanceConfig.h"
#include "WindowInterceptionConfig.h"
#include "DesktopCountdownConfig.h"
#include "PluginConfig.h"
#include "ReminderConfig.h"
#include "TrayMenuConfig.h"
#include "PasswordProtectionConfig.h"
inline bool validProfileId(const QString& id)
{
    return !id.trimmed().isEmpty() && id != QStringLiteral(".") && id != QStringLiteral("..") &&
           !id.contains(QLatin1Char('/')) && !id.contains(QLatin1Char('\\')) &&
           !id.contains(QLatin1Char(':')) && !id.contains(QChar::Null);
}

struct Config
{
    QString profileName = QStringLiteral("Default");
    CourseBarConfig courseBarConfig;
    AppearanceConfig appearanceConfig;
    WindowInterceptionConfig windowInterceptionConfig;
    DesktopCountdownConfig desktopCountdownConfig;
    PluginConfig pluginConfig;
    QJsonObject agentConfig;
    ReminderConfig reminderConfig;
    TrayMenuConfig trayMenuConfig;
    PasswordProtectionConfig passwordProtectionConfig;
    bool automaticUpdates = false;
    QStringList recentSettingsPages;
    QString switchedProfile;
};
#endif //CLASSTOPLAND_NEXT_CONFIG_H
