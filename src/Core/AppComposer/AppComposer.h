#ifndef CLASSTOPLAND_NEXT_APPCOMPOSER_H
#define CLASSTOPLAND_NEXT_APPCOMPOSER_H
#include<QObject>
#include"../ProfileManager/ProfileManager.h"
#include"../ConfigManager/ConfigManager.h"
#include"../../CourseBar/CourseBar.h"
#include<QDir>
#include<QMessageBox>
#include <QPointer>
#include <QTimer>
#include <memory>
#include <functional>
#include <optional>

class TaskbarTrayMenu;
class PasswordPromptDialog;
class OnboardingController;
class SettingsWindow;
class AgentWindow;
class PluginCenterWindow;
class AgentService;
class ProfileEditWindow;
class SwapClassesWindow;
class RescheduleWindow;
class QSystemTrayIcon;
class WindowInterceptionService;
class DesktopCountdown;
class ReminderService;
class AutomationService;
class AudioService;
class PluginManager;
class PluginUiHost;
class CourseBarComponentRegistry;
class CloudScheduledProfiles;
class CloudSyncService;
class LocalScheduledProfiles;
class ScheduledProfileCoordinator;
class FullscreenReminderOverlay;
class UpdateService;
struct UpdateInstaller;

#define DATA_PATH (QDir::homePath()+"/ClassTopLand-Next_Data")
#define CONFIG_FILE_PATH (DATA_PATH+"/MainConfig.json")
#define PROFILES_PATH (DATA_PATH+"/profiles")
#define GET_PROFILE_PATH(profileName) (PROFILES_PATH+"/"+profileName+".json")
class AppComposer : public QObject
{
    Q_OBJECT
public:
    AppComposer(QObject *parent = nullptr);
    explicit AppComposer(const QString& dataDirectory, QObject* parent = nullptr);
    ~AppComposer();
    bool startApp();
    QString openPluginPackage(const QString &path, std::function<QString(const QString &)> guard = {},
                              std::function<void(const QJsonObject &, const QString &)> completion = {});
    void setPluginsDisabled(bool disabled) { pluginsDisabled_ = disabled; }
    // Keep the runtime fallback even if its disk commit was denied. The normal
    // startup reload must not restore a UIAccess request that already failed.
    void setStartupUiAccessOverride(bool enabled) { startupUiAccessOverride_ = enabled; }
    // Prepare or cancel the process handoff before committing a restart.
    void setRestartHandler(std::function<bool(const Config&, const QString&, QString*)> prepare,
                           std::function<void()> cancel);
    // Deterministic teardown: destroys the windows, saves config and profile, and
    // drains pending deferred deletions. Called explicitly by main right after the
    // event loop returns, so cleanup no longer depends on scope-exit timing.
    // Safe to call more than once.
    void shutdown();
    std::function<QString()> takeRestoreJob() { return std::move(acceptedRestore_); }
    void setUpdateHandler(std::function<bool(const UpdateInstaller&, bool, QString*)> prepare);

private slots:
    void showTrayMenu();
    void openTrayMenu(const QRect& anchor);
    void showOnboarding();
    void requestExit(int exitCode);
    void showSettingsWindow();
    void showAgentWindow();
    void showPluginCenter();
    void showAgentSettings(const QString &draftSession);
    void showProfileEditorWindow();
    void refreshScheduleMenu();
    void selectWeekSchedule(const QString& id);
    void switchProfile(const QString& id);
    void changeUiAccess(bool enabled);
    void showSwapWindow();
    void showRescheduleWindow();
    void cleanupDateOverrides();

private:
    std::function<QString()> pendingRestore_, acceptedRestore_;
    bool initInstances();
    void dropInstances();
    void ensureTrayMenu();
    void requestUnlock(const QRect& anchor,
                       const QString& title,
                       const QString& message,
                       std::function<void()> onAccepted,
                       std::function<void()> onRejected = {});
    void showScheduleError(const QString& message);
    AgentService* agentService();
    void createSettingsWindow();
    void reclaimSettingsWindow();
    // Places a window on the screen holding the panel, the first time it opens.
    void centerOnPanelScreen(QWidget* window);
    // Hides the panel and brings an already created window to the front.
    void presentWindow(QWidget* window);
    bool prepareToExit(int exitCode);
    QString managedRestart(const QString& profileId, std::optional<bool> uiAccess = {}, bool recovery = false,
                           bool waitForPluginReply = false);
    QString managedExitBlockReason() const;
    QJsonObject pluginRestrictedSettings() const;
    QString applyPluginHostSettings(const QJsonObject& changed);
    void managePluginHostSettings(const QJsonObject& args,
                                  std::function<void(const QJsonObject&, const QJsonValue&)> reply);
    void syncDateAdjustments();
    QString dataDirectory_;
    QString pendingProfileId_;
    std::optional<bool> pendingUiAccess_;
    bool pendingPluginRecovery_ = false;
    std::optional<bool> startupUiAccessOverride_;
    std::function<bool(const Config&, const QString&, QString*)> prepareRestart_;
    std::function<void()> cancelRestart_;
    std::function<bool(const UpdateInstaller&, bool, QString*)> prepareUpdate_;
    bool restartPreparing_ = false;
    bool restartAccepted_ = false;
    bool silentManagedRestart_ = false;
    bool deferExitForPluginReply_ = false;
    bool automationExitPending_ = false;
    bool switchingProfile_ = false;
    bool initialized_ = false;
    bool shutdown_ = false;
    bool pluginsDisabled_ = false;
    bool exitAccepted_ = false;
    bool checkingExit_ = false;
    bool pluginExitGuardReady_ = false;
    bool pluginExitGuardPending_ = false;
    std::unique_ptr<AudioService> audio_;
    std::unique_ptr<PluginManager> plugins_;
    std::unique_ptr<PluginUiHost> pluginUi_;
    std::unique_ptr<CourseBarComponentRegistry> componentRegistry_;
    std::unique_ptr<CourseBar> courseBar;
    std::unique_ptr<DesktopCountdown> desktopCountdown_;
    std::unique_ptr<FullscreenReminderOverlay> fullscreenReminder_;
    std::unique_ptr<LocalScheduledProfiles> localScheduledProfiles_;
    std::unique_ptr<CloudScheduledProfiles> scheduledProfiles_;
    std::unique_ptr<ScheduledProfileCoordinator> scheduledCoordinator_;
    std::unique_ptr<CloudSyncService> cloud_;
    std::unique_ptr<ReminderService> reminders_;
    std::unique_ptr<AutomationService> automation_;
    std::unique_ptr<WindowInterceptionService> windowInterception_;
    std::unique_ptr<QSystemTrayIcon> trayIcon_;
    std::unique_ptr<TaskbarTrayMenu> trayMenu_;
    QPointer<PasswordPromptDialog> unlockDialog_;
    std::unique_ptr<OnboardingController> onboarding_;
    QString pendingScheduleError_;
    std::unique_ptr<UpdateService> update_;
    std::unique_ptr<SettingsWindow> settingsWindow_;
    std::unique_ptr<AgentService> agent_;
    std::unique_ptr<AgentWindow> agentWindow_;
    std::unique_ptr<PluginCenterWindow> pluginCenter_;
    std::unique_ptr<ProfileEditWindow> profileEditorWindow_;
    std::unique_ptr<SwapClassesWindow> swapWindow_;
    std::unique_ptr<RescheduleWindow> rescheduleWindow_;
    QTimer* dateCleanupTimer_ = nullptr;
    QDate lastCleanupDate_;
    bool swapWindowPositioned_ = false;
    bool rescheduleWindowPositioned_ = false;
    struct WindowState {
        QByteArray geometry;
        QString page;
    };
    WindowState settingsWindowState_;
    WindowState profileEditorWindowState_;
    QTimer settingsReclaim_;
    QTimer profileEditorReclaim_;
    QTimer pluginRestartReply_;
    bool settingsReclaimWaiting_ = false;
};


#endif //CLASSTOPLAND_NEXT_APPCOMPOSER_H
