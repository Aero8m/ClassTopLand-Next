#include "PluginCenterWindow.h"
#include "pages/PluginMarketPage.h"
#include "../Core/CloudSync/CloudSyncService.h"
#include "../Core/Plugins/PluginManager.h"
#include "../Core/Plugins/PluginPackageArchive.h"
#include "../Core/Plugins/PluginWorkspace.h"
#include "../SettingsWindow/tabs/PluginSettingsTab.h"
#include "../Ui/UiWidgets.h"
#include "../Ui/Plugins/PluginIconCard.h"
#include "pages/PluginMainPage.h"
#include "../Core/ConfigManager/ConfigManager.h"
#include "../Ui/Plugins/PluginUiHost.h"
#include <ElaNavigationBar.h>
#include <ElaMessageBar.h>
#include <ElaText.h>
#include <QCloseEvent>
#include <QDragEnterEvent>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QMimeData>
#include <QSignalBlocker>
#include <QTemporaryFile>
#include <QTimer>
#include "../Utils/UiAccess/UiAccess.h"

namespace {
QString droppedPackage(const QMimeData *mime)
{
    const auto urls = mime->urls();
    if (urls.size() != 1 || !urls.first().isLocalFile()) return {};
    const auto path = urls.first().toLocalFile();
    return Plugins::PackageArchive::hasSuffix(path) ? path : QString();
}
}

PluginCenterWindow::PluginCenterWindow(PluginManager *manager, PluginUiHost *ui, QWidget *parent,
                                       CloudSyncService *cloud)
    : ElaWindow(parent), manager_(manager), ui_(ui), cloud_(cloud)
{
    setWindowTitle(QStringLiteral("插件中心"));
    setAcceptDrops(true);
    setIsDefaultClosed(false);
    connect(this, &ElaWindow::closeButtonClicked, this, [this] { close(); });
    setWindowButtonFlag(ElaAppBarType::StayTopButtonHint, false);
    setWindowButtonFlag(ElaAppBarType::RouteBackButtonHint, false);
    setWindowButtonFlag(ElaAppBarType::RouteForwardButtonHint, false);
    setWindowButtonFlag(ElaAppBarType::ThemeChangeButtonHint, false);
    setUserInfoCardVisible(false);
    setNavigationBarDisplayMode(ElaNavigationType::Maximal);
    setIsAllowPageOpenInNewWindow(false);
    resize(AppUi::defaultWindowSize);
    setMinimumSize(AppUi::defaultWindowSize);
    auto *management = new PluginSettingsTab(manager, ui, this);
    management_ = management;
    connect(management, &PluginSettingsTab::installPackageRequested, this, [this](const QString &path) {
        const auto error = queuePackage(path);
        if (!error.isEmpty()) AppUi::error(this, error);
    });
    addPageNode(QStringLiteral("插件管理"), management_, ElaIconType::PuzzlePiece);
    navigationPages_.insert(QStringLiteral("management"), management_);
    if (cloud_)
    {
        market_ = new PluginMarketPage([this](std::shared_ptr<QTemporaryFile> file, const QString &id,
                                              const QString &version, PluginMarketPage::InstallCompletion completion) {
            const auto path = file->fileName();
            return queueInstall(path, {}, [file = std::move(file), completion = std::move(completion)]
                (const QJsonObject &result, const QString &error) { completion(result, error); },
                PackageIdentity{id, version});
        }, this);
        addPageNode(QStringLiteral("插件市场"), market_, ElaIconType::Download);
        navigationPages_.insert(QStringLiteral("market"), market_);
    }
    connect(this, &ElaWindow::navigationNodeClicked, this,
            [this](ElaNavigationType::NavigationNodeType, const QString &nodeKey) {
        for (auto it = navigationPages_.cbegin(); it != navigationPages_.cend(); ++it)
            if (it.value()->property("ElaPageKey").toString() == nodeKey)
            {
                const auto previous = currentKey_;
                QString error;
                if (!select(it.key(), &error))
                {
                    QTimer::singleShot(0, this, [this, previous] {
                        const auto key = navigationPages_.contains(previous) ? previous : QStringLiteral("management");
                        navigation(navigationPages_.value(key)->property("ElaPageKey").toString());
                    });
                    AppUi::error(this, error);
                }
                return;
            }
    });
    connect(manager_, &PluginManager::contributionsChanged, this, &PluginCenterWindow::refresh);
    auto guardState = [this](bool guarding) {
        if (auto *bar = findChild<ElaNavigationBar *>())
            bar->setEnabled(!guarding);
        management_->setEnabled(!guarding);
        if (market_) market_->setEnabled(!guarding);
        for (auto *page : plugins_)
            page->setNavigationEnabled(!guarding);
    };
    connect(ui_, &PluginUiHost::guardStateChanged, this, guardState);
    connect(&ConfigManager::instance(), &ConfigManager::courseBarChanged, this,
            &PluginCenterWindow::refresh, Qt::QueuedConnection);
    connect(ui_, &PluginUiHost::revealRequested, this, [this](const QString &plugin, const QString &instance) {
        auto *container = plugins_.value(plugin);
        if (container && container->revealView(instance))
        {
                if (currentKey_ == QStringLiteral("market")) market_->cancelRequests();
            currentKey_ = plugin;
            navigation(container->property("ElaPageKey").toString());
        }
    });
    guardState(ui_->guarding());
    refresh();
}

QString PluginCenterWindow::queuePackage(const QString &path, InstallGuard guard, InstallCompletion completion)
{
    return queueInstall(path, std::move(guard), std::move(completion), {});
}

QString PluginCenterWindow::queueInstall(const QString &path, InstallGuard guard, InstallCompletion completion,
                                         std::optional<PackageIdentity> expected)
{
    if (closing_ || installingPackage_ || ui_->guarding() || !manager_->canPublish())
        return QStringLiteral("插件中心正在处理其他操作，请稍后重试");
    if (manager_->recovery()) return QStringLiteral("请退出插件恢复模式后再安装");
    installingPackage_ = true;
    QTimer::singleShot(0, this, [this, path, guard = std::move(guard), completion = std::move(completion),
                                 expected = std::move(expected)]() mutable {
        installPackage(path, guard, std::move(completion), expected);
    });
    return {};
}

void PluginCenterWindow::installPackage(const QString &path, const InstallGuard &guard, InstallCompletion completion,
                                        const std::optional<PackageIdentity> &expected)
{
    const QPointer<PluginCenterWindow> self(this);
    const auto finish = [self, completion = std::move(completion), fromMarket = expected.has_value()]
        (const QJsonObject &result, const QString &error) {
        if (self) self->installingPackage_ = false;
        if (completion) completion(result, error);
        if (!self) return;
        if (!error.isEmpty())
        {
            AppUi::error(self, error);
            return;
        }
        if (result.value(QStringLiteral("status")).toString() == QStringLiteral("installed"))
        {
            if (fromMarket && self->currentKey_ == QStringLiteral("market") &&
                self->select(QStringLiteral("management")))
                self->navigation(self->management_->property("ElaPageKey").toString());
            ElaMessageBar::success(
                ElaMessageBarType::TopRight,
                QStringLiteral("插件已安装"),
                QStringLiteral("%1 %2 已安装，可在插件管理中查看与启用")
                    .arg(result.value(QStringLiteral("name")).toString(),
                         result.value(QStringLiteral("version")).toString()),
                5000,
                self);
        }
    };
    QString error;
    if (guard && !(error = guard({})).isEmpty()) { finish({}, error); return; }
    const auto reviewed = manager_->workspace()->prepareInstall(path, bool(guard), &error);
    if (!reviewed.package.directory) { finish({}, error); return; }
    const auto &manifest = reviewed.package.manifest;
    if (expected && (manifest.id != expected->id || manifest.version != expected->version)) {
        finish({}, QStringLiteral("插件包的 ID 或版本与市场目录不一致"));
        return;
    }
    if (guard && !(error = guard(manifest.id)).isEmpty()) { finish({}, error); return; }

    if (!expected && select(QStringLiteral("management")))
        navigation(management_->property("ElaPageKey").toString());
    const auto action = reviewed.replacing ? QStringLiteral("替换并授权") : QStringLiteral("安装并启用");
    auto *dialog = new AppUi::FormDialog(this, QStringLiteral("安装插件包"), action);
    auto *preview = new QWidget(dialog);
    auto *previewLayout = new QHBoxLayout(preview);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(14);
    auto *iconCard = new PluginIconCard(48, 30, preview);
    iconCard->setPluginIcon(manifest);
    previewLayout->addWidget(iconCard, 0, Qt::AlignTop);
    auto *summary = AppUi::text(
        QStringLiteral("%1\nID：%2\n插件包：%3\n%4")
            .arg(manifest.name, manifest.id, path,
                 reviewed.replacing ? QStringLiteral("版本：%1 → %2").arg(reviewed.currentVersion, manifest.version)
                                    : QStringLiteral("版本：%1").arg(manifest.version)),
        preview);
    summary->setIsWrapAnywhere(true);
    summary->setMinimumWidth(0);
    previewLayout->addWidget(summary, 1);
    dialog->widget(preview);
    if (reviewed.replacing) dialog->message(QStringLiteral("已授予权限\n%1").arg(Plugins::permissionDescription(reviewed.currentPermissions)));
    dialog->message(QStringLiteral("申请权限\n%1\n仅安装可信来源的插件。插件与应用同进程运行，API v3 插件可直接添加快捷按钮、创建全屏、透明、置顶及接收输入的窗口。")
                    .arg(Plugins::permissionDescription(manifest.permissions)));
    if (UiAccess::enabled()) dialog->message(QStringLiteral("当前增强置顶模式保留管理员权限，插件共享宿主进程权限。"));
    if (!AppUi::run(dialog) || !self) {
        finish({{QStringLiteral("status"), QStringLiteral("cancelled")}}, {});
        return;
    }
    if (guard && !(error = guard(manifest.id)).isEmpty()) { finish({}, error); return; }

    const auto id = manifest.id, name = manifest.name, version = manifest.version;
    const auto completed = [finish, id, name, version](const QString &failure) {
        if (failure == QStringLiteral("已取消重载")) { finish({{QStringLiteral("status"), QStringLiteral("cancelled")}}, {}); return; }
        if (!failure.isEmpty()) { finish({}, failure); return; }
        const auto enabled = ConfigManager::instance().config().pluginConfig.plugins.value(id).enabled;
        finish({{QStringLiteral("status"), QStringLiteral("installed")}, {QStringLiteral("id"), id},
                {QStringLiteral("name"), name}, {QStringLiteral("version"), version}, {QStringLiteral("enabled"), enabled}}, {});
    };
    if (!manager_->workspace()->install(reviewed, bool(guard), completed, &error)) finish({}, error);
}

void PluginCenterWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->possibleActions().testFlag(Qt::CopyAction) && !droppedPackage(event->mimeData()).isEmpty()) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else ElaWindow::dragEnterEvent(event);
}

void PluginCenterWindow::dropEvent(QDropEvent *event)
{
    const auto path = droppedPackage(event->mimeData());
    if (path.isEmpty() || !event->possibleActions().testFlag(Qt::CopyAction)) { ElaWindow::dropEvent(event); return; }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    const auto error = queuePackage(path);
    if (!error.isEmpty()) AppUi::error(this, error);
}
PluginMainPage *PluginCenterWindow::ensurePlugin(const QString &plugin)
{
    if (auto *page = plugins_.value(plugin))
        return page;
    const auto record = manager_->record(plugin);
    if (!record || record->state != QStringLiteral("运行中"))
        return nullptr;
    auto *page = new PluginMainPage(manager_, ui_, plugin, this);
    page->setNavigationEnabled(!ui_->guarding());
    addPageNode(record->manifest.name, page, record->manifest.sidebarIcon);
    plugins_.insert(plugin, page);
    navigationPages_.insert(plugin, page);
    pageSidebarIcons_.insert(plugin, record->manifest.sidebarIcon);
    connect(page, &PluginMainPage::contentChanged, this, &PluginCenterWindow::refresh, Qt::QueuedConnection);
    return page;
}

void PluginCenterWindow::refresh()
{
    const QSignalBlocker blocker(this);
    for (const auto &record : manager_->records())
        if (record->state == QStringLiteral("运行中") && !record->pages.isEmpty())
            ensurePlugin(record->manifest.id);
    const auto keys = plugins_.keys();
    for (const auto &key : keys)
    {
        auto *page = plugins_.value(key);
        if (!page->sync())
        {
            if (currentKey_ == key)
            {
                currentKey_ = QStringLiteral("management");
                navigation(management_->property("ElaPageKey").toString());
            }
            plugins_.remove(key);
            navigationPages_.remove(key);
            pageSidebarIcons_.remove(key);
            removeNavigationNode(page->property("ElaPageKey").toString());
            // ElaWindow removes the route but leaves widget ownership to us.
            page->deleteLater();
        }
        else
        {
            const auto record = manager_->record(key);
            if (record && pageSidebarIcons_.value(key) != record->manifest.sidebarIcon)
            {
                plugins_.remove(key);
                navigationPages_.remove(key);
                pageSidebarIcons_.remove(key);
                removeNavigationNode(page->property("ElaPageKey").toString());
                page->deleteLater();
                ensurePlugin(key);
            }
            else if (record)
            {
                setNavigationNodeTitle(page->property("ElaPageKey").toString(), record->manifest.name);
            }
        }
    }
    if (!closing_ && !ui_->guarding() && currentKey_ != QStringLiteral("management"))
    {
        QString error;
        if (!select(currentKey_, &error))
        {
            currentKey_ = QStringLiteral("management");
            AppUi::error(this, error);
        }
    }
    navigation(navigationPages_.value(currentKey_)->property("ElaPageKey").toString());
}

bool PluginCenterWindow::select(const QString &key, QString *error)
{
    if (closing_ || ui_->guarding())
    {
        if (error) *error = QStringLiteral("正在处理未保存内容，请稍后重试");
        return false;
    }
    if (key != QStringLiteral("management") && key != QStringLiteral("market"))
    {
        auto *page = plugins_.value(key);
        if (!page || !page->selectPage({}, error))
            return false;
    }
    if (currentKey_ != key)
    {
        if (currentKey_ == QStringLiteral("market")) market_->cancelRequests();
        if (key == QStringLiteral("market"))
            market_->openMarket(cloud_->snapshot().origin);
        currentKey_ = key;
    }
    return true;
}

bool PluginCenterWindow::navigate(const QString &plugin, const QString &page,
                                  const QString &componentInstance, QString *error)
{
    if (error) error->clear();
    auto fail = [error](const QString &message) {
        if (error) *error = message;
        return false;
    };
    if (closing_ || ui_->guarding())
        return fail(QStringLiteral("正在处理未保存内容，请稍后重试"));
    QString owner = plugin;
    if (!componentInstance.isEmpty())
    {
        owner.clear();
        for (const auto &component : ConfigManager::instance().config().courseBarConfig.components)
            if (component.instanceId == componentInstance)
            {
                const auto parts = component.typeId.split('/');
                if (parts.size() == 2)
                    owner = parts[0];
                break;
            }
        if (owner.isEmpty())
            return fail(QStringLiteral("组件实例不存在"));
    }
    const auto record = manager_->record(owner);
    if (!record || record->state != QStringLiteral("运行中"))
        return fail(QStringLiteral("插件未运行"));
    const auto target = page.isEmpty() ? record->manifest.contributions.value(QStringLiteral("mainPage")).toString() : page;
    if (componentInstance.isEmpty() && (target.isEmpty() || !record->pages.contains(target)))
        return fail(QStringLiteral("插件页面不存在"));
    const bool existed = plugins_.contains(owner);
    auto *container = ensurePlugin(owner);
    const bool selected = componentInstance.isEmpty() ? container->selectPage(target, error)
                                                     : container->selectComponent(componentInstance, error);
    if (!selected)
    {
        if (!existed && record->pages.isEmpty())
            refresh();
        return false;
    }
    if (currentKey_ == QStringLiteral("market")) market_->cancelRequests();
    currentKey_ = owner;
    navigation(container->property("ElaPageKey").toString());
    return true;
}

void PluginCenterWindow::closeEvent(QCloseEvent *event)
{
    if (approved_)
    {
        approved_ = false;
        closing_ = false;
        ElaWindow::closeEvent(event);
        return;
    }
    event->ignore();
    if (closing_ || installingPackage_ || manager_->uninstalling())
        return;
    closing_ = true;
    const QPointer<PluginCenterWindow> self(this);
    ui_->preparePages([self](bool allowed) {
        if (!self)
            return;
        if (!allowed)
        {
            self->closing_ = false;
            return;
        }
        self->ui_->closePages();
        if (self->market_) self->market_->cancelRequests();
        self->currentKey_ = QStringLiteral("management");
        self->refresh();
        // The guard can finish inside the original close event.
        QTimer::singleShot(0, self, [self] {
            self->approved_ = true;
            self->close();
        });
    });
}
