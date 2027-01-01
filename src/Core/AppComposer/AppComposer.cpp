#include "AppComposer.h"
#include "../Plugins/PluginManager.h"
#include "../Audio/AudioService.h"
#include "../../Ui/Plugins/PluginUiHost.h"
#include "../../PluginCenterWindow/PluginCenterWindow.h"
#include "../../CourseBar/CourseBarComponentRegistry.h"
#include <QScopeGuard>
#include "../../TaskbarTrayMenu/TaskbarTrayMenu.h"
#include "../../Onboarding/OnboardingController.h"
#include "../../SettingsWindow/SettingsWindow.h"
#include "../../AgentWindow/AgentWindow.h"
#include "../../Ui/UiWidgets.h"
#include "../../Ui/PasswordPromptDialog.h"
#include "../../Ui/FullscreenReminderOverlay.h"
#include "../../DesktopCountdown/DesktopCountdown.h"
#include "../../ProfileEditWindow/ProfileEditWindow.h"
#include "../../ProfileEditWindow/ProfileEditSession.h"
#include "../../ScheduleAdjustments/DateScheduleWidgets.h"
#include "../ThemeManager/ThemeManager.h"
#include "../Reminders/ReminderService.h"
#include "../Automation/AutomationService.h"
#include "../CloudSync/CloudScheduledProfiles.h"
#include "../CloudSync/CloudSyncService.h"
#include "../ScheduledProfiles/LocalScheduledProfiles.h"
#include "../ScheduledProfiles/ScheduledProfileCoordinator.h"
#include "../Update/UpdateService.h"
#include "../WindowInterception/WindowInterceptionService.h"
#include "../../Utils/UiAccess/UiAccess.h"
#include "../../Utils/LinuxWindow/LinuxWindowHelper.h"

#include <ElaMessageBar.h>
#include <QApplication>
#include <QCursor>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLoggingCategory>
#include <QScreen>
#include <QScopedValueRollback>
#include <QSystemTrayIcon>
#include <QTimer>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcApp, "ctx.app")
Q_LOGGING_CATEGORY(lcWindowInterception, "ctx.window_interception")

constexpr int WindowReclaimDelayMs = 30000;
constexpr int ReclaimOperationCheckMs = 1000;

bool showStartupError(const QString& message)
{
    QMessageBox::critical(nullptr, QStringLiteral("错误"), message);
    return false;
}
}

AppComposer::AppComposer(QObject* parent) : AppComposer(DATA_PATH, parent)
{
}

AppComposer::AppComposer(const QString& dataDirectory, QObject* parent)
    : QObject(parent), dataDirectory_(QDir(dataDirectory).absolutePath())
{
    settingsReclaim_.setObjectName(QStringLiteral("settingsReclaimTimer"));
    settingsReclaim_.setSingleShot(true);
    settingsReclaim_.setTimerType(Qt::PreciseTimer);
    connect(&settingsReclaim_, &QTimer::timeout, this, &AppComposer::reclaimSettingsWindow);

    profileEditorReclaim_.setObjectName(QStringLiteral("profileEditorReclaimTimer"));
    profileEditorReclaim_.setSingleShot(true);
    profileEditorReclaim_.setTimerType(Qt::PreciseTimer);
    connect(&profileEditorReclaim_, &QTimer::timeout, this, [this] {
        if (!initialized_ || exitAccepted_ || !profileEditorWindow_ || profileEditorWindow_->isVisible() ||
            profileEditorWindow_->session()->isDirty()) return;
        profileEditorWindowState_ = {profileEditorWindow_->saveGeometry(), profileEditorWindow_->currentPage()};
        profileEditorWindow_.reset();
    });
}

AppComposer::~AppComposer()
{
    shutdown();
}

void AppComposer::shutdown()
{
    dropInstances();
    // The tray icon and panel may have queued deferred deletions while hiding.
    // Drain them here so the process is not left with a half-destroyed UI.
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
}

bool AppComposer::initInstances()
{
    if (initialized_) return true;
    qCInfo(lcApp) << "Initializing application services";

    // init config manager
    QString error;
    const QString configPath = QDir(dataDirectory_).filePath(QStringLiteral("MainConfig.json"));
    const bool createConfig = !QFileInfo::exists(configPath);
    if (!ConfigManager::instance().load(configPath, &error)) {
        return showStartupError(QStringLiteral("配置加载失败：%1\n%2").arg(configPath, error));
    }
    if (startupUiAccessOverride_)
        ConfigManager::instance().config().courseBarConfig.uiAccessEnabled = *startupUiAccessOverride_;
    if (createConfig && !ConfigManager::instance().save(&error)) {
        return showStartupError(QStringLiteral("默认配置保存失败：%1\n%2").arg(configPath, error));
    }
    ThemeManager::instance().applyConfiguredTheme();
    // init profile manager
    const QString profilePath = QDir(dataDirectory_).filePath(
        QStringLiteral("profiles/%1.json").arg(ConfigManager::instance().config().profileName));
    if (QFileInfo(profilePath).isSymLink() || QFileInfo(QFileInfo(profilePath).absolutePath()).isJunction() ||
        QFileInfo(QFileInfo(profilePath).absolutePath()).isSymLink())
        return showStartupError(QStringLiteral("档案路径不能是链接"));
    const bool createProfile = !QFileInfo::exists(profilePath);
    if (!ProfileManager::instance().load(profilePath, &error)) {
        return showStartupError(QStringLiteral("档案加载失败：%1\n%2").arg(profilePath, error));
    }
    if (createProfile && !ProfileManager::instance().save(&error)) {
        return showStartupError(QStringLiteral("默认档案保存失败：%1\n%2").arg(profilePath, error));
    }
    // Load local and cached cloud scheduled profiles before CourseBar/reminders start
    // so offline exam boots show the active schedule on frame 1 (Cloud > Local).
    localScheduledProfiles_ = std::make_unique<LocalScheduledProfiles>(dataDirectory_);
    QString localScheduleErr;
    if (!localScheduledProfiles_->load(&localScheduleErr))
        qCWarning(lcApp) << "Local scheduled profiles failed to load:" << localScheduleErr;
    scheduledProfiles_ = std::make_unique<CloudScheduledProfiles>(dataDirectory_);
    QString cloudScheduleErr;
    if (!scheduledProfiles_->loadManifest(&cloudScheduleErr))
        qCWarning(lcApp) << "Cloud scheduled profiles failed to load:" << cloudScheduleErr;
    scheduledCoordinator_ = std::make_unique<ScheduledProfileCoordinator>(
        localScheduledProfiles_.get(), scheduledProfiles_.get());
    connect(scheduledProfiles_.get(), &CloudScheduledProfiles::changed,
            scheduledCoordinator_.get(), [this] {
                if (scheduledCoordinator_) scheduledCoordinator_->evaluate();
            });
    scheduledCoordinator_->evaluate();
    windowInterception_ = std::make_unique<WindowInterceptionService>();
    connect(windowInterception_.get(), &WindowInterceptionService::errorOccurred, this, [] {
        qCWarning(lcWindowInterception) << "Could not apply window interception";
    });
    if (windowInterception_->supported()) windowInterception_->start();
    // init course bar
    audio_ = std::make_unique<AudioService>();
    plugins_ = std::make_unique<PluginManager>(dataDirectory_, pluginsDisabled_);
    const auto syncSoonReminder = [courses = plugins_->courses()] {
        courses->setSoonReminderSeconds(
            qint64(ConfigManager::instance().config().reminderConfig.advanceMinutes) * 60);
    };
    syncSoonReminder();
    connect(&ConfigManager::instance(), &ConfigManager::committed, plugins_->courses(), syncSoonReminder);
    plugins_->setAudioService(audio_.get());
    audio_->initializeCache(dataDirectory_, plugins_->courses());
    pluginUi_ = std::make_unique<PluginUiHost>(plugins_.get());
    connect(plugins_.get(), &PluginManager::panelVisibilityRequested, this, [this](bool visible) {
        if (visible) showTrayMenu();
        else if (trayMenu_) trayMenu_->hideMenu();
    });
    pluginUi_->navigator = [this](const QString &plugin, const QString &page, const QString &component, QString *error) {
        showPluginCenter();
        if (!pluginCenter_) {
            if (error) *error = QStringLiteral("插件中心尚未就绪");
            return false;
        }
        return pluginCenter_->navigate(plugin, page, component, error);
    };
    componentRegistry_ = std::make_unique<CourseBarComponentRegistry>(plugins_.get(), pluginUi_.get());
    plugins_->editorDirty = [this] { return profileEditorWindow_ && profileEditorWindow_->session()->isDirty(); };
    courseBar = std::make_unique<CourseBar>(nullptr, componentRegistry_.get(), plugins_->courses());
    reminders_ = std::make_unique<ReminderService>(plugins_->courses());
    connect(reminders_.get(), &ReminderService::notification, courseBar.get(), &CourseBar::showReminder);
    connect(reminders_.get(), &ReminderService::notification, audio_.get(), [this](const ReminderNotification& item) {
        if (item.soundIndex >= 0)
            audio_->reminder(item.key, ConfigManager::instance().config().reminderConfig.audio,
                             item.soundIndex, item.speechText);
    });
    connect(reminders_.get(), &ReminderService::invalidated, audio_.get(), &AudioService::invalidate);
    connect(reminders_.get(), &ReminderService::invalidated, courseBar.get(), &CourseBar::invalidateReminders);
    connect(componentRegistry_.get(), &CourseBarComponentRegistry::changed, courseBar.get(), &CourseBar::reloadConfig);
    connect(&ConfigManager::instance(), &ConfigManager::courseBarAppearanceChanged, courseBar.get(), &CourseBar::reloadAppearance);
    connect(&ConfigManager::instance(), &ConfigManager::courseBarChanged, courseBar.get(), &CourseBar::reloadConfig);
    connect(plugins_.get(), &PluginManager::notification, this, [this](const QString& title, const QString& message) {
        if (courseBar) courseBar->showNotification(title + QStringLiteral(": ") + message);
        showScheduleError(title + QStringLiteral(": ") + message);
    });
    connect(plugins_.get(), &PluginManager::restartRequested, this, [this] {
        QScopedValueRollback<bool> recovering(pendingPluginRecovery_, true);
        requestExit(TaskbarTrayMenu::RestartExitCode);
        if (!exitAccepted_ && !pluginExitGuardPending_) {
            auto candidate = ConfigManager::instance().config();
            candidate.pluginConfig.recoveryNextStart = false;
            ConfigManager::instance().commit(candidate);
        }
    });
    connect(&ProfileManager::instance(), &ProfileManager::baselineCommitted, this, [this] {
        // Refresh a clean editor synchronously against the baseline profile, never replacing drafts with a temporary exam overlay.
        if (profileEditorWindow_ && !profileEditorWindow_->session()->isDirty())
            profileEditorWindow_->session()->reset(ProfileManager::instance().baselineProfile());
        else if (profileEditorWindow_)
            profileEditorWindow_->session()->syncReminderRules(ProfileManager::instance().baselineProfile().reminderRules);
        QTimer::singleShot(0, this, [this] {
            if (!initialized_) return;
            if (profileEditorWindow_ && !profileEditorWindow_->session()->isDirty())
                profileEditorWindow_->session()->reset(ProfileManager::instance().baselineProfile());
            syncDateAdjustments(); if (settingsWindow_) settingsWindow_->refreshProfiles();
        });
    });
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, [this] {
        QTimer::singleShot(0, this, [this] {
            if (!initialized_) return;
            syncDateAdjustments();
        });
    });
    connect(plugins_.get(), &PluginManager::profileWritten, this, [this](const QJsonArray& canceled) {
        if (canceled.isEmpty()) return;
        QStringList dates;
        for (const auto& date : canceled) dates.append(date.toString());
        showScheduleError(tr("来源课程变化，已取消特殊安排：%1").arg(dates.join(QStringLiteral("、"))));
    });
    desktopCountdown_ = std::make_unique<DesktopCountdown>();
    fullscreenReminder_ = std::make_unique<FullscreenReminderOverlay>();
    cloud_ = std::make_unique<CloudSyncService>(dataDirectory_);
    connect(fullscreenReminder_.get(), &FullscreenReminderOverlay::dismissed, this,
            [this](const QString& deliveryId, bool manual) {
                if (manual && audio_) audio_->stopRemote(deliveryId);
            });
    plugins_->applyHostSettings = [this](const QJsonObject& changed) { return applyPluginHostSettings(changed); };
    pluginRestartReply_.setSingleShot(true);
    connect(&pluginRestartReply_, &QTimer::timeout, this, [this] {
        if (!automationExitPending_) QCoreApplication::exit(TaskbarTrayMenu::RestartExitCode);
    });
    connect(plugins_.get(), &PluginManager::restartResponseDelivered, this, [this] {
        if (!pluginRestartReply_.isActive()) return;
        pluginRestartReply_.stop();
        if (!automationExitPending_) QCoreApplication::exit(TaskbarTrayMenu::RestartExitCode);
    });
    plugins_->restrictedSettingsSnapshot = [this] { return pluginRestrictedSettings(); };
    plugins_->manageHostSettings = [this](const QJsonObject& args, PluginManager::Completion reply) {
        managePluginHostSettings(args, std::move(reply));
    };
    plugins_->pluginSettingsDirty = [this](const QString& id) {
        if (!pluginUi_) return false;
        if (pluginUi_->guarding()) return true;
        for (const auto& value : pluginUi_->snapshots()) {
            const auto view = value.toObject();
            if (view.value(QStringLiteral("plugin")) == id && view.value(QStringLiteral("dirty")).toBool()) return true;
        }
        return false;
    };
    cloud_->setWindowRulesReload([this](QString* error) {
        return windowInterception_ && windowInterception_->reloadFromConfig(error);
    });
    cloud_->setProfileEditorDirty([this] {
        return profileEditorWindow_ && profileEditorWindow_->session()->isDirty();
    });
    cloud_->setReminderEditorDirty([this] {
        return settingsWindow_ && settingsWindow_->hasUnsavedReminderInput();
    });
    cloud_->setPluginManager(plugins_.get());
    cloud_->setPluginTelemetry([this] {
        QJsonArray entries;
        if (plugins_)
            for (const auto& record : plugins_->records())
                entries.append(QJsonObject{{QStringLiteral("id"), record->manifest.id},
                                            {QStringLiteral("running"), record->state == QStringLiteral("运行中")}});
        return entries;
    });
    cloud_->setManagedRestart([this](const QString& id) { return managedRestart(id); });
    cloud_->setPowerOperationGuard([this] { return managedExitBlockReason(); });
    connect(cloud_.get(), &CloudSyncService::displayConfigApplied, this, [this] {
        ThemeManager::instance().applyConfiguredTheme();
        if (desktopCountdown_) desktopCountdown_->reloadConfig();
        if (settingsWindow_) settingsWindow_->refreshCloudConfig();
    });
    connect(cloud_.get(), &CloudSyncService::cloudProfileSwitchRequested, this,
            [this](const QString& id) { switchProfile(id); });
    connect(cloud_.get(), &CloudSyncService::managedNotification, this, [this](const QString& message) {
        if (trayIcon_) trayIcon_->showMessage(tr("教室通知"), message, QSystemTrayIcon::Information);
    });
    connect(cloud_.get(), &CloudSyncService::remoteReminderReceived, this,
            [this](const RemoteReminderPayload& payload) {
                const QString title = payload.title.trimmed().isEmpty() ? tr("教室通知") : payload.title.trimmed();
                const QString bannerText = payload.title.trimmed().isEmpty()
                    ? payload.message
                    : payload.title.trimmed() + QStringLiteral(" · ") + payload.message;
                const int durationMs = qBound(1000, payload.durationSeconds * 1000, 300000);
                const bool barEnabled = ConfigManager::instance().config().courseBarConfig.enable && courseBar;

                if (payload.displayMode == QStringLiteral("fullscreen")) {
                    if (fullscreenReminder_)
                        fullscreenReminder_->showReminder(payload.deliveryId, title, payload.message, durationMs);
                } else {
                    const bool wantBar = payload.displayMode == QStringLiteral("course_bar") ||
                                         payload.displayMode == QStringLiteral("both");
                    const bool wantTray = payload.displayMode == QStringLiteral("tray") ||
                                          payload.displayMode == QStringLiteral("both") ||
                                          (wantBar && !barEnabled);
                    if (wantBar && barEnabled) {
                        ReminderNotification item;
                        item.key = QStringLiteral("remote/") + payload.deliveryId;
                        item.occurrence = item.key;
                        item.text = bannerText;
                        item.durationMs = durationMs;
                        item.isRemote = true;
                        courseBar->showReminder(item);
                    }
                    if (wantTray && trayIcon_)
                        trayIcon_->showMessage(title, payload.message, QSystemTrayIcon::Information, durationMs);
                }

                if (!payload.soundEnabled && !payload.ttsEnabled) {
                    if (cloud_) cloud_->reportRemoteReminderResult(payload.deliveryId, QStringLiteral("applied"));
                    return;
                }
                AudioService::RemoteNoticeAudio audio;
                audio.soundEnabled = payload.soundEnabled;
                audio.sound = payload.sound;
                audio.soundVolume = payload.soundVolume;
                audio.ttsEnabled = payload.ttsEnabled;
                audio.ttsVolume = payload.ttsVolume;
                audio.edgeEnabled = payload.edgeEnabled;
                audio.edgeVoice = payload.edgeVoice;
                audio.voice = payload.voice;
                audio.rate = payload.rate;
                audio.pitch = payload.pitch;
                const QString spoken = payload.ttsText.trimmed().isEmpty() ? payload.message : payload.ttsText;
                QPointer<CloudSyncService> cloudGuard(cloud_.get());
                const QString deliveryId = payload.deliveryId;
                audio_->playRemoteNotice(deliveryId, audio, spoken,
                    [cloudGuard, deliveryId](const QString& note, bool) {
                        if (cloudGuard)
                            cloudGuard->reportRemoteReminderResult(deliveryId, QStringLiteral("applied"), note);
                    });
            });
    connect(cloud_.get(), &CloudSyncService::cloudProfileUpdated, this, [this] {
        if (settingsWindow_) settingsWindow_->refreshProfiles();
    });
    trayIcon_ = std::make_unique<QSystemTrayIcon>(QIcon(QStringLiteral(":/res/images/icon.png")));
    trayIcon_->setToolTip(QStringLiteral("ClassTopLand Next"));
    connect(trayIcon_.get(), &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger || reason == QSystemTrayIcon::Context)
            QTimer::singleShot(0, this, &AppComposer::showTrayMenu);
    });
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        qCWarning(lcApp) << "System tray is not available";
    trayIcon_->show();
    update_ = std::make_unique<UpdateService>();
    cloud_->setUpdateService(update_.get(), [this] { return managedExitBlockReason(); });
    const auto loadUpdatePreference = [this] {
        if (update_) update_->setAutomaticUpdates(ConfigManager::instance().config().automaticUpdates);
    };
    connect(&ConfigManager::instance(), &ConfigManager::committed, update_.get(), loadUpdatePreference);
    connect(update_.get(), &UpdateService::changed, this, [this] {
        if (trayMenu_) trayMenu_->setUpdateOnQuit(update_->readyToInstallOnQuit());
    });
    connect(update_.get(), &UpdateService::installRequested, this, [this](bool restartAfterInstall) {
        if (update_->managedUpdate()) {
            const QString blocked = managedExitBlockReason();
            if (!blocked.isEmpty()) {
                update_->installationDeferred(blocked, "managed_exit_blocked");
                return;
            }
            const QScopedValueRollback<bool> silent(silentManagedRestart_, true);
            requestExit(TaskbarTrayMenu::UpdateExitCode);
            if (!exitAccepted_ && update_->state() == UpdateService::State::Preparing)
                update_->installationDeferred(tr("客户端未能准备退出并安装更新。"), "exit_preparation_failed");
            return;
        }
        if (!initialized_ || exitAccepted_ || checkingExit_ || restartPreparing_ || restartAccepted_
            || pluginExitGuardPending_ || pluginExitGuardReady_) {
            update_->installationDeferred(tr("客户端正在处理另一项退出操作，请稍后重试。"), "exit_in_progress");
            return;
        }
        requestExit(restartAfterInstall ? TaskbarTrayMenu::UpdateExitCode : TaskbarTrayMenu::UpdateOnQuitExitCode);
    });
    loadUpdatePreference();
    connect(courseBar.get(), &CourseBar::scheduleStatusChanged,
            this, &AppComposer::refreshScheduleMenu);
    QApplication::setQuitOnLastWindowClosed(false);

    initialized_ = true;
    plugins_->start();
    reminders_->start();
    automation_ = std::make_unique<AutomationService>(plugins_->courses(), plugins_->actions(), courseBar.get());
    connect(automation_.get(), &AutomationService::reminder, this, [this](const QString& id, const QString& text, int seconds) {
        ReminderNotification item;
        item.key = QStringLiteral("rule/") + id;
        item.text = text;
        item.durationMs = seconds * 1000;
        courseBar->showReminder(item);
    });
    auto* switchGuard = new QTimer(automation_.get());
    switchGuard->setSingleShot(true);
    if (!ConfigManager::instance().config().switchedProfile.isEmpty()) switchGuard->start(10000);
    connect(automation_.get(), &AutomationService::applicationAction, this, [this, switchGuard](const QString& type, const QString& arg) {
        if (type == "switch") {
            if (settingsWindow_ && settingsWindow_->hasPendingOperations()) {
                qCWarning(lcApp) << "Skipped automatic profile switch during settings operation";
                emit automation_->status(tr("设置窗口有未完成的操作，已跳过本次自动切换"));
            } else if (switchGuard->isActive()) {
                qCWarning(lcApp) << "Suppressed recursive profile switch";
                emit automation_->status(tr("为避免循环重启，切换后的 10 秒内暂停自动切换档案"));
            } else switchProfile(arg);
        } else if (type == "barOn" || type == "barOff") courseBar->setVisible(type == "barOn");
        else desktopCountdown_->setVisible(type == "timerOn");
    });
    auto startupConfig = ConfigManager::instance().config();
    bool switched = startupConfig.switchedProfile == startupConfig.profileName;
    if (!startupConfig.switchedProfile.isEmpty()) {
        startupConfig.switchedProfile.clear();
        if (!ConfigManager::instance().commit(startupConfig, &error)) {
            qCWarning(lcApp) << "Cannot consume profile switch" << error;
            switched = false;
        }
    }
    automation_->start(switched);
    cloud_->setAutomation(automation_.get());
    cloud_->setScheduledProfiles(scheduledProfiles_.get());
    connect(scheduledCoordinator_.get(), &ScheduledProfileCoordinator::transitionOccurred,
            this, [this](ScheduledProfiles::Source source, const QString& message) {
                const QString title = source == ScheduledProfiles::Source::Cloud
                    ? tr("集控定时档案") : tr("本地定时档案");
                if (trayIcon_) trayIcon_->showMessage(title, message, QSystemTrayIcon::Information);
                if (settingsWindow_) settingsWindow_->refreshProfiles();
            });
    connect(scheduledCoordinator_.get(), &ScheduledProfileCoordinator::changed, this, [this] {
        if (settingsWindow_) settingsWindow_->refreshProfiles();
    });
    cloud_->start();
    cleanupDateOverrides();
    dateCleanupTimer_ = new QTimer(this);
    dateCleanupTimer_->setObjectName(QStringLiteral("dateScheduleCleanupTimer"));
    dateCleanupTimer_->setInterval(60000);
    connect(dateCleanupTimer_, &QTimer::timeout, this, &AppComposer::cleanupDateOverrides);
    dateCleanupTimer_->start();
    if (createConfig) QTimer::singleShot(0, this, &AppComposer::showOnboarding);
    qCInfo(lcApp) << "Application services initialized";
    return true;
}

void AppComposer::dropInstances()
{
    if (!initialized_) return;
    initialized_ = false;
    if (shutdown_) return;
    shutdown_ = true;
    onboarding_.reset();
    if (dateCleanupTimer_) dateCleanupTimer_->stop();
    settingsReclaim_.stop();
    profileEditorReclaim_.stop();
    if (agent_) {
        agent_->stop();
        agent_->setHostBindings({});
    }
    // Stop the cloud service before any manager persists state on exit.
    if (cloud_) {
        cloud_->stop();
        cloud_.reset();
    }
    automation_.reset();
    if (reminders_) reminders_->stop();
    reminders_.reset();
    swapWindow_.reset();
    rescheduleWindow_.reset();
    if (agent_) agent_->stop();
    agentWindow_.reset();
    pluginCenter_.reset();
    if (pluginUi_) pluginUi_->closeDialogs();
    if (plugins_) plugins_->stopAll();
    settingsWindow_.reset();
    scheduledCoordinator_.reset();
    scheduledProfiles_.reset();
    localScheduledProfiles_.reset();
    update_.reset();
    agent_.reset();
    windowInterception_.reset();
    profileEditorWindow_.reset();
    if (unlockDialog_) {
        unlockDialog_->disconnect(this);
        unlockDialog_->close();
        unlockDialog_->deleteLater();
        unlockDialog_.clear();
    }
    trayMenu_.reset();
    trayIcon_.reset();
    courseBar.reset();
    componentRegistry_.reset();
    pluginUi_.reset();
    plugins_.reset();
    audio_.reset();
    fullscreenReminder_.reset();
    desktopCountdown_.reset();
    ConfigManager::instance().save();
    ProfileManager::instance().save();
    qCInfo(lcApp) << "Application services stopped";
}

bool AppComposer::startApp()
{
    if (!initInstances()) return false;
    courseBar->setVisible(ConfigManager::instance().config().courseBarConfig.enable);
    return initialized_;
}

void AppComposer::showOnboarding()
{
    if (!initialized_ || exitAccepted_ || restartPreparing_ || restartAccepted_) return;
    if (!onboarding_) {
        onboarding_ = std::make_unique<OnboardingController>(
            [this]() -> TaskbarTrayMenu* {
                const QRect anchor = trayIcon_ ? trayIcon_->geometry() : QRect();
                if (ConfigManager::instance().config().passwordProtectionConfig.enabled &&
                    (!trayMenu_ || !trayMenu_->isVisible() || trayMenu_->isHiding() || trayMenu_->isLocked())) {
                    ensureTrayMenu();
                    trayMenu_->showLockedMenu(anchor);
                } else {
                    if (trayMenu_ && trayMenu_->isLocked()) trayMenu_->clearLock();
                    openTrayMenu(anchor);
                }
                return trayMenu_.get();
            },
            [this] { showProfileEditorWindow(); return profileEditorWindow_.get(); },
            [this]() -> SettingsWindow* {
                if (settingsWindow_ && (settingsWindow_->hasUnsavedInput() || settingsWindow_->hasPendingOperations()))
                    return nullptr;
                settingsReclaim_.stop();
                if (!settingsWindow_) {
                    createSettingsWindow();
                    settingsWindow_->restorePage(settingsWindowState_.page);
                }
                return settingsWindow_.get();
            });
        connect(onboarding_.get(), &OnboardingController::finished, this, [this](bool edit) {
            if (settingsWindow_ && !settingsWindow_->isVisible())
                settingsReclaim_.start(WindowReclaimDelayMs);
            if (edit) showProfileEditorWindow();
            else if (profileEditorWindow_ && !profileEditorWindow_->isVisible())
                profileEditorReclaim_.start(WindowReclaimDelayMs);
        });
    }
    profileEditorReclaim_.stop();
    onboarding_->start(courseBar.get(), profileEditorWindow_.get());
}

void AppComposer::requestUnlock(const QRect& anchor,
                                const QString& title,
                                const QString& message,
                                std::function<void()> onAccepted,
                                std::function<void()> onRejected)
{
    if (unlockDialog_) {
        unlockDialog_->raise();
        unlockDialog_->activateWindow();
        return;
    }
    auto* dialog = new PasswordPromptDialog(title, message, tr("解锁"));
    dialog->setValidator([](const QString& input) {
        if (input.isEmpty()) return AppComposer::tr("请输入密码");
        if (!PasswordProtection::verify(ConfigManager::instance().config().passwordProtectionConfig, input))
            return AppComposer::tr("密码错误，请重试");
        return QString();
    });
    unlockDialog_ = dialog;
    connect(dialog, &QDialog::finished, this,
            [this, dialog, onAccepted = std::move(onAccepted), onRejected = std::move(onRejected)](int result) mutable {
        if (unlockDialog_ == dialog) unlockDialog_.clear();
        dialog->deleteLater();
        if (!initialized_ || exitAccepted_ || restartPreparing_ || restartAccepted_) return;
        if (result == QDialog::Accepted) {
            if (onAccepted) onAccepted();
        } else if (onRejected) {
            onRejected();
        }
    });
    dialog->positionNear(anchor);
    dialog->show();
    dialog->raise();
    dialog->activateWindow();
}

void AppComposer::ensureTrayMenu()
{
    if (trayMenu_) return;
    trayMenu_ = std::make_unique<TaskbarTrayMenu>();
    trayMenu_->setTrayMenuConfig(ConfigManager::instance().config().trayMenuConfig);
    trayMenu_->setUnlockValidator([](const QString& input) {
        if (input.isEmpty()) return AppComposer::tr("请输入密码");
        if (!PasswordProtection::verify(ConfigManager::instance().config().passwordProtectionConfig, input))
            return AppComposer::tr("密码错误，请重试");
        return QString();
    });
    connect(trayMenu_.get(), &TaskbarTrayMenu::unlocked, this, [this] {
        refreshScheduleMenu();
        if (!pendingScheduleError_.isEmpty())
            trayMenu_->showScheduleError(std::exchange(pendingScheduleError_, {}));
    });
    connect(&ConfigManager::instance(), &ConfigManager::trayMenuChanged, trayMenu_.get(), [this] {
        if (trayMenu_) trayMenu_->setTrayMenuConfig(ConfigManager::instance().config().trayMenuConfig);
    });
    connect(trayMenu_.get(), &TaskbarTrayMenu::trayMenuConfigSaveRequested, this,
            [this](const TrayMenuConfig& trayConfig) {
        auto candidate = ConfigManager::instance().config();
        candidate.trayMenuConfig = trayConfig;
        QString error;
        if (!ConfigManager::instance().commit(candidate, &error)) {
            if (trayMenu_) trayMenu_->showLayoutSaveError(error);
            return;
        }
        if (trayMenu_) trayMenu_->confirmLayoutSaved(candidate.trayMenuConfig);
    });
    auto refreshButtons = [this] { trayMenu_->setPluginButtons(plugins_->panelButtons()); };
    connect(plugins_.get(), &PluginManager::panelChanged, trayMenu_.get(), refreshButtons);
    connect(plugins_.get(), &PluginManager::contributionsChanged, trayMenu_.get(), refreshButtons);
    refreshButtons();
    connect(trayMenu_.get(), &TaskbarTrayMenu::pluginButtonRequested, this,
            [this](const QString& plugin, const QString& id, quint64 generation, bool keepOpen) {
        const auto error = plugins_->clickPanelButton(plugin, id, generation);
        if (!error.isEmpty()) emit plugins_->notification(tr("插件快捷方式"), error.value("message").toString());
        if (keepOpen) openTrayMenu(trayIcon_ ? trayIcon_->geometry() : QRect());
    });
    connect(trayMenu_.get(), &TaskbarTrayMenu::pluginsRequested, this, &AppComposer::showPluginCenter);
    connect(trayMenu_.get(), &TaskbarTrayMenu::settingsRequested, this, &AppComposer::showSettingsWindow);
    connect(trayMenu_.get(), &TaskbarTrayMenu::agentRequested, this, &AppComposer::showAgentWindow);
    connect(trayMenu_.get(), &TaskbarTrayMenu::profileEditorRequested, this, &AppComposer::showProfileEditorWindow);
    connect(trayMenu_.get(), &TaskbarTrayMenu::weekScheduleRequested, this, &AppComposer::selectWeekSchedule);
    connect(trayMenu_.get(), &TaskbarTrayMenu::swapWindowRequested, this, &AppComposer::showSwapWindow);
    connect(trayMenu_.get(), &TaskbarTrayMenu::rescheduleWindowRequested, this, &AppComposer::showRescheduleWindow);
    connect(trayMenu_.get(), &TaskbarTrayMenu::restartRequested, this, [this] {
        requestExit(TaskbarTrayMenu::RestartExitCode);
    });
    connect(trayMenu_.get(), &TaskbarTrayMenu::quitRequested, this, [this] {
        if (update_->readyToInstallOnQuit()) update_->installOnQuit();
        else requestExit(0);
    });
    trayMenu_->setUpdateOnQuit(update_->readyToInstallOnQuit());
}

void AppComposer::showTrayMenu()
{
    if (!initialized_ || exitAccepted_ || restartPreparing_ || restartAccepted_) return;
    if (trayMenu_ && !trayMenu_->isVisible() && trayMenu_->wasRecentlyDismissedByDeactivate())
        return;
    const QRect anchor = trayIcon_ ? trayIcon_->geometry() : QRect();
    if (ConfigManager::instance().config().passwordProtectionConfig.enabled &&
        (!trayMenu_ || !trayMenu_->isVisible() || trayMenu_->isHiding() || trayMenu_->isLocked())) {
        if (unlockDialog_) {
            unlockDialog_->raise();
            unlockDialog_->activateWindow();
            return;
        }
        ensureTrayMenu();
        trayMenu_->showLockedMenu(anchor);
        return;
    }
    if (trayMenu_ && trayMenu_->isLocked()) {
        const bool wasVisible = trayMenu_->isVisible() && !trayMenu_->isHiding();
        trayMenu_->clearLock();
        if (wasVisible) {
            refreshScheduleMenu();
            if (!pendingScheduleError_.isEmpty())
                trayMenu_->showScheduleError(std::exchange(pendingScheduleError_, {}));
        }
    }
    openTrayMenu(anchor);
}

void AppComposer::openTrayMenu(const QRect& anchor)
{
    if (!initialized_ || exitAccepted_ || restartPreparing_ || restartAccepted_) return;
    ensureTrayMenu();
    refreshScheduleMenu();
    if (!pendingScheduleError_.isEmpty())
        trayMenu_->showScheduleError(std::exchange(pendingScheduleError_, {}));
    trayMenu_->showMenu(anchor);
}

void AppComposer::showScheduleError(const QString& message)
{
    if (trayMenu_ && !trayMenu_->isLocked()) trayMenu_->showScheduleError(message);
    else pendingScheduleError_ = message;
}

void AppComposer::requestExit(int exitCode)
{
    if (!initialized_ || exitAccepted_ || checkingExit_ || pluginExitGuardPending_) return;
    if (onboarding_) onboarding_->cancel();
    {
        const QScopedValueRollback<bool> checking(checkingExit_, true);
        if (!prepareToExit(exitCode)) return;
    }
    exitAccepted_ = true;
    if (exitCode == TaskbarTrayMenu::RestartExitCode) acceptedRestore_ = pendingRestore_;
    for (QWidget* window : {static_cast<QWidget*>(settingsWindow_.get()),
                           static_cast<QWidget*>(profileEditorWindow_.get()),
                           static_cast<QWidget*>(swapWindow_.get()),
                           static_cast<QWidget*>(rescheduleWindow_.get())}) {
        if (window) window->setEnabled(false);
    }
    if (trayMenu_) trayMenu_->setEnabled(false);
    qCInfo(lcApp) << "Exit accepted, code" << exitCode;
    // The plugin reply and exit rules wait concurrently. Either may finish first.
    automationExitPending_ = true;
    if (deferExitForPluginReply_) pluginRestartReply_.start(1500);
    auto finish = [this, exitCode] {
        automationExitPending_ = false;
        if (!pluginRestartReply_.isActive()) QCoreApplication::exit(exitCode);
    };
    if (automation_) automation_->shutdown(!pendingProfileId_.isEmpty(), finish);
    else QTimer::singleShot(0, this, finish);
}

void AppComposer::showPluginCenter()
{
    if(!initialized_) return;
    if (!pluginCenter_) {
        pluginCenter_ = std::make_unique<PluginCenterWindow>(plugins_.get(), pluginUi_.get(), nullptr, cloud_.get());
        centerOnPanelScreen(pluginCenter_.get());
    }
    presentWindow(pluginCenter_.get());
}

QString AppComposer::openPluginPackage(const QString &path, std::function<QString(const QString &)> guard,
                                       std::function<void(const QJsonObject &, const QString &)> completion)
{
    if (!initialized_ || exitAccepted_ || checkingExit_ || restartPreparing_ || restartAccepted_ ||
        pluginExitGuardPending_ || pluginExitGuardReady_)
        return tr("应用正在启动、退出或重启，请稍后重试");
    if (ConfigManager::instance().config().passwordProtectionConfig.enabled &&
        (!pluginCenter_ || !pluginCenter_->isVisible())) {
        if (unlockDialog_) {
            unlockDialog_->raise();
            unlockDialog_->activateWindow();
            return tr("请先完成当前的密码验证");
        }
        if (trayMenu_ && trayMenu_->isLocked()) trayMenu_->hideMenu();
        const QRect anchor = trayIcon_ ? trayIcon_->geometry() : QRect();
        auto sharedCompletion = std::make_shared<std::function<void(const QJsonObject &, const QString &)>>(
            std::move(completion));
        requestUnlock(
            anchor,
            tr("解锁以安装插件包"),
            tr("已启用密码保护，请输入密码以打开插件中心并安装插件包。"),
            [this, path, guard = std::move(guard), sharedCompletion]() mutable {
                if (!initialized_ || exitAccepted_ || checkingExit_ || restartPreparing_ || restartAccepted_ ||
                    pluginExitGuardPending_ || pluginExitGuardReady_) {
                    const QString message = AppComposer::tr("应用正在启动、退出或重启，请稍后重试");
                    if (*sharedCompletion) (*sharedCompletion)({}, message);
                    else QMessageBox::information(nullptr, AppComposer::tr("无法打开插件包"), message);
                    return;
                }
                showPluginCenter();
                const QString error = pluginCenter_->queuePackage(
                    path,
                    std::move(guard),
                    [sharedCompletion](const QJsonObject& result, const QString& failure) {
                        if (*sharedCompletion) (*sharedCompletion)(result, failure);
                    });
                if (!error.isEmpty()) {
                    if (*sharedCompletion) (*sharedCompletion)({}, error);
                    else QMessageBox::information(nullptr, AppComposer::tr("无法打开插件包"), error);
                }
            },
            [sharedCompletion] {
                if (*sharedCompletion)
                    (*sharedCompletion)(QJsonObject{{QStringLiteral("status"), QStringLiteral("cancelled")}},
                                        AppComposer::tr("已取消密码验证"));
            });
        return {};
    }
    showPluginCenter();
    return pluginCenter_->queuePackage(path, std::move(guard), std::move(completion));
}

void AppComposer::showAgentWindow()
{
    if (!initialized_ || restartPreparing_ || restartAccepted_) return;
    if (!agentWindow_) {
        agentWindow_ = std::make_unique<AgentWindow>(agentService());
        connect(agentWindow_.get(), &AgentWindow::settingsRequested, this, &AppComposer::showAgentSettings);
        centerOnPanelScreen(agentWindow_.get());
        presentWindow(agentWindow_.get());
        return;
    }
    presentWindow(agentWindow_.get());
}

AgentService* AppComposer::agentService()
{
    if (!agent_) {
        agent_ = std::make_unique<AgentService>(dataDirectory_, plugins_.get());
        AgentHostBindings bindings;
        bindings.windowInterception = windowInterception_.get();
        bindings.cloud = cloud_.get();
        bindings.update = update_.get();
        bindings.availableComponentTypes = [this] {
            return componentRegistry_ ? componentRegistry_->types() : QMap<QString, QString>{};
        };
        bindings.editorDirty = [this] {
            return profileEditorWindow_ && profileEditorWindow_->session()->isDirty();
        };
        bindings.reloadDesktopCountdown = [this] {
            if (desktopCountdown_) desktopCountdown_->reloadConfig();
        };
        bindings.refreshSettingsProfiles = [this] {
            if (settingsWindow_) settingsWindow_->refreshProfiles();
        };
        bindings.refreshSettingsCloudAndCountdown = [this] {
            if (settingsWindow_) settingsWindow_->refreshCloudConfig();
        };
        bindings.notifyProfileCanceledDates = [this](const QString& text) {
            showScheduleError(text);
        };
        bindings.switchProfile = [this](const QString& id) -> QString {
            const auto reason = managedExitBlockReason();
            if (!reason.isEmpty()) return reason;
            if (!prepareRestart_) return tr("当前运行模式不支持重启切换");
            QTimer::singleShot(0, this, [this, id] { switchProfile(id); });
            return {};
        };
        bindings.setUiAccess = [this](bool enabled) -> QString {
            const auto reason = managedExitBlockReason();
            if (!reason.isEmpty()) return reason;
            if (!UiAccess::supported() || !prepareRestart_) return tr("当前环境不支持切换增强置顶");
            const auto& cfg = ConfigManager::instance().config().courseBarConfig;
            if (enabled == cfg.uiAccessEnabled && enabled == UiAccess::enabled())
                return tr("增强置顶已处于目标状态");
            QTimer::singleShot(0, this, [this, enabled] { changeUiAccess(enabled); });
            return {};
        };
        bindings.installPluginPackage = [this](const QString &path, auto guard, auto completion) {
            return openPluginPackage(path, std::move(guard), std::move(completion));
        };
        agent_->setHostBindings(std::move(bindings));
        connect(agent_.get(), &AgentService::profilesChanged, this, [this] {
            if (settingsWindow_) settingsWindow_->refreshProfiles();
        });
    }
    return agent_.get();
}

void AppComposer::showAgentSettings(const QString &draftSession)
{
    if (!initialized_ || exitAccepted_ || restartPreparing_ || restartAccepted_) return;
    settingsReclaim_.stop();
    if (!settingsWindow_) createSettingsWindow();
    settingsWindow_->openAgentPage(draftSession);
    presentWindow(settingsWindow_.get());
}

void AppComposer::showSettingsWindow()
{
    if (!initialized_ || exitAccepted_) return;
    settingsReclaim_.stop();
    if (!settingsWindow_) {
        createSettingsWindow();
        settingsWindow_->restorePage(settingsWindowState_.page);
    } else if (settingsWindow_->isVisible()) {
        settingsWindow_->refreshProfiles();
    }
    presentWindow(settingsWindow_.get());
}

void AppComposer::createSettingsWindow()
{
    settingsWindow_ = std::make_unique<SettingsWindow>(
        windowInterception_.get(), componentRegistry_.get(), cloud_.get(),
        [this] { return agentService(); }, update_.get(), automation_.get(), audio_.get(),
        localScheduledProfiles_.get(), scheduledProfiles_.get(), scheduledCoordinator_.get());
    connect(settingsWindow_.get(), &SettingsWindow::profileEditorRequested, this, &AppComposer::showProfileEditorWindow);
    connect(settingsWindow_.get(), &SettingsWindow::onboardingRequested, this, &AppComposer::showOnboarding);
    connect(settingsWindow_.get(), &SettingsWindow::profileSwitchRequested, this, &AppComposer::switchProfile);
    connect(settingsWindow_.get(), &SettingsWindow::restoreRequested, this, [this](std::function<QString()> job) {
        QScopedValueRollback<std::function<QString()>> restoring(pendingRestore_, std::move(job));
        requestExit(TaskbarTrayMenu::RestartExitCode);
    });
    connect(settingsWindow_.get(), &SettingsWindow::desktopCountdownConfigChanged,
            desktopCountdown_.get(), &DesktopCountdown::reloadConfig);
    connect(settingsWindow_.get(), &SettingsWindow::reminderPreviewRequested,
            courseBar.get(), qOverload<const QString&>(&CourseBar::showNotification));
    connect(settingsWindow_.get(), &SettingsWindow::uiAccessChangeRequested, this, &AppComposer::changeUiAccess);
    connect(settingsWindow_.get(), &SettingsWindow::closed, audio_.get(), &AudioService::stopPreview);
    connect(settingsWindow_.get(), &SettingsWindow::closed, this, [this] {
        settingsReclaimWaiting_ = settingsWindow_->hasPendingOperations() || pluginExitGuardPending_ ||
                                  (pluginUi_ && pluginUi_->guarding());
        settingsReclaim_.start(settingsReclaimWaiting_ ? ReclaimOperationCheckMs : WindowReclaimDelayMs);
    });
    if (settingsWindowState_.geometry.isEmpty() || !settingsWindow_->restoreGeometry(settingsWindowState_.geometry))
        centerOnPanelScreen(settingsWindow_.get());
}

void AppComposer::reclaimSettingsWindow()
{
    if (!initialized_ || exitAccepted_ || !settingsWindow_ || settingsWindow_->isVisible()) return;
    if (settingsWindow_->hasPendingOperations() || pluginExitGuardPending_ || pluginExitGuardReady_ ||
        (pluginUi_ && pluginUi_->guarding())) {
        settingsReclaimWaiting_ = true;
        settingsReclaim_.start(ReclaimOperationCheckMs);
        return;
    }
    if (std::exchange(settingsReclaimWaiting_, false)) {
        settingsReclaim_.start(WindowReclaimDelayMs);
        return;
    }
    if (settingsWindow_->hasUnsavedInput()) return;
    settingsWindowState_ = {settingsWindow_->saveGeometry(), settingsWindow_->currentPage()};
    settingsWindow_.reset();
}

void AppComposer::showProfileEditorWindow()
{
    if (!initialized_ || exitAccepted_) return;
    profileEditorReclaim_.stop();
    if (!profileEditorWindow_) {
        profileEditorWindow_ = std::make_unique<ProfileEditWindow>();
        connect(profileEditorWindow_.get(), &ProfileEditWindow::profileSaved, this, [this] {
            courseBar->reloadProfile();
            refreshScheduleMenu();
            if (swapWindow_) swapWindow_->refreshProfile(ProfileManager::instance().baselineProfile());
            if (rescheduleWindow_) rescheduleWindow_->refreshProfile(ProfileManager::instance().baselineProfile());
            if (settingsWindow_) settingsWindow_->refreshProfiles();
        });
        connect(profileEditorWindow_.get(), &ProfileEditWindow::closed, this, [this] {
            profileEditorReclaim_.start(WindowReclaimDelayMs);
        });
        if (profileEditorWindowState_.geometry.isEmpty() ||
            !profileEditorWindow_->restoreGeometry(profileEditorWindowState_.geometry))
            centerOnPanelScreen(profileEditorWindow_.get());
        profileEditorWindow_->restorePage(profileEditorWindowState_.page);
    }
    presentWindow(profileEditorWindow_.get());
}

void AppComposer::refreshScheduleMenu()
{
    if (!trayMenu_ || !courseBar) return;
    const auto& manager = ProfileManager::instance();
    const auto& profile = manager.baselineProfile();
    const auto temporary = manager.temporaryProfile();
    QList<TaskbarTrayMenu::ScheduleChoice> choices;
    const int weekday = QDate::currentDate().dayOfWeek();
    for (const auto& week : profile.schedules) {
        int count = 0;
        for (const auto& day : week.daySchedules) if (day.enableDay == weekday) count += day.classes.size();
        QString mode;
        switch (week.mode) {
        case WeekScheduleMode::All: mode = tr("全部周"); break;
        case WeekScheduleMode::Odd: mode = tr("单周"); break;
        case WeekScheduleMode::Even: mode = tr("双周"); break;
        }
        const QString detail = count ? tr("%1 · 今日 %2 节").arg(mode).arg(count)
                                     : tr("%1 · 今日无课程").arg(mode);
        choices.append({week.id, week.name, detail});
    }
    trayMenu_->setScheduleChoices(choices, profile.activeWeekScheduleId);
    QString status = courseBar->scheduleStatus();
    if (temporary) {
        const QString source = temporary->source == ProfileManager::TemporarySource::Local
            ? tr("本地临时档案") : tr("集控临时档案");
        const QString banner = tr("%1：%2（%3 自动恢复）")
            .arg(source, temporary->title, temporary->endsAtUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")));
        status = status.isEmpty() ? banner : banner + QStringLiteral(" · ") + status;
    }
    trayMenu_->setScheduleStatus(status, courseBar->hasCourseViews());
}

void AppComposer::showRescheduleWindow()
{
    if (!initialized_) return;
    if (!rescheduleWindow_) {
        rescheduleWindow_ = std::make_unique<RescheduleWindow>();
        connect(rescheduleWindow_.get(), &RescheduleWindow::rescheduleRequested, this,
                [this](const QDate& date, const QString& id, int weekday) {
            if (!initialized_) return;
            QString error;
            if (!ProfileManager::instance().setDateReschedule(date, id, weekday, &error)) {
                rescheduleWindow_->showError(tr("调休保存失败：%1").arg(error)); return;
            }
            rescheduleWindow_->close();
            syncDateAdjustments();
        });
        connect(rescheduleWindow_.get(), &RescheduleWindow::restoreRequested, this, [this](const QDate& date) {
            if (!initialized_) return;
            QString error;
            if (!ProfileManager::instance().restoreDate(date, &error)) {
                rescheduleWindow_->showError(tr("恢复失败：%1").arg(error)); return;
            }
            syncDateAdjustments();
        });
    }
    rescheduleWindow_->refreshProfile(ProfileManager::instance().baselineProfile());
    if (!rescheduleWindowPositioned_) {
        auto* screen = trayMenu_ ? trayMenu_->screen() : QGuiApplication::primaryScreen();
        if (screen) {
            const auto available = screen->availableGeometry().size();
            rescheduleWindow_->setMinimumSize(qMin(360, available.width()), qMin(320, available.height()));
            rescheduleWindow_->resize(qMin(460, available.width()), qMin(400, available.height()));
        }
        centerOnPanelScreen(rescheduleWindow_.get()); rescheduleWindowPositioned_ = true;
    }
    presentWindow(rescheduleWindow_.get());
}

void AppComposer::showSwapWindow()
{
    if (!initialized_) return;
    if (!swapWindow_) {
        swapWindow_ = std::make_unique<SwapClassesWindow>();
        connect(swapWindow_.get(), &SwapClassesWindow::swapRequested, this,
                [this](const QDate& firstDate, const QString& firstId, int first,
                       const QDate& secondDate, const QString& secondId, int second) {
            if (!initialized_) return;
            QString error;
            if (!ProfileManager::instance().swapDateClasses(firstDate, firstId, first, secondDate, secondId, second, &error)) {
                swapWindow_->showError(tr("换课保存失败：%1").arg(error)); return;
            }
            syncDateAdjustments();
        });
        connect(swapWindow_.get(), &SwapClassesWindow::substituteRequested, this,
                [this](const QDate& date, const QString& weekId, int classIndex, const QString& subject) {
            if (!initialized_) return;
            QString error;
            if (!ProfileManager::instance().substituteDateClass(date, weekId, classIndex, subject, &error)) {
                swapWindow_->showError(tr("代课保存失败：%1").arg(error)); return;
            }
            syncDateAdjustments();
        });
        connect(swapWindow_.get(), &SwapClassesWindow::restoreRequested, this, [this](const QDate& date) {
            if (!initialized_) return;
            QString error;
            if (!ProfileManager::instance().restoreDate(date, &error)) {
                swapWindow_->showError(tr("恢复失败：%1").arg(error)); return;
            }
            syncDateAdjustments();
        });
    }
    swapWindow_->refreshProfile(ProfileManager::instance().baselineProfile());
    if (!swapWindowPositioned_) {
        auto* screen = trayMenu_ ? trayMenu_->screen() : QGuiApplication::primaryScreen();
        if (screen) {
            const auto available = screen->availableGeometry().size();
            swapWindow_->setMinimumSize(swapWindow_->minimumSize().boundedTo(available));
            swapWindow_->resize(swapWindow_->size().boundedTo(available));
        }
        centerOnPanelScreen(swapWindow_.get()); swapWindowPositioned_ = true;
    }
    presentWindow(swapWindow_.get());
}

void AppComposer::syncDateAdjustments()
{
    const auto& baseline = std::as_const(ProfileManager::instance()).baselineProfile();
    if (profileEditorWindow_) profileEditorWindow_->session()->syncDateOverrides(baseline.dateOverrides);
    if (courseBar) courseBar->reloadProfile();
    refreshScheduleMenu();
    if (swapWindow_) swapWindow_->refreshProfile(baseline);
    if (rescheduleWindow_) rescheduleWindow_->refreshProfile(baseline);
}

void AppComposer::cleanupDateOverrides()
{
    if (!initialized_ || shutdown_) return;
    auto& manager = ProfileManager::instance();
    const auto previousCount = manager.baselineProfile().dateOverrides.size();
    const auto today = QDate::currentDate();
    QList<QDate> canceled;
    if (!manager.cleanPastDateOverrides(today, nullptr, &canceled)) return;
    if (previousCount != manager.baselineProfile().dateOverrides.size() || lastCleanupDate_ != today) syncDateAdjustments();
    lastCleanupDate_ = today;
    if (!canceled.isEmpty()) {
        QStringList dates;
        for (const auto& date : canceled) dates.append(date.toString(Qt::ISODate));
        showScheduleError(tr("来源日课程已变化，已取消调休、换课和代课：%1").arg(dates.join(QStringLiteral("、"))));
    }
}

void AppComposer::switchProfile(const QString& id)
{
    if (!initialized_ || exitAccepted_ || switchingProfile_ || pluginExitGuardPending_ || pluginExitGuardReady_ || restartPreparing_ || restartAccepted_ || id.isEmpty()) return;
    if (id.compare(QFileInfo(ProfileManager::instance().filePath()).completeBaseName(), Qt::CaseInsensitive) == 0) return;
    QScopedValueRollback<bool> switching(switchingProfile_, true);
    QScopedValueRollback<QString> selection(pendingProfileId_, id);
    // The shared exit guard resolves unsaved changes before committing selection.
    // A rejected exit never publishes the requested profile in memory or on disk.
    requestExit(TaskbarTrayMenu::RestartExitCode);
}

void AppComposer::setRestartHandler(std::function<bool(const Config&, const QString&, QString*)> prepare,
                                   std::function<void()> cancel)
{
    prepareRestart_ = std::move(prepare);
    cancelRestart_ = std::move(cancel);
}

void AppComposer::changeUiAccess(bool enabled)
{
    if (!initialized_ || exitAccepted_) return;
    if (checkingExit_ || pluginExitGuardPending_ || pluginExitGuardReady_ ||
        restartPreparing_ || restartAccepted_ || !UiAccess::supported() || !prepareRestart_) {
        if (settingsWindow_) settingsWindow_->setUiAccessSwitching(false);
        return;
    }
    QScopedValueRollback<std::optional<bool>> request(pendingUiAccess_, enabled);
    requestExit(TaskbarTrayMenu::RestartExitCode);
    if (!pluginExitGuardPending_ && !pluginExitGuardReady_ && !restartAccepted_ && settingsWindow_) settingsWindow_->setUiAccessSwitching(false);
}

void AppComposer::setUpdateHandler(std::function<bool(const UpdateInstaller&, bool, QString*)> prepare)
{
    prepareUpdate_ = std::move(prepare);
}

bool AppComposer::prepareToExit(int exitCode)
{
    if (restartPreparing_ || restartAccepted_) return false;
    const bool updating = TaskbarTrayMenu::isUpdateExitCode(exitCode);
    const auto deferUpdate = [this, exitCode](const QString& message, const char* reason) {
        update_->installationDeferred(message, reason);
        if (exitCode == TaskbarTrayMenu::UpdateOnQuitExitCode) {
            if (trayMenu_)
                ElaMessageBar::warning(ElaMessageBarType::TopRight, tr("更新暂缓"), message, 5000, trayMenu_.get());
            else if (trayIcon_)
                trayIcon_->showMessage(tr("更新暂缓"), message, QSystemTrayIcon::Warning);
        }
    };
    if ((plugins_ && (plugins_->publishing() || plugins_->uninstalling())) || (pluginCenter_ && pluginCenter_->installingPackage())) {
        if (updating) {
            deferUpdate(tr("插件正在安装或发布，请在操作完成后重试。"), "plugin_operation_in_progress");
            return false;
        }
        if (!silentManagedRestart_)
            QMessageBox::information(agentWindow_.get(), tr("正在处理插件"), tr("请完成插件安装或发布后再退出或重启。"));
        return false;
    }
    if (pluginUi_ && !pluginExitGuardReady_ && !silentManagedRestart_) {
        pluginExitGuardPending_ = true;
        const auto profileRequest = pendingProfileId_;
        const auto uiAccessRequest = pendingUiAccess_;
        const bool recoveryRequest = pendingPluginRecovery_;
        const auto restore = pendingRestore_;
        pluginUi_->prepareAll([this, exitCode, profileRequest, uiAccessRequest, recoveryRequest, restore](bool allowed) {
            auto clearRecoveryFlag = [] {
                auto candidate = ConfigManager::instance().config();
                if (!candidate.pluginConfig.recoveryNextStart) return;
                candidate.pluginConfig.recoveryNextStart = false;
                ConfigManager::instance().commit(candidate);
            };
            if (!allowed || !initialized_ || shutdown_) {
                pluginExitGuardPending_ = false;
                if (recoveryRequest && initialized_ && !shutdown_) clearRecoveryFlag();
                if (TaskbarTrayMenu::isUpdateExitCode(exitCode) && update_)
                    update_->installationDeferred(tr("已取消退出。安装包已准备好，可以重试。"), "plugin_exit_cancelled");
                if (uiAccessRequest && settingsWindow_) settingsWindow_->setUiAccessSwitching(false);
                return;
            }
            if (plugins_) plugins_->setWritesBlocked(true);
            QTimer::singleShot(0, this, [this, exitCode, profileRequest, uiAccessRequest, recoveryRequest, restore, clearRecoveryFlag] {
                if (!initialized_ || shutdown_ || exitAccepted_) return;
                // Keep other exit requests blocked until the original request is restored.
                pluginExitGuardPending_ = false;
                pluginExitGuardReady_ = true;
                QScopedValueRollback<QString> selection(pendingProfileId_, profileRequest);
                QScopedValueRollback<std::optional<bool>> request(pendingUiAccess_, uiAccessRequest);
                QScopedValueRollback<bool> recovering(pendingPluginRecovery_, recoveryRequest);
                QScopedValueRollback<std::function<QString()>> restoring(pendingRestore_, restore);
                requestExit(exitCode);
                if (recoveryRequest && !exitAccepted_ && !pluginExitGuardPending_) clearRecoveryFlag();
                if (uiAccessRequest && !restartAccepted_ && settingsWindow_) settingsWindow_->setUiAccessSwitching(false);
            });
        });
        return false;
    }
    pluginExitGuardReady_ = false;
    QScopedValueRollback<bool> preparing(restartPreparing_, true);
    bool exitAccepted = false;
    if (plugins_) plugins_->setWritesBlocked(true);
    auto resumePlugins = qScopeGuard([this, &exitAccepted, updating] {
        if (exitAccepted) return;
        if (plugins_) plugins_->setWritesBlocked(false);
        if (updating && update_)
            update_->installationDeferred(tr("已取消退出。安装包已准备好，可以重试。"), "exit_cancelled");
    });
    if (settingsWindow_ && settingsWindow_->hasUnsavedAgentInput()) {
        if (silentManagedRestart_) return false;
        showSettingsWindow();
        if (!settingsWindow_->confirmAgentExit()) return false;
    }
    if (profileEditorWindow_ && profileEditorWindow_->session()->isDirty()) {
        if (silentManagedRestart_) return false;
        showProfileEditorWindow();
        if (!profileEditorWindow_->prepareToClose()) return false;
    }
    if (updating) {
        const bool restartAfterInstall = exitCode == TaskbarTrayMenu::UpdateExitCode;
        QString error;
        if (!ProfileManager::instance().save(&error) || !ConfigManager::instance().save(&error)) {
            deferUpdate(tr("无法保存当前数据：%1").arg(error), "save_before_update");
            return false;
        }
        if (update_->managedUpdate() && !cloud_->recordUpdateHandoff(update_->installer().path, &error)) {
            deferUpdate(error, "record_managed_handoff");
            return false;
        }
        if (!prepareUpdate_ || !prepareUpdate_(update_->installer(), restartAfterInstall, &error)) {
            deferUpdate(error.isEmpty() ? tr("无法准备安装。") : error, "prepare_handoff");
            return false;
        }
        update_->transferInstaller();
        exitAccepted = true;
        return true;
    }
    const bool restarting = exitCode == TaskbarTrayMenu::RestartExitCode;
    if (pendingProfileId_.isEmpty() && !pendingUiAccess_ && (!restarting || !prepareRestart_)) { exitAccepted = true; return true; }
    QString error;
    const auto report = [this](const QString& message) {
        if (silentManagedRestart_) return;
        if (pendingUiAccess_) QMessageBox::warning(settingsWindow_.get(), tr("增强置顶切换失败"), message);
        else if (settingsWindow_) settingsWindow_->showProfileError(message);
        else showScheduleError(message);
    };
    Config candidate = ConfigManager::instance().config();
    if (!pendingProfileId_.isEmpty()) {
        Profile target;
        if (!ProfileManager::instance().readProfile(pendingProfileId_, target, &error)) {
            report(tr("切换失败，目标档案无法读取：%1").arg(error));
            return false;
        }
        candidate.profileName = pendingProfileId_;
        candidate.switchedProfile = pendingProfileId_;
    }
    if (pendingUiAccess_) {
        if (!silentManagedRestart_ && settingsWindow_ && settingsWindow_->courseBarDefaultsResetPending())
            candidate.courseBarConfig.resetPreservingPresets();
        candidate.courseBarConfig.uiAccessEnabled = *pendingUiAccess_;
    }
    if (pendingPluginRecovery_) candidate.pluginConfig.recoveryNextStart = true;
    if (restarting && prepareRestart_) {
        if (!ProfileManager::instance().save(&error)) {
            report(tr("重启失败，档案保存失败：%1").arg(error));
            return false;
        }
        // A restore may change UIAccess and must finish before the successor reads configuration.
        if (!pendingRestore_ && !prepareRestart_(candidate, dataDirectory_, &error)) {
            if (cancelRestart_) cancelRestart_();
            report(error);
            return false;
        }
    }
    if (!ConfigManager::instance().commit(candidate, &error)) {
        if (cancelRestart_) cancelRestart_();
        report(tr("切换失败，配置保存失败：%1").arg(error));
        return false;
    }
    restartAccepted_ = restarting && bool(prepareRestart_);
    exitAccepted = true;
    return true;
}

QString AppComposer::managedExitBlockReason() const
{
    if (!initialized_ || exitAccepted_ || checkingExit_ || restartPreparing_ || pluginExitGuardPending_ || pluginExitGuardReady_)
        return tr("客户端正在处理另一项操作");
    if (pluginCenter_ && pluginCenter_->installingPackage()) return tr("正在安装插件");
    if (settingsWindow_ && settingsWindow_->hasUnsavedAgentInput())
        return tr("有未保存的 AI 模型供应商配置");
    if ((profileEditorWindow_ && profileEditorWindow_->session()->isDirty()) ||
        (plugins_ && (plugins_->publishing() || plugins_->uninstalling())))
        return tr("有未保存的档案编辑或正在发布插件");
    if (pluginUi_) {
        if (pluginUi_->guarding()) return tr("插件正在处理未保存的编辑");
        for (const auto& value : pluginUi_->snapshots())
            if (value.toObject().value(QStringLiteral("dirty")).toBool())
                return tr("插件有未保存的编辑");
    }
    return {};
}

QString AppComposer::managedRestart(const QString& profileId, std::optional<bool> uiAccess, bool recovery,
                                    bool waitForPluginReply)
{
    const auto reason = managedExitBlockReason();
    if (!reason.isEmpty()) return reason;
    const QScopedValueRollback<bool> silent(silentManagedRestart_, true);
    const QScopedValueRollback<QString> target(pendingProfileId_, profileId);
    const QScopedValueRollback<std::optional<bool>> uiAccessRequest(pendingUiAccess_, uiAccess);
    const QScopedValueRollback<bool> recoveryRequest(pendingPluginRecovery_, recovery);
    const QScopedValueRollback<bool> replyRequest(deferExitForPluginReply_, waitForPluginReply);
    requestExit(TaskbarTrayMenu::RestartExitCode);
    return exitAccepted_ ? QString() : tr("客户端未能准备重启，详见设备日志");
}

void AppComposer::selectWeekSchedule(const QString& id)
{
    if (!initialized_ || !trayMenu_ || !courseBar) return;
    auto& manager = ProfileManager::instance();
    if (manager.isTemporaryActive()) {
        trayMenu_->showScheduleError(tr("当前正在使用临时档案，结束后可切换日常周课表"));
        return;
    }
    if (manager.baselineProfile().activeWeekScheduleId == id) return;
    QString error;
    if (!manager.selectWeekSchedule(id, &error)) {
        trayMenu_->showScheduleError(tr("切换失败：%1").arg(error));
        return;
    }
    if (profileEditorWindow_) profileEditorWindow_->session()->syncActiveWeekSchedule(id);
    syncDateAdjustments();
}

void AppComposer::centerOnPanelScreen(QWidget* window)
{
    // Center on the screen that holds the panel, so a tray on a secondary monitor
    // does not open the window on the primary one. The window has no handle yet,
    // which is why ElaWindow::moveToCenter() (primary screen at that point) is not used.
    QScreen* screen = trayMenu_ ? trayMenu_->screen() : nullptr;
    if (!screen && trayIcon_) {
        const QRect anchor = trayIcon_->geometry();
        if (anchor.isValid())
            screen = QGuiApplication::screenAt(anchor.center());
        else if (LinuxWindowHelper::isCursorPositionReliable())
            screen = QGuiApplication::screenAt(QCursor::pos());
    }
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect available = screen->availableGeometry();
    window->move(available.center() - window->rect().center());
}

void AppComposer::presentWindow(QWidget* window)
{
    // Idempotent: returns immediately when the panel is hidden or already closing.
    if (trayMenu_) trayMenu_->hideMenu();
    if (window->isMinimized()) window->showNormal();
    window->show();
    window->raise();
    window->activateWindow();
}
