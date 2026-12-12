#include "PluginSettingsTab.h"
#include "../../Core/Plugins/PluginManager.h"
#include "../../Core/Plugins/PluginPackageArchive.h"
#include "../../Core/Plugins/PluginWorkspace.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Ui/Plugins/PluginUiHost.h"
#include "../../Ui/Plugins/PluginWindowManager.h"
#include "../../Ui/Plugins/PluginHistoryDialog.h"
#include "../../Ui/Plugins/PluginIconCard.h"
#include "../../Ui/UiWidgets.h"
#include "../../Utils/UiAccess/UiAccess.h"
#include <ElaCheckBox.h>
#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaToggleSwitch.h>
#include <ElaText.h>
#include <ElaMenu.h>
#include <ElaScrollArea.h>
#include <ElaMessageBar.h>
#include <QFileDialog>
#include <QFontMetrics>
#include <QStandardPaths>
#include <QRegularExpression>
#include <QJsonDocument>
#include <QPointer>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QStackedWidget>
#include <ElaPlainTextEdit.h>
#include <QDesktopServices>
#include <QUrl>
#include <QTimer>
#include <QScrollBar>
#include <QTextDocument>
#include <QtMath>

namespace {
bool hasSettings(const std::shared_ptr<PluginManager::Record> &record) {
    for(const auto &page:record->pages) if(page.value(QStringLiteral("purpose"))==QStringLiteral("settings")) return true;
    return false;
}
}
PluginSettingsTab::PluginSettingsTab(PluginManager *manager, PluginUiHost *ui, QWidget *parent)
    : ElaScrollPage(parent), manager_(manager), ui_(ui)
{
    auto *layout = AppUi::page(this, QStringLiteral("插件"));
    auto *toolsBody = AppUi::card(layout);
    auto *cloudHint = AppUi::text(QStringLiteral("集控下发的启用偏好在下次启动生效，运行状态以当前会话为准。"), toolsBody->parentWidget(), 12);
    cloudHint->setWordWrap(true);
    auto *tools = new QHBoxLayout;
    search_ = new ElaLineEdit(toolsBody->parentWidget());
    search_->setPlaceholderText(QStringLiteral("搜索插件名称或 ID"));
    tools->addWidget(search_, 1);
    auto *install = AppUi::button(QStringLiteral("安装插件包"), toolsBody->parentWidget());
    install->setToolTip(QStringLiteral("选择 .ctxpkg 文件，也可拖入插件中心"));
    tools->addWidget(install);
    connect(install, &ElaPushButton::clicked, this, [this] {
        const auto path = QFileDialog::getOpenFileName(window(), QStringLiteral("安装插件包"), {},
                                                       QStringLiteral("ClassTopLand 插件包 (*.ctxpkg)"));
        if (!path.isEmpty()) emit installPackageRequested(path);
    });
    auto *more = AppUi::button(QStringLiteral("更多"), toolsBody->parentWidget());
    tools->addWidget(more);
    toolsBody->addLayout(tools);
    toolsBody->addWidget(cloudHint);
    auto *menu = new ElaMenu(this);
    menu->addAction(QStringLiteral("重新扫描"), manager_, &PluginManager::scan);
    menu->addAction(QStringLiteral("打开插件目录"), this,
                    [this] { QDesktopServices::openUrl(QUrl::fromLocalFile(manager_->pluginsDirectory())); });
    menu->addAction(QStringLiteral("重启并跳过第三方插件"), this,
                    [this]
                    {
                        if (!AppUi::confirm(this, QStringLiteral("恢复模式"),
                                            QStringLiteral("重启后跳过所有第三方插件，保留原启用偏好。")))
                            return;
                        QString error;
                        if (!manager_->requestRecovery(&error))
                            AppUi::error(this, error);
                    });
    connect(more, &ElaPushButton::clicked, this,
            [more, menu] { menu->popup(more->mapToGlobal(QPoint(0, more->height()))); });
    stack_ = new QStackedWidget(this);
    list_ = new QWidget(stack_);
    rows_ = new QVBoxLayout(list_);
    rows_->setContentsMargins(0, 0, 0, 0);
    rows_->setSpacing(12);
    stack_->addWidget(list_);
    layout->addWidget(stack_);
    layout->addStretch();
    if (manager_->recovery())
    {
        auto *label =
            AppUi::text(QStringLiteral("恢复模式：本次启动未自动运行第三方插件，可在此手动启用。"), toolsBody->parentWidget(), 12);
        label->setWordWrap(true);
        toolsBody->addWidget(label);
    }
    connect(search_, &ElaLineEdit::textChanged, this, &PluginSettingsTab::refresh);
    connect(manager_, &PluginManager::changed, this,
            [this]
            {
                if (refreshPending_)
                    return;
                refreshPending_ = true;
                QTimer::singleShot(0, this,
                                   [this]
                                   {
                                       refreshPending_ = false;
                                       refresh();
                                       if (details_)
                                       {
                                           if (manager_->record(detailKey_))
                                               showDetails(detailKey_);
                                           else
                                               showList();
                                       }
                                   });
            });
    refresh();
    connect(&ConfigManager::instance(), &ConfigManager::committed, this, [this] { refresh(); });
}
void PluginSettingsTab::refresh()
{
    while (auto *item = rows_->takeAt(0))
    {
        if (auto *widget = item->widget())
            widget->deleteLater();
        delete item;
    }
    const auto query = search_->text().trimmed();
    int count = 0;
    for (const auto &record : manager_->records())
    {
        if (!query.isEmpty() && !record->manifest.name.contains(query, Qt::CaseInsensitive) &&
            !record->manifest.id.contains(query, Qt::CaseInsensitive))
            continue;
        ++count;
        auto *body = AppUi::card(rows_);
        auto *card = body->parentWidget();
        auto *cardRow = new QHBoxLayout;
        cardRow->setContentsMargins(0, 0, 0, 0);
        cardRow->setSpacing(14);
        auto *icon = new PluginIconCard(44, 28, card);
        icon->setPluginIcon(record->manifest);
        cardRow->addWidget(icon, 0, Qt::AlignTop);
        auto *content = new QVBoxLayout;
        content->setContentsMargins(0, 0, 0, 0);
        content->setSpacing(8);
        auto *row = new QHBoxLayout;
        auto *name = AppUi::text(record->manifest.name, card, 16);
        name->setMinimumWidth(0);
        name->setWordWrap(true);
        row->addWidget(name, 1);
        auto *toggle = new ElaToggleSwitch(card);
        toggle->setAccessibleName(QStringLiteral("启用插件：") + record->manifest.name);
        const auto preference =
            ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id);
        toggle->setIsToggled(preference.enabled);
        toggle->setEnabled(record->manifest.valid() && !manager_->publishing() && !manager_->uninstalling() &&
                           record->state != QStringLiteral("启动中") && record->state != QStringLiteral("停止中"));
        row->addWidget(toggle);
        content->addLayout(row);
        auto *actions = new QHBoxLayout;
        actions->addStretch();
        auto *settings = AppUi::button(QStringLiteral("设置"), card);
        settings->setEnabled(record->state == QStringLiteral("运行中") && hasSettings(record));
        settings->setToolTip(
            !hasSettings(record) ? QStringLiteral("无可配置项；已停用插件需先启用") : QString());
        actions->addWidget(settings);
        auto *details = AppUi::button(QStringLiteral("详情"), card);
        details->setProperty("pluginKey", record->key);
        actions->addWidget(details);
        auto *uninstall = AppUi::button(QStringLiteral("卸载"), card);
        uninstall->setEnabled(!manager_->publishing() && !manager_->uninstalling() &&
                              record->state != QStringLiteral("启动中") && record->state != QStringLiteral("停止中"));
        actions->addWidget(uninstall);
        auto *summary = AppUi::text(
            record->state + (record->updatePending ? QStringLiteral(" · 待热重载") : QString()) +
                QStringLiteral(" · ") + record->manifest.description.left(100),
            card, 12);
        summary->setWordWrap(true);
        summary->setMinimumWidth(0);
        content->addWidget(summary);
        content->addLayout(actions);
        cardRow->addLayout(content, 1);
        body->addLayout(cardRow);
        connect(toggle, &ElaToggleSwitch::toggled, this,
                [this, key = record->key](bool enabled) { this->toggle(key, enabled); });
        connect(settings, &ElaPushButton::clicked, this,
                [this, id = record->manifest.id] { ui_->openSettings(id, window()); });
        connect(details, &ElaPushButton::clicked, this, [this, key = record->key] { showDetails(key); });
        connect(uninstall, &ElaPushButton::clicked, this, [this, key = record->key] { uninstallPlugin(key); });
    }
    if (!count)
    {
        auto *emptyBody = AppUi::card(rows_);
        auto *empty = AppUi::text(
            query.isEmpty()
                ? QStringLiteral(
                      "尚未发现插件。可拖入 .ctxpkg 文件，或点击“安装插件包”。")
                : QStringLiteral("没有匹配的插件"),
            emptyBody->parentWidget());
        empty->setWordWrap(true);
        emptyBody->addWidget(empty);
    }
    rows_->addStretch();
}
void PluginSettingsTab::toggle(const QString &id, bool enabled)
{
    auto record = manager_->record(id);
    if (!record)
        return;
    if (enabled)
    {
        auto *dialog = new AppUi::FormDialog(window(), QStringLiteral("启用插件并授权"), QStringLiteral("启用并授权"));
        auto *header = new QWidget(dialog);
        auto *headerLayout = new QHBoxLayout(header);
        headerLayout->setContentsMargins(0, 0, 0, 0);
        headerLayout->setSpacing(14);
        auto *iconCard = new PluginIconCard(44, 28, header);
        iconCard->setPluginIcon(record->manifest);
        headerLayout->addWidget(iconCard, 0, Qt::AlignTop);
        auto *pluginTitle = AppUi::text(
            QStringLiteral("%1\nID：%2").arg(record->manifest.name, record->manifest.id), header);
        pluginTitle->setMinimumWidth(0);
        pluginTitle->setIsWrapAnywhere(true);
        headerLayout->addWidget(pluginTitle, 1);
        dialog->widget(header);

        dialog->message(QStringLiteral("申请权限\n%1")
                            .arg(Plugins::permissionDescription(record->manifest.permissions)));
        QString securityNote = QStringLiteral("仅启用可信来源的插件；工作线程不提供进程级沙箱。");
        if (UiAccess::enabled())
            securityNote.prepend(QStringLiteral("当前 UIAccess 模式保留管理员权限，插件共享宿主进程权限。\n"));
        dialog->message(securityNote);
        if (!AppUi::run(dialog))
        {
            refresh();
            return;
        }
    }
    QString error;
    if (!manager_->setEnabled(id, enabled, &error) && !error.isEmpty())
        AppUi::error(this, error);
    refresh();
}

void PluginSettingsTab::exportPackage(const QString &id)
{
    QString error;
    const auto source = manager_->workspace()->source(id, &error);
    if (source.isEmpty()) { AppUi::error(window(), error); return; }
    const auto manifest = Plugins::Manifest::read(source);
    if (!manifest.valid()) { AppUi::error(window(), manifest.failure); return; }
    auto version = manifest.version;
    version.replace(QRegularExpression(QStringLiteral("[^a-zA-Z0-9._+-]")), QStringLiteral("_"));
    QFileDialog picker(window(), QStringLiteral("打包插件"));
    picker.setAcceptMode(QFileDialog::AcceptSave);
    picker.setFileMode(QFileDialog::AnyFile);
    picker.setOption(QFileDialog::DontConfirmOverwrite);
    picker.setNameFilter(QStringLiteral("ClassTopLand 插件包 (*.ctxpkg)"));
    picker.setDefaultSuffix(QStringLiteral("ctxpkg"));
    picker.setDirectory(QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation));
    picker.selectFile(QStringLiteral("%1-%2.ctxpkg").arg(id, version.left(96)));
    if (picker.exec() != QDialog::Accepted) return;
    auto path = picker.selectedFiles().value(0);
    if (path.isEmpty()) return;
    if (!Plugins::PackageArchive::hasSuffix(path)) path += QStringLiteral(".ctxpkg");
    const bool replace = QFileInfo::exists(path);
    if (replace && !AppUi::confirm(window(), QStringLiteral("覆盖插件包"), path)) return;
    if (!manager_->workspace()->exportArchive(id, path, replace, nullptr, &error)) {
        AppUi::error(window(), error);
        return;
    }
    ElaMessageBar::success(ElaMessageBarType::TopRight, QStringLiteral("插件已打包"), path, 5000, window());
}

void PluginSettingsTab::uninstallPlugin(const QString &key)
{
    const auto record = manager_->record(key);
    if (!record) return;
    if (!manager_->canPublish() || record->state == QStringLiteral("启动中") ||
        record->state == QStringLiteral("停止中")) {
        AppUi::error(window(), QStringLiteral("当前无法卸载插件，请稍后重试"));
        return;
    }
    const auto id = record->manifest.id;
    const auto name = record->manifest.name.isEmpty() ? key : record->manifest.name;
    const bool isDuplicate = !id.isEmpty() && key.startsWith(id + QLatin1Char('@'));
    const QString configId = isDuplicate ? QString()
        : (Plugins::validId(key) ? key : (Plugins::validId(id) ? id : QString()));

    auto *dialog = new AppUi::FormDialog(window(), QStringLiteral("卸载插件"), QStringLiteral("确认卸载"));
    QStringList lines{name};
    if (!id.isEmpty()) lines << QStringLiteral("ID：%1").arg(id);
    if (!record->manifest.version.isEmpty()) lines << QStringLiteral("版本：%1").arg(record->manifest.version);
    if (!record->source.isEmpty()) lines << QStringLiteral("目录：%1").arg(record->source);
    if (isDuplicate) lines << QStringLiteral("仅移除此重复目录，不影响同 ID 的主插件。");
    dialog->message(lines.join(QLatin1Char('\n')));

    if (!configId.isEmpty()) {
        int componentCount = 0;
        for (const auto &component : ConfigManager::instance().config().courseBarConfig.components) {
            if (component.type == CourseBarComponentType::Plugin &&
                component.typeId.startsWith(configId + QLatin1Char('/')))
                ++componentCount;
        }
        if (componentCount > 0)
            dialog->message(QStringLiteral("已配置的 %1 个课程条组件实例将一并从课程条移除。").arg(componentCount));
    }

    ElaCheckBox *removeData = nullptr;
    if (!configId.isEmpty()) {
        removeData = new ElaCheckBox(QStringLiteral("同时删除插件私有数据（plugin-data）与版本历史"), dialog);
        removeData->setChecked(false);
        dialog->field(QStringLiteral("数据清理"), removeData);
        dialog->message(QStringLiteral("默认保留 plugin-data 中的私有数据。若插件正在运行且存在未保存草稿，将先提示处理。"));
    } else {
        dialog->message(QStringLiteral("此操作将永久移除该插件目录，不可恢复。"));
    }
    if (!AppUi::run(dialog)) return;

    const bool deleteData = removeData && removeData->isChecked();
    QString error;
    const QPointer<PluginSettingsTab> tab(this);
    if (!manager_->uninstall(key, deleteData, [tab, name](const QString &failure) {
            if (!tab) return;
            if (failure == QStringLiteral("已取消卸载")) return;
            if (!failure.isEmpty()) {
                AppUi::error(tab->window(), failure);
                return;
            }
            ElaMessageBar::success(ElaMessageBarType::TopRight, QStringLiteral("插件已卸载"), name, 4000,
                                   tab->window());
        }, &error)) {
        AppUi::error(window(), error);
    }
}

void PluginSettingsTab::showList()
{
    stack_->addWidget(list_);
    stack_->setCurrentWidget(list_);
    stack_->removeWidget(details_);
    details_->deleteLater();
    details_ = nullptr;
    for (auto *button : list_->findChildren<ElaPushButton *>())
        if (button->property("pluginKey").toString() == detailKey_)
        {
            button->setFocus();
            break;
        }
    detailKey_.clear();
    QTimer::singleShot(0, this, [this] {
        if (stack_->currentWidget() == list_)
            if (auto *scroll = findChild<ElaScrollArea *>())
                scroll->verticalScrollBar()->setValue(listScroll_);
    });
}

void PluginSettingsTab::showDetails(const QString &id)
{
    auto record = manager_->record(id);
    if (!record)
        return;
    auto *scroll = findChild<ElaScrollArea *>();
    auto *previousPage = stack_->currentWidget();
    const bool fromList = previousPage == list_;
    const int previousScroll = scroll ? scroll->verticalScrollBar()->value() : 0;
    if (fromList) listScroll_ = previousScroll;
    detailKey_ = id;
    details_ = new QWidget(stack_);
    auto *layout = new QVBoxLayout(details_);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(16);
    auto *back = AppUi::button(QStringLiteral("返回插件列表"), details_);
    layout->addWidget(back, 0, Qt::AlignLeft);
    connect(back, &ElaPushButton::clicked, this, &PluginSettingsTab::showList);
    auto *informationBody = AppUi::card(layout, QStringLiteral("插件信息"));
    auto *infoRow = new QHBoxLayout;
    infoRow->setContentsMargins(0, 0, 0, 0);
    infoRow->setSpacing(16);
    auto *icon = new PluginIconCard(56, 36, informationBody->parentWidget());
    icon->setPluginIcon(record->manifest);
    infoRow->addWidget(icon, 0, Qt::AlignTop);
    auto *information =
        AppUi::text(QStringLiteral("%1\nID：%2\n版本：%3\n状态：%4\n来源：%5\n%6")
                        .arg(record->manifest.name, record->manifest.id, record->manifest.version,
                             record->state, record->source.isEmpty() ? record->manifest.directory : record->source,
                             record->failure),
                    informationBody->parentWidget());
    information->setTextFormat(Qt::PlainText);
    information->setWordWrap(true);
    information->setMinimumWidth(0);
    information->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    information->setTextInteractionFlags(Qt::TextSelectableByMouse);
    infoRow->addWidget(information, 1);
    informationBody->addLayout(infoRow);
    auto *actionsBody = AppUi::card(layout, QStringLiteral("插件操作"));
    auto *settings = AppUi::button(QStringLiteral("打开插件设置"), actionsBody->parentWidget());
    settings->setEnabled(record->state == QStringLiteral("运行中") && hasSettings(record));
    actionsBody->addWidget(settings, 0, Qt::AlignLeft);
    connect(settings, &ElaPushButton::clicked, this, [this, id] { ui_->openSettings(id, window()); });
    auto *history = AppUi::button(QStringLiteral("版本历史与回滚"), actionsBody->parentWidget());
    actionsBody->addWidget(history, 0, Qt::AlignLeft);
    connect(history, &ElaPushButton::clicked, this, [this, id] { AppUi::showPluginHistory(manager_->workspace(), id, window()); });
    if (!record->source.isEmpty() && record->key == record->manifest.id) {
        auto *exportButton = AppUi::button(QStringLiteral("打包插件"), actionsBody->parentWidget());
        actionsBody->addWidget(exportButton, 0, Qt::AlignLeft);
        connect(exportButton, &ElaPushButton::clicked, this, [this, id] { exportPackage(id); });
        auto *reload = AppUi::button(QStringLiteral("热重载"), actionsBody->parentWidget());
        reload->setEnabled(!manager_->publishing() && record->state != QStringLiteral("启动中") &&
                           record->state != QStringLiteral("停止中"));
        actionsBody->addWidget(reload, 0, Qt::AlignLeft);
        connect(reload, &ElaPushButton::clicked, this, [this, id, source = record->source] {
            QString error;
            const auto package = manager_->stagePackage(source, &error);
            if (!package.directory || package.manifest.id != id) {
                AppUi::error(window(), error.isEmpty() ? QStringLiteral("插件 ID 已变化") : error);
                return;
            }
            const auto current = manager_->record(id);
            if (!current) return;
            const auto permissions = ConfigManager::instance().config().pluginConfig.plugins.value(id).grantedPermissions;
            const auto summary = QStringLiteral("%1\n%2 → %3\n\n已授予权限\n%4\n候选包权限\n%5\n\n插件与应用在同一进程运行。")
                .arg(package.manifest.name, current->manifest.version, package.manifest.version,
                     Plugins::permissionDescription(permissions), Plugins::permissionDescription(package.manifest.permissions));
            if (!AppUi::confirm(window(), QStringLiteral("确认热重载与授权"), summary)) return;
            const QPointer<PluginSettingsTab> tab(this);
            if (!manager_->publish(package, PluginManager::PublishMode::PreserveEnabled, [tab](const QString &failure) {
                    if (tab && !failure.isEmpty()) AppUi::error(tab->window(), failure);
                }, &error)) {
                AppUi::error(window(), error);
            }
        });
    }
    if (record->state == QStringLiteral("运行故障") || record->state == QStringLiteral("待重新授权") ||
        (record->state == QStringLiteral("已停用") &&
         ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id).enabled))
    {
        auto *retry = AppUi::button(QStringLiteral("重新授权并重试"), actionsBody->parentWidget());
        actionsBody->addWidget(retry, 0, Qt::AlignLeft);
        connect(retry, &ElaPushButton::clicked, this,
                [this, id]
                {
                    toggle(id, true);
                    showDetails(id);
                });
    }
    auto *uninstallButton = AppUi::button(QStringLiteral("卸载插件"), actionsBody->parentWidget());
    uninstallButton->setEnabled(!manager_->publishing() && !manager_->uninstalling() &&
                               record->state != QStringLiteral("启动中") && record->state != QStringLiteral("停止中"));
    actionsBody->addWidget(uninstallButton, 0, Qt::AlignLeft);
    connect(uninstallButton, &ElaPushButton::clicked, this, [this, id] { uninstallPlugin(id); });
    if (record->manifest.apiVersion == 3 && record->state == QStringLiteral("运行中"))
    {
        auto *windows = AppUi::button(QStringLiteral("管理运行中的窗口"), actionsBody->parentWidget());
        actionsBody->addWidget(windows, 0, Qt::AlignLeft);
        connect(windows, &ElaPushButton::clicked, this, [this, windows, id] {
            ui_->windows()->popup(windows, windows->mapToGlobal(QPoint(0, windows->height())), id);
        });
    }
    if (!record->pages.isEmpty())
    {
        auto *pagesBody = AppUi::card(layout, QStringLiteral("插件页面"));
        auto *open = AppUi::button(QStringLiteral("打开插件"), pagesBody->parentWidget());
        pagesBody->addWidget(open, 0, Qt::AlignLeft);
        connect(open, &ElaPushButton::clicked, this, [this, id] { ui_->openPage(id); });
        if (hasSettings(record))
        {
            auto *settings = AppUi::button(QStringLiteral("插件设置"), pagesBody->parentWidget());
            pagesBody->addWidget(settings, 0, Qt::AlignLeft);
            connect(settings, &ElaPushButton::clicked, this, [this, id] { ui_->openSettings(id); });
        }
    }
    const auto preference =
        ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id);
    auto *permissionsBody = AppUi::card(layout, QStringLiteral("权限信息"));
    permissionsBody->setSpacing(8);
    const auto addPermissionGroup = [permissionsBody](const QString &title, const QJsonObject &permissions,
                                                       const QString &emptyText) {
        auto *group = AppUi::card(permissionsBody);
        group->setContentsMargins(12, 8, 12, 8);
        auto *row = new QHBoxLayout;
        row->setSpacing(20);
        auto *heading = AppUi::text(title, group->parentWidget(), 14);
        heading->setIsBold(true);
        heading->setWordWrap(false);
        row->addWidget(heading, 0, Qt::AlignTop);
        auto *content = AppUi::text({}, group->parentWidget(), 13);
        const auto entries = Plugins::permissionEntries(permissions);
        if (entries.isEmpty())
        {
            content->setText(emptyText);
        }
        else
        {
            QString html = QStringLiteral("<ul style='margin:0'>");
            for (const auto &entry : entries)
            {
                html += QStringLiteral("<li>") + entry.description.toHtmlEscaped();
                if (!entry.details.isEmpty())
                {
                    html += QStringLiteral("<ul style='margin:0'>");
                    for (const auto &detail : entry.details)
                        html += QStringLiteral("<li>") + detail.toHtmlEscaped() + QStringLiteral("</li>");
                    html += QStringLiteral("</ul>");
                }
                html += QStringLiteral("</li>");
            }
            html += QStringLiteral("</ul>");
            content->setTextFormat(Qt::RichText);
            content->setText(html);
        }
        auto policy = content->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        content->setSizePolicy(policy);
        content->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        content->setTextInteractionFlags(Qt::TextSelectableByMouse);
        row->addWidget(content, 1);
        group->addLayout(row);
        return heading;
    };
    const auto none = QStringLiteral("无额外权限");
    auto *declaredHeading = addPermissionGroup(QStringLiteral("声明权限"), record->manifest.permissions, none);
    auto *grantedHeading = addPermissionGroup(QStringLiteral("已授予权限"), preference.grantedPermissions,
        preference.grantedPermissions.isEmpty() && !preference.enabled ? QStringLiteral("尚未授予") : none);
    const int headingWidth = qMax(declaredHeading->sizeHint().width(), grantedHeading->sizeHint().width());
    declaredHeading->setMinimumWidth(headingWidth);
    grantedHeading->setMinimumWidth(headingWidth);
    auto *logsBody = AppUi::card(layout, QStringLiteral("运行日志"));
    auto *logs = new ElaPlainTextEdit(logsBody->parentWidget());
    logs->setReadOnly(true);
    logs->setPlainText(record->logs.join(QLatin1Char('\n')));
    const auto *logDocument = logs->document();
    const int lineHeight = qCeil(QFontMetricsF(logs->font(), logs).lineSpacing());
    const int logHeight = logDocument->blockCount() * lineHeight +
                          qCeil(2 * logDocument->documentMargin()) + 2 * logs->frameWidth() + 1;
    logs->setFixedHeight(qBound(44, logHeight, 220));
    logs->setPlaceholderText(QStringLiteral("暂无日志；重新进入详情以刷新"));
    logsBody->addWidget(logs);
    AppUi::enableTouchScrolling(logs);
    auto *helpBody = AppUi::card(layout);
    auto *uninstall = AppUi::text(
        QStringLiteral(
            "安装与更新：打开 .ctxpkg 并确认安装，或手动复制插件目录后扫描和授权。卸载"
            "：点击「卸载」停用并移除插件；plugin-data 中的私有数据默认保留，勾选确认后才会删除。"),
        helpBody->parentWidget(), 12);
    uninstall->setWordWrap(true);
    auto helpPolicy = uninstall->sizePolicy();
    helpPolicy.setHorizontalPolicy(QSizePolicy::Ignored);
    uninstall->setSizePolicy(helpPolicy);
    helpBody->addWidget(uninstall);
    layout->addStretch();
    stack_->addWidget(details_);
    stack_->setCurrentWidget(details_);
    // The stacked layout calculates height-for-width for hidden pages too.
    stack_->removeWidget(previousPage);
    if (!fromList)
        previousPage->deleteLater();
    QTimer::singleShot(0, this, [this, fromList, previousScroll] {
        if (auto *scroll = findChild<ElaScrollArea *>())
            scroll->verticalScrollBar()->setValue(fromList ? 0 : previousScroll);
    });
}
