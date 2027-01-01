#ifndef CLASSTOPLAND_NEXT_SETTINGSWINDOW_H
#define CLASSTOPLAND_NEXT_SETTINGSWINDOW_H
#include"ElaWindow.h"
#include <QStringList>
#include <functional>
#include <memory>

class HomeSettingsTab;
class ProfileSettingsTab;
class ScheduledProfilesSettingsTab;
class LocalScheduledProfiles;
class CloudScheduledProfiles;
class ScheduledProfileCoordinator;
class DataMigrationSettingsTab;
class ReminderSettingsTab;
class AutomationSettingsTab;
class AudioService;
class AutomationService;
namespace AppUi { class LazyPages; }
class CourseBarComponentRegistry;
class QTimer;
class AboutDialog;
class UpdateService;
class CourseBarSettingsTab;
class CloudSettingsTab;
class CloudSyncService;
class AppearanceSettingsTab;
class DesktopCountdownSettingsTab;
class WindowInterceptionService;
class WindowInterceptionSettingsTab;
class AgentService;
class AgentSettingsTab;
#ifdef Q_OS_LINUX
class LinuxSettingsTab;
#endif

class SettingsWindow : public ElaWindow
{
    Q_OBJECT
public:
    SettingsWindow(WindowInterceptionService* interception, CourseBarComponentRegistry* registry,
                   CloudSyncService* cloud, std::function<AgentService*()> agent, UpdateService* update,
                   AutomationService* automation = nullptr, AudioService* audio = nullptr,
                   LocalScheduledProfiles* localScheduled = nullptr,
                   CloudScheduledProfiles* cloudScheduled = nullptr,
                   ScheduledProfileCoordinator* scheduledCoordinator = nullptr);
    ~SettingsWindow() override;
    void refreshProfiles();
    void openAgentPage(const QString &draftSession);
    void showProfileError(const QString& message);
    void setUiAccessSwitching(bool switching);
    // Refresh pages whose configuration may have been replaced by the cloud.
    void refreshCloudConfig();
    bool courseBarDefaultsResetPending() const;
    bool hasUnsavedInput() const;
    bool hasUnsavedReminderInput() const;
    bool hasUnsavedAgentInput() const;
    bool confirmAgentExit();
    bool hasPendingOperations() const;
    QString currentPage() const;
    void restorePage(const QString& id);
signals:
    void closed();
    void profileEditorRequested();
    void onboardingRequested();
    void profileSwitchRequested(const QString& id);
    void restoreRequested(std::function<QString()> job);
    void courseBarConfigChanged();
    void desktopCountdownConfigChanged();
    void reminderPreviewRequested(const QString& text);
    void uiAccessChangeRequested(bool enabled);
protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
private:
    AudioService* audio_;
    DataMigrationSettingsTab* migrationTab_ = nullptr;
    std::unique_ptr<AppUi::LazyPages> pages_;
    CourseBarComponentRegistry* registry_ = nullptr;
    CloudSyncService* cloud_ = nullptr;
    LocalScheduledProfiles* localScheduled_ = nullptr;
    CloudScheduledProfiles* cloudScheduled_ = nullptr;
    ScheduledProfileCoordinator* scheduledCoordinator_ = nullptr;
    std::function<AgentService*()> agent_;
    UpdateService* update_ = nullptr;
    void initUI(AutomationService* automation);
    void recordPageVisit(const QString& pageId);
    void flushRecentPages();
    WindowInterceptionService* interception_ = nullptr;
    void showAboutDialog();
    QString aboutNodeKey_;
    QString onboardingNodeKey_;
    QStringList recentPages_;
    bool recentPagesDirty_ = false;
    QTimer* recentPagesFlushTimer_ = nullptr;
    AboutDialog* aboutDialog_ = nullptr;
    QString pendingProfileError_;
    HomeSettingsTab* homeTab_ = nullptr;
    ProfileSettingsTab* profileTab_ = nullptr;
    ScheduledProfilesSettingsTab* scheduledProfilesTab_ = nullptr;
    ReminderSettingsTab* reminderTab_ = nullptr;
    AutomationSettingsTab* automationTab_ = nullptr;
    CourseBarSettingsTab* courseBarTab_ = nullptr;
    AppearanceSettingsTab* appearanceTab_ = nullptr;
    DesktopCountdownSettingsTab* desktopCountdownTab_ = nullptr;
    CloudSettingsTab* cloudTab_ = nullptr;
    WindowInterceptionSettingsTab* interceptionTab_ = nullptr;
    AgentSettingsTab* agentTab_ = nullptr;
#ifdef Q_OS_LINUX
    LinuxSettingsTab* linuxTab_ = nullptr;
#endif
};


#endif
