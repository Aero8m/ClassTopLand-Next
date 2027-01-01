#include "SettingsWindow.h"
#include "tabs/AgentSettingsTab.h"
#include "../Core/ConfigManager/ConfigManager.h"
#include "../Ui/UiWidgets.h"
#include <QCloseEvent>
#include <QDebug>
#include <QDialog>
#include <QTimer>
#include "AboutDialog.h"
#include "tabs/AppearanceSettingsTab.h"
#include "tabs/CloudSettingsTab.h"
#include "tabs/CourseBarSettingsTab.h"
#include "tabs/DesktopCountdownSettingsTab.h"
#include "tabs/HomeSettingsTab.h"
#include "tabs/ReminderSettingsTab.h"
#include "tabs/AutomationSettingsTab.h"
#include "tabs/ProfileSettingsTab.h"
#include "tabs/ScheduledProfilesSettingsTab.h"
#include "tabs/DataMigrationSettingsTab.h"
#include "tabs/DebugSettingsTab.h"
#include "tabs/UpdateSettingsTab.h"
#include "tabs/WindowInterceptionSettingsTab.h"
#include "tabs/PasswordProtectionSettingsTab.h"
#ifdef Q_OS_LINUX
#include "tabs/LinuxSettingsTab.h"
#endif

#include <QScreen>
#include <QShowEvent>
#include <algorithm>
#include <utility>

SettingsWindow::SettingsWindow(WindowInterceptionService* interception, CourseBarComponentRegistry* registry,
                               CloudSyncService* cloud, std::function<AgentService*()> agent, UpdateService* update,
                               AutomationService* automation, AudioService* audio,
                               LocalScheduledProfiles* localScheduled,
                               CloudScheduledProfiles* cloudScheduled,
                               ScheduledProfileCoordinator* scheduledCoordinator)
    : audio_(audio), pages_(std::make_unique<AppUi::LazyPages>(this)), registry_(registry), cloud_(cloud),
      localScheduled_(localScheduled), cloudScheduled_(cloudScheduled),
      scheduledCoordinator_(scheduledCoordinator),
      agent_(std::move(agent)), update_(update), interception_(interception)
{
    AppUi::configureMainWindow(this, tr("设置"));
    recentPages_ = ConfigManager::instance().config().recentSettingsPages;
    recentPagesFlushTimer_ = new QTimer(this);
    recentPagesFlushTimer_->setSingleShot(true);
    recentPagesFlushTimer_->setInterval(2500);
    connect(recentPagesFlushTimer_, &QTimer::timeout, this, &SettingsWindow::flushRecentPages);
    connect(this, &ElaWindow::closeButtonClicked, this, [this] { close(); });
    initUI(automation);
}

SettingsWindow::~SettingsWindow() = default;

void SettingsWindow::initUI(AutomationService* automation)
{
    pages_->add(QStringLiteral("home"), tr("主页"), ElaIconType::House, [this](QWidget* host) {
        HomeSettingsTab::Dependencies deps;
        deps.interception = interception_;
        deps.cloud = cloud_;
        deps.update = update_;
        deps.scheduledCoordinator = scheduledCoordinator_;
        deps.hasScheduledProfiles = localScheduled_ != nullptr;
        deps.hasAgent = static_cast<bool>(agent_);
        homeTab_ = new HomeSettingsTab(deps, host);
        homeTab_->setRecentPages(recentPages_);
        connect(homeTab_, &HomeSettingsTab::navigateRequested, this, [this](const QString& pageId) {
            if (pages_->showPage(pageId)) recordPageVisit(pageId);
        });
        connect(homeTab_, &HomeSettingsTab::profileEditorRequested, this, &SettingsWindow::profileEditorRequested);
        connect(homeTab_, &HomeSettingsTab::onboardingRequested, this, &SettingsWindow::onboardingRequested);
        return homeTab_;
    });

    QString scheduleGroupKey;
    if (localScheduled_)
        addExpanderNode(tr("课表与档案"), scheduleGroupKey, ElaIconType::CalendarDays);
    pages_->add(QStringLiteral("profiles"), tr("档案管理"), ElaIconType::FileLines, [this](QWidget* host) {
        profileTab_ = new ProfileSettingsTab(host);
        connect(profileTab_, &ProfileSettingsTab::profileEditorRequested, this, &SettingsWindow::profileEditorRequested);
        connect(profileTab_, &ProfileSettingsTab::profileSwitchRequested, this, &SettingsWindow::profileSwitchRequested);
        connect(profileTab_, &ProfileSettingsTab::scheduleProfileRequested, this, [this](const QString& id) {
            if (pages_->showPage(QStringLiteral("scheduledProfiles"))) {
                recordPageVisit(QStringLiteral("scheduledProfiles"));
                if (scheduledProfilesTab_) scheduledProfilesTab_->openCreateForProfile(id);
            }
        });
        if (!pendingProfileError_.isEmpty())
            profileTab_->showError(std::exchange(pendingProfileError_, {}));
        return profileTab_;
    }, scheduleGroupKey);
    if (localScheduled_) {
        pages_->add(QStringLiteral("scheduledProfiles"), tr("定时档案"), ElaIconType::CalendarClock, [this](QWidget* host) {
            scheduledProfilesTab_ = new ScheduledProfilesSettingsTab(
                localScheduled_, cloudScheduled_, scheduledCoordinator_, host);
            return scheduledProfilesTab_;
        }, scheduleGroupKey);
    }

    QString displayGroupKey;
    addExpanderNode(tr("外观与显示"), displayGroupKey, ElaIconType::Desktop);
    pages_->add(QStringLiteral("appearance"), tr("外观"), ElaIconType::Palette, [this](QWidget* host) {
        return appearanceTab_ = new AppearanceSettingsTab(host);
    }, displayGroupKey);
    pages_->add(QStringLiteral("courseBar"), tr("课程条"), ElaIconType::List, [this](QWidget* host) {
        courseBarTab_ = new CourseBarSettingsTab(host, registry_);
        connect(courseBarTab_, &CourseBarSettingsTab::configChanged, this, &SettingsWindow::courseBarConfigChanged);
        connect(courseBarTab_, &CourseBarSettingsTab::uiAccessChangeRequested, this, &SettingsWindow::uiAccessChangeRequested);
        return courseBarTab_;
    }, displayGroupKey);
    pages_->add(QStringLiteral("countdown"), tr("桌面倒计时"), ElaIconType::Clock, [this](QWidget* host) {
        desktopCountdownTab_ = new DesktopCountdownSettingsTab(host);
        connect(desktopCountdownTab_, &DesktopCountdownSettingsTab::configChanged,
                this, &SettingsWindow::desktopCountdownConfigChanged);
        return desktopCountdownTab_;
    }, displayGroupKey);

    QString reminderGroupKey;
    addExpanderNode(tr("提醒与自动化"), reminderGroupKey, ElaIconType::AlarmClock);
    pages_->add(QStringLiteral("reminders"), tr("提醒"), ElaIconType::Bell, [this](QWidget* host) {
        reminderTab_ = new ReminderSettingsTab(host, audio_);
        connect(reminderTab_, &ReminderSettingsTab::previewRequested, this, &SettingsWindow::reminderPreviewRequested);
        return reminderTab_;
    }, reminderGroupKey);
    pages_->add(QStringLiteral("automation"), tr("自动化"), ElaIconType::Bolt, [this, automation](QWidget* host) {
        automationTab_ = new AutomationSettingsTab(automation, host);
        return automationTab_;
    }, reminderGroupKey);

    QString securityGroupKey;
    if (interception_) {
        addExpanderNode(tr("安全与管控"), securityGroupKey, ElaIconType::ShieldCheck);
        pages_->add(QStringLiteral("interception"), tr("窗口拦截"), ElaIconType::Shield, [this](QWidget* host) {
            return interceptionTab_ = new WindowInterceptionSettingsTab(interception_, host);
        }, securityGroupKey);
    }
    pages_->add(QStringLiteral("passwordProtection"), tr("密码保护"), ElaIconType::Lock, [](QWidget* host) {
        return new PasswordProtectionSettingsTab(host);
    }, securityGroupKey);

    if (cloud_) {
        pages_->add(QStringLiteral("cloud"), tr("集控"), ElaIconType::Cloud, [this](QWidget* host) {
            cloudTab_ = new CloudSettingsTab(cloud_, host);
            connect(cloudTab_, &CloudSettingsTab::profileSwitchRequested, this, &SettingsWindow::profileSwitchRequested);
            return cloudTab_;
        });
    }
    if (agent_) {
        pages_->add(QStringLiteral("agent"), tr("AI Agent"), ElaIconType::Robot, [this](QWidget* host) {
            return agentTab_ = new AgentSettingsTab(agent_(), host);
        });
    }
    pages_->add(QStringLiteral("migration"), tr("数据迁移"), ElaIconType::ArrowRightArrowLeft, [this](QWidget* host) {
        migrationTab_ = new DataMigrationSettingsTab(host);
        connect(migrationTab_, &DataMigrationSettingsTab::profilesChanged, this, &SettingsWindow::refreshProfiles);
        connect(migrationTab_, &DataMigrationSettingsTab::openProfiles, this, [this] {
            if (pages_->showPage(QStringLiteral("profiles")))
                recordPageVisit(QStringLiteral("profiles"));
        });
        connect(migrationTab_, &DataMigrationSettingsTab::profileSwitchRequested, this, &SettingsWindow::profileSwitchRequested);
        connect(migrationTab_, &DataMigrationSettingsTab::restoreRequested, this, &SettingsWindow::restoreRequested);
        return migrationTab_;
    });
    if (update_) {
        pages_->add(QStringLiteral("update"), tr("更新"), ElaIconType::ArrowRotateRight, [this](QWidget* host) {
            return new UpdateSettingsTab(update_, host);
        });
    }
#ifdef Q_OS_LINUX
    pages_->add(QStringLiteral("linux"), tr("Linux 集成"), ElaIconType::Terminal, [this](QWidget* host) {
        return linuxTab_ = new LinuxSettingsTab(host);
    });
#endif
    pages_->add(QStringLiteral("debug"), tr("调试"), ElaIconType::Bug, [](QWidget* host) {
        return new DebugSettingsTab(host);
    });

    // Keep the initial sidebar compact enough to show every group and top-level item at default size.

    addFooterNode(tr("新手引导"), onboardingNodeKey_, 0, ElaIconType::Compass);
    addFooterNode(QStringLiteral("关于"), aboutNodeKey_, 0, ElaIconType::CircleInfo);
    connect(this, &ElaWindow::navigationNodeClicked, this,
            [this](ElaNavigationType::NavigationNodeType nodeType, const QString& nodeKey) {
        if (nodeKey == aboutNodeKey_) { showAboutDialog(); return; }
        if (nodeKey == onboardingNodeKey_) { emit onboardingRequested(); return; }
        if (nodeType != ElaNavigationType::PageNode) return;
        // Wait for ElaWindow to finish switching the active page key before reading it.
        QTimer::singleShot(0, this, [this] {
            recordPageVisit(pages_->currentPage());
        });
    });
}

void SettingsWindow::recordPageVisit(const QString& pageId)
{
    constexpr int maxRecentPages = 6;
    const QString cleaned = pageId.trimmed();
    if (cleaned.isEmpty() || cleaned == QStringLiteral("home")) return;
    if (!recentPages_.isEmpty() && recentPages_.first() == cleaned) return;
    recentPages_.removeAll(cleaned);
    recentPages_.prepend(cleaned);
    while (recentPages_.size() > maxRecentPages)
        recentPages_.removeLast();
    recentPagesDirty_ = true;
    if (homeTab_) homeTab_->setRecentPages(recentPages_);
    if (recentPagesFlushTimer_) recentPagesFlushTimer_->start();
}

void SettingsWindow::flushRecentPages()
{
    if (recentPagesFlushTimer_) recentPagesFlushTimer_->stop();
    if (!recentPagesDirty_) return;
    auto& manager = ConfigManager::instance();
    if (manager.filePath().isEmpty()) return;
    if (manager.config().recentSettingsPages == recentPages_) {
        recentPagesDirty_ = false;
        return;
    }
    Config candidate = manager.config();
    candidate.recentSettingsPages = recentPages_;
    QString error;
    if (!manager.commit(candidate, &error)) {
        qWarning() << "Failed to persist recent settings pages:" << error;
        return;
    }
    recentPagesDirty_ = false;
}

void SettingsWindow::openAgentPage(const QString &draftSession)
{
    if (!pages_->showPage(QStringLiteral("agent"))) return;
    recordPageVisit(QStringLiteral("agent"));
    if (!draftSession.isEmpty()) agentTab_->openDraft(draftSession);
    else agentTab_->openProviders();
}

void SettingsWindow::showAboutDialog()
{
    if (!aboutDialog_) aboutDialog_ = new AboutDialog(this);
    if (!aboutDialog_->isVisible()) {
        // Center on the settings window, keeping the dialog inside its screen.
        const QRect available = screen()->availableGeometry();
        QPoint position = frameGeometry().center() - aboutDialog_->rect().center();
        position.setX(qBound(available.left(), position.x(),
                            qMax(available.left(), available.right() - aboutDialog_->width() + 1)));
        position.setY(qBound(available.top(), position.y(),
                            qMax(available.top(), available.bottom() - aboutDialog_->height() + 1)));
        aboutDialog_->move(position);
    }
    aboutDialog_->show();
    aboutDialog_->raise();
    aboutDialog_->activateWindow();
}

void SettingsWindow::refreshProfiles()
{
    if (homeTab_) homeTab_->refresh();
    if (profileTab_ && profileTab_->isVisible()) profileTab_->scheduleRefresh();
    if (scheduledProfilesTab_ && scheduledProfilesTab_->isVisible()) scheduledProfilesTab_->scheduleRefresh();
}

void SettingsWindow::showProfileError(const QString& message)
{
    if (profileTab_) profileTab_->showError(message);
    else pendingProfileError_ = message;
}

void SettingsWindow::setUiAccessSwitching(bool switching)
{
    if (courseBarTab_) courseBarTab_->setUiAccessSwitching(switching);
}

bool SettingsWindow::courseBarDefaultsResetPending() const
{
    return courseBarTab_ && courseBarTab_->defaultsResetPending();
}

void SettingsWindow::refreshCloudConfig()
{
    // The cloud may replace these sections while a page is open; reload from the
    // committed config so a later edit cannot write back stale values.
    if (homeTab_) homeTab_->refresh();
    if (appearanceTab_) appearanceTab_->reloadFromConfig();
    if (desktopCountdownTab_) desktopCountdownTab_->reloadFromConfig();
}

QString SettingsWindow::currentPage() const
{
    return pages_->currentPage();
}

void SettingsWindow::restorePage(const QString& id)
{
    if (!id.isEmpty()) pages_->showPage(id);
}

bool SettingsWindow::hasUnsavedInput() const
{
    return (courseBarTab_ && courseBarTab_->hasUnsavedInput()) ||
           hasUnsavedReminderInput() ||
           (automationTab_ && automationTab_->hasUnsavedInput()) ||
           (desktopCountdownTab_ && desktopCountdownTab_->hasUnsavedInput()) ||
           (cloudTab_ && cloudTab_->hasUnsavedInput()) ||
           (interceptionTab_ && interceptionTab_->hasUnsavedInput()) ||
           hasUnsavedAgentInput();
}

bool SettingsWindow::hasUnsavedReminderInput() const
{
    return reminderTab_ && reminderTab_->hasUnsavedInput();
}

bool SettingsWindow::hasUnsavedAgentInput() const
{
    return agentTab_ && agentTab_->hasUnsavedInput();
}

bool SettingsWindow::confirmAgentExit()
{
    return !agentTab_ || agentTab_->canLeaveProvider();
}

bool SettingsWindow::hasPendingOperations() const
{
    if ((migrationTab_ && migrationTab_->busy()) || (profileTab_ && profileTab_->busy()) ||
        (courseBarTab_ && courseBarTab_->hasPendingOperations()) ||
        (cloudTab_ && cloudTab_->hasPendingOperations()) ||
        (agentTab_ && agentTab_->hasPendingOperations())
#ifdef Q_OS_LINUX
        || (linuxTab_ && linuxTab_->hasPendingOperations())
#endif
        )
        return true;
    const auto dialogs = findChildren<QDialog*>();
    return std::any_of(dialogs.cbegin(), dialogs.cend(), [](const QDialog* dialog) {
        return !dialog->isHidden();
    });
}

void SettingsWindow::closeEvent(QCloseEvent* event)
{
    ElaWindow::closeEvent(event);
    if (event->isAccepted()) {
        flushRecentPages();
        emit closed();
    }
}

void SettingsWindow::showEvent(QShowEvent* event)
{
    ElaWindow::showEvent(event);
    AppUi::syncWindowBackdropOnShow(this);
    if (!event->spontaneous()) AppUi::settleLayout(this);
}
