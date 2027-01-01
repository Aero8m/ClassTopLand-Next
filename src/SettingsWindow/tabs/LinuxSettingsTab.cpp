#include "LinuxSettingsTab.h"

#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Ui/SettingsLayout.h"
#include "../../Ui/UiWidgets.h"
#include "../../Utils/LinuxWindow/LinuxStyleTweaks.h"

#include <ElaCheckBox.h>
#include <ElaFlowLayout.h>
#include <ElaMessageBar.h>
#include <ElaPlainTextEdit.h>
#include <ElaPushButton.h>
#include <ElaSpinBox.h>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <ElaWidgetToolsDef.h>

#include <QApplication>
#include <QClipboard>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QProcess>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>

namespace {
namespace Ldi = LinuxDesktopIntegration;
constexpr int CommandTimeoutMs = 5000;

QWidget* makeButtonGroup(QWidget* parent, std::initializer_list<ElaPushButton*> buttons)
{
    auto* container = new QWidget(parent);
    auto* layout = new QHBoxLayout(container);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(AppUi::Metrics::ActionSpacing);
    for (auto* btn : buttons) {
        layout->addWidget(btn, 0, Qt::AlignVCenter);
    }
    return container;
}

QString readTextFileOrEmpty(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return {};
    return QString::fromUtf8(file.readAll());
}

QString formatEntryStatus(const Ldi::EntryState& state, bool checkExecutableBit = false)
{
    QString text;
    switch (state.status) {
    case Ldi::EntryStatus::Missing:
        text = LinuxSettingsTab::tr("未创建（%1）").arg(state.path);
        break;
    case Ldi::EntryStatus::Active:
        text = LinuxSettingsTab::tr("已创建并匹配当前程序（%1）").arg(state.path);
        if (checkExecutableBit && !state.hasExecutableBit)
            text += LinuxSettingsTab::tr(" · 缺少可执行权限，建议点击「更新」");
        if (state.iconNeedsUpdate)
            text += LinuxSettingsTab::tr(" · 图标配置待更新（建议点击「更新」改用绝对路径）");
        break;
    case Ldi::EntryStatus::DisabledByFile:
        text = LinuxSettingsTab::tr("已被外部禁用（Hidden=true）：%1").arg(state.path);
        break;
    case Ldi::EntryStatus::OutdatedPath:
        text = state.errorMessage.isEmpty()
            ? LinuxSettingsTab::tr("指向路径已过期或与当前程序不一致（%1），请点击「更新」").arg(state.path)
            : LinuxSettingsTab::tr("%1（%2），请点击「更新」").arg(state.errorMessage, state.path);
        break;
    case Ldi::EntryStatus::SymlinkOrError:
        text = state.errorMessage.isEmpty()
            ? LinuxSettingsTab::tr("文件异常，请手动检查：%1").arg(state.path)
            : state.errorMessage;
        break;
    }
    if (state.hasSystemEntry) {
        text += LinuxSettingsTab::tr("\n检测到系统级条目：%1（用户级条目将优先覆盖系统级条目）")
                    .arg(state.systemEntryPath);
    }
    return text;
}

QString formatAutostartStatus(const Ldi::AutostartState& state)
{
    QString text;
    switch (state.status) {
    case Ldi::EntryStatus::Missing:
        text = LinuxSettingsTab::tr("未启用登录自启动（%1）").arg(state.path);
        break;
    case Ldi::EntryStatus::Active:
        text = LinuxSettingsTab::tr("已启用登录自启动");
        if (state.delaySeconds > 0)
            text += LinuxSettingsTab::tr(" · 延迟 %1 秒").arg(state.delaySeconds);
        if (state.disablePlugins)
            text += LinuxSettingsTab::tr(" · 禁用插件");
        if (state.usesLegacyGnomeDelay)
            text += LinuxSettingsTab::tr(" · 检测到旧 X-GNOME-Autostart-Delay，建议点击「更新启动项」迁移");
        if (state.iconNeedsUpdate)
            text += LinuxSettingsTab::tr(" · 图标配置待更新，建议点击「更新启动项」");
        break;
    case Ldi::EntryStatus::DisabledByFile:
        if (state.hiddenFlag && state.hasSystemEntry) {
            text = LinuxSettingsTab::tr("已通过用户级 Hidden=true 覆盖禁用系统级自启动");
        } else {
            text = LinuxSettingsTab::tr("已在配置文件中被禁用（Hidden=true 或 X-GNOME-Autostart-enabled=false），重新开启将重写启用");
        }
        break;
    case Ldi::EntryStatus::OutdatedPath:
        text = LinuxSettingsTab::tr("已启用，但启动路径与当前程序不一致或已失效，请点击「更新启动项」");
        if (state.usesLegacyGnomeDelay)
            text += LinuxSettingsTab::tr("（同时可迁移旧延迟字段）");
        break;
    case Ldi::EntryStatus::SymlinkOrError:
        text = state.errorMessage.isEmpty()
            ? LinuxSettingsTab::tr("自启动文件异常，请手动检查：%1").arg(state.path)
            : state.errorMessage;
        break;
    }
    if (state.hasSystemEntry) {
        text += LinuxSettingsTab::tr("\n检测到系统级自启动：%1（关闭时将写入 Hidden=true 覆盖）")
                    .arg(state.systemEntryPath);
    }
    return text;
}

QString formatMissingToolsHint(const Ldi::ToolAvailability& tools)
{
    QStringList missing;
    if (!tools.updateMimeDatabase) missing << QStringLiteral("update-mime-database");
    if (!tools.updateDesktopDatabase) missing << QStringLiteral("update-desktop-database");
    if (!tools.xdgMime) missing << QStringLiteral("xdg-mime");
    if (missing.isEmpty())
        return LinuxSettingsTab::tr("检测到所需 MIME 与桌面数据库工具可用。");
    return LinuxSettingsTab::tr("缺少可选工具：%1（仍会写入文件，但可能需要手动刷新系统缓存）。")
        .arg(missing.join(QStringLiteral(", ")));
}

void setActionButtonStyle(ElaPushButton* button, const QString& text, bool primary)
{
    if (!button) return;
    button->setText(text);
    AppUi::configureActionButton(button, primary);
    AppUi::sizeCompactButton(button);
}

ElaText* rowDescriptionOf(AppUi::SettingsRow* row)
{
    return row ? row->findChild<ElaText*>(QStringLiteral("_ctlRowDescription")) : nullptr;
}
} // namespace

LinuxSettingsTab::LinuxSettingsTab(QWidget* parent)
    : ElaScrollPage(parent)
{
    using namespace AppUi;
    setObjectName(QStringLiteral("linuxSettingsTab"));
    auto* layout = page(this, tr("Linux 集成"));

    executableWarning_ = warningText({}, this);
    executableWarning_->setObjectName(QStringLiteral("linuxExecutableWarning"));
    executableWarning_->hide();
    layout->addWidget(executableWarning_);

    // Section 1: Desktop Entries
    auto* desktopBody = section(layout, tr("桌面入口"));

    appDesktopPreviewBtn_ = compactButton(tr("预览"), this);
    appDesktopPreviewBtn_->setObjectName(QStringLiteral("linuxAppDesktopPreviewButton"));
    appDesktopRemoveBtn_ = compactButton(tr("移除"), this);
    appDesktopRemoveBtn_->setObjectName(QStringLiteral("linuxAppDesktopRemoveButton"));
    appDesktopActionBtn_ = compactButton(tr("创建"), this, true);
    appDesktopActionBtn_->setObjectName(QStringLiteral("linuxAppDesktopActionButton"));
    auto* appDesktopRow = addRow(
        desktopBody,
        tr("应用菜单项"),
        makeButtonGroup(this, {appDesktopPreviewBtn_, appDesktopRemoveBtn_, appDesktopActionBtn_}),
        tr("创建后可在系统应用启动器中搜索启动 ClassTopLand Next。"));
    appDesktopDesc_ = rowDescriptionOf(appDesktopRow);

    desktopShortcutPreviewBtn_ = compactButton(tr("预览"), this);
    desktopShortcutPreviewBtn_->setObjectName(QStringLiteral("linuxDesktopShortcutPreviewButton"));
    desktopShortcutRemoveBtn_ = compactButton(tr("移除"), this);
    desktopShortcutRemoveBtn_->setObjectName(QStringLiteral("linuxDesktopShortcutRemoveButton"));
    desktopShortcutActionBtn_ = compactButton(tr("创建"), this, false);
    desktopShortcutActionBtn_->setObjectName(QStringLiteral("linuxDesktopShortcutActionButton"));
    auto* desktopShortcutRow = addRow(
        desktopBody,
        tr("桌面快捷方式"),
        makeButtonGroup(this, {desktopShortcutPreviewBtn_, desktopShortcutRemoveBtn_, desktopShortcutActionBtn_}),
        tr("在桌面创建 .desktop 快捷方式。GNOME 桌面首次使用可能需右键选择「允许启动」。"));
    desktopShortcutDesc_ = rowDescriptionOf(desktopShortcutRow);

    rebuildIconBtn_ = compactButton(tr("重建图标"), this);
    rebuildIconBtn_->setObjectName(QStringLiteral("linuxRebuildIconButton"));
    openAppsDirBtn_ = compactButton(tr("打开应用目录"), this);
    openAppsDirBtn_->setObjectName(QStringLiteral("linuxOpenAppsDirButton"));
    auto* iconRow = addRow(
        desktopBody,
        tr("应用图标"),
        makeButtonGroup(this, {rebuildIconBtn_, openAppsDirBtn_}),
        tr("导出 256×256 PNG 至 XDG hicolor 图标目录。"));
    iconDesc_ = rowDescriptionOf(iconRow);

    // Section 2: Autostart
    auto* autostartBody = section(layout, tr("开机自启动"));

    autostartSwitch_ = new ElaToggleSwitch(this);
    autostartSwitch_->setObjectName(QStringLiteral("linuxAutostartSwitch"));
    autostartSwitch_->setAccessibleName(tr("登录时自动启动"));
    auto* autostartRow = addRow(
        autostartBody,
        tr("登录时自动启动"),
        autostartSwitch_,
        tr("通过 XDG Autostart 在登录桌面会话后启动。"));
    autostartDesc_ = rowDescriptionOf(autostartRow);

    autostartDelaySpin_ = new ElaSpinBox(this);
    autostartDelaySpin_->setObjectName(QStringLiteral("linuxAutostartDelaySpin"));
    autostartDelaySpin_->setAccessibleName(tr("启动延迟秒数"));
    autostartDelaySpin_->setRange(0, Ldi::MaxAutostartDelaySeconds);
    autostartDelaySpin_->setSuffix(tr(" 秒"));
    addRow(autostartBody,
           tr("启动延迟"),
           autostartDelaySpin_,
           tr("通过应用内置 --autostart-delay 参数实现，兼容所有 Linux 桌面环境（0 表示不延迟）。"));

    autostartDisablePluginsCheck_ = new ElaCheckBox(tr("启动时禁用插件（--disable-plugins）"), this);
    autostartDisablePluginsCheck_->setObjectName(QStringLiteral("linuxAutostartDisablePluginsCheck"));
    addRow(autostartBody,
           tr("安全模式选项"),
           autostartDisablePluginsCheck_,
           tr("仅对开机自启动生效，不影响手动启动。"));

    auto* autostartActions = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    autostartActions->setIsAnimation(false);
    autostartUpdateBtn_ = compactButton(tr("更新启动项"), this, false);
    autostartUpdateBtn_->setObjectName(QStringLiteral("linuxAutostartUpdateButton"));
    autostartPreviewBtn_ = compactButton(tr("预览"), this);
    autostartPreviewBtn_->setObjectName(QStringLiteral("linuxAutostartPreviewButton"));
    autostartCopyCmdBtn_ = compactButton(tr("复制启动命令"), this);
    autostartCopyCmdBtn_->setObjectName(QStringLiteral("linuxAutostartCopyCommandButton"));
    autostartOpenDirBtn_ = compactButton(tr("打开自启动目录"), this);
    autostartOpenDirBtn_->setObjectName(QStringLiteral("linuxAutostartOpenDirButton"));
    autostartActions->addWidget(autostartUpdateBtn_);
    autostartActions->addWidget(autostartPreviewBtn_);
    autostartActions->addWidget(autostartCopyCmdBtn_);
    autostartActions->addWidget(autostartOpenDirBtn_);
    autostartBody->addLayout(autostartActions);

    autostartBody->addWidget(caption(
        tr("支持 GNOME、KDE Plasma、XFCE、MATE、Cinnamon、LXQt、Deepin 等所有遵循 XDG Autostart 规范的桌面环境。"
           "对于 Hyprland、Sway、i3 等不自动扫描 ~/.config/autostart 的窗口管理器，可运行 dex -a 或点击「复制启动命令」粘贴至其配置文件。"),
        this));

    // Section 3: .ctxpkg Association
    auto* assocBody = section(layout, tr("文件关联"));

    ctxpkgPreviewBtn_ = compactButton(tr("预览"), this);
    ctxpkgPreviewBtn_->setObjectName(QStringLiteral("linuxCtxpkgPreviewButton"));
    ctxpkgRemoveBtn_ = compactButton(tr("移除"), this);
    ctxpkgRemoveBtn_->setObjectName(QStringLiteral("linuxCtxpkgRemoveButton"));
    ctxpkgActionBtn_ = compactButton(tr("注册"), this, false);
    ctxpkgActionBtn_->setObjectName(QStringLiteral("linuxCtxpkgActionButton"));
    auto* ctxpkgRow = addRow(
        assocBody,
        tr(".ctxpkg 插件包"),
        makeButtonGroup(this, {ctxpkgPreviewBtn_, ctxpkgRemoveBtn_, ctxpkgActionBtn_}),
        tr("注册 MIME 类型与隐藏式处理器，双击 .ctxpkg 时通过 --install-plugin 打开安装确认。"));
    ctxpkgDesc_ = rowDescriptionOf(ctxpkgRow);

    // Section 4: Environment & Directories
    auto* envBody = section(layout, tr("运行环境与目录"));

    envSummaryLabel_ = text({}, this);
    envSummaryLabel_->setObjectName(QStringLiteral("linuxEnvSummary"));
    envSummaryLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    envBody->addWidget(envSummaryLabel_);

    executablePathLabel_ = caption({}, this);
    executablePathLabel_->setObjectName(QStringLiteral("linuxExecutablePath"));
    executablePathLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    envBody->addWidget(executablePathLabel_);

    dataDirLabel_ = caption({}, this);
    dataDirLabel_->setObjectName(QStringLiteral("linuxDataDir"));
    dataDirLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    envBody->addWidget(dataDirLabel_);

    xdgDirsLabel_ = caption({}, this);
    xdgDirsLabel_->setObjectName(QStringLiteral("linuxXdgDirs"));
    xdgDirsLabel_->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    envBody->addWidget(xdgDirsLabel_);

    auto* envActions = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    envActions->setIsAnimation(false);
    refreshBtn_ = compactButton(tr("刷新状态"), this);
    refreshBtn_->setObjectName(QStringLiteral("linuxRefreshButton"));
    copyEnvBtn_ = compactButton(tr("复制环境信息"), this);
    copyEnvBtn_->setObjectName(QStringLiteral("linuxCopyEnvButton"));
    openDataDirBtn_ = compactButton(tr("打开数据目录"), this);
    openDataDirBtn_->setObjectName(QStringLiteral("linuxOpenDataDirButton"));
    openConfigDirBtn_ = compactButton(tr("打开配置目录"), this);
    openConfigDirBtn_->setObjectName(QStringLiteral("linuxOpenConfigDirButton"));
    envActions->addWidget(refreshBtn_);
    envActions->addWidget(copyEnvBtn_);
    envActions->addWidget(openDataDirBtn_);
    envActions->addWidget(openConfigDirBtn_);
    envBody->addLayout(envActions);

    layout->addStretch(1);

    commandTimeoutTimer_ = new QTimer(this);
    commandTimeoutTimer_->setSingleShot(true);
    commandTimeoutTimer_->setInterval(CommandTimeoutMs);
    connect(commandTimeoutTimer_, &QTimer::timeout, this, [this] {
        if (!activeProcess_) return;
        const QString desc = pendingCommands_.isEmpty()
            ? tr("外部刷新命令")
            : pendingCommands_.first().description;
        batchWarnings_.append(tr("%1超时（已中止）").arg(desc));
        activeProcess_->kill();
    });

    connect(appDesktopActionBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleInstallAppDesktop);
    connect(appDesktopRemoveBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleRemoveAppDesktop);
    connect(appDesktopPreviewBtn_, &ElaPushButton::clicked, this, [this] {
        const bool exists = snapshot_.appDesktop.status != Ldi::EntryStatus::Missing
            && snapshot_.appDesktop.status != Ldi::EntryStatus::SymlinkOrError;
        const QString content = exists
            ? readTextFileOrEmpty(snapshot_.paths.appDesktopPath())
            : Ldi::buildAppDesktopContent(snapshot_.executable, snapshot_.paths.iconPath());
        showPreviewDialog(
            exists ? tr("应用菜单项（当前文件）") : tr("应用菜单项（待生成预览）"),
            snapshot_.paths.appDesktopPath(),
            content.isEmpty() ? Ldi::buildAppDesktopContent(snapshot_.executable, snapshot_.paths.iconPath()) : content);
    });

    connect(desktopShortcutActionBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleInstallDesktopShortcut);
    connect(desktopShortcutRemoveBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleRemoveDesktopShortcut);
    connect(desktopShortcutPreviewBtn_, &ElaPushButton::clicked, this, [this] {
        const bool exists = snapshot_.desktopShortcut.status != Ldi::EntryStatus::Missing
            && snapshot_.desktopShortcut.status != Ldi::EntryStatus::SymlinkOrError;
        const QString content = exists
            ? readTextFileOrEmpty(snapshot_.paths.desktopShortcutPath())
            : Ldi::buildDesktopShortcutContent(snapshot_.executable, snapshot_.paths.iconPath());
        showPreviewDialog(
            exists ? tr("桌面快捷方式（当前文件）") : tr("桌面快捷方式（待生成预览）"),
            snapshot_.paths.desktopShortcutPath(),
            content.isEmpty() ? Ldi::buildDesktopShortcutContent(snapshot_.executable, snapshot_.paths.iconPath()) : content);
    });

    connect(rebuildIconBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleRebuildIcon);
    connect(openAppsDirBtn_, &ElaPushButton::clicked, this, [this] {
        openDirectory(snapshot_.paths.applicationsDir(), tr("应用菜单目录"));
    });

    connect(autostartSwitch_, &ElaToggleSwitch::toggled, this, &LinuxSettingsTab::handleAutostartToggle);
    connect(autostartDelaySpin_, qOverload<int>(&ElaSpinBox::valueChanged), this, [this] {
        autostartInputsDirty_ = true;
        updateAutostartActionState();
    });
    connect(autostartDisablePluginsCheck_, &ElaCheckBox::toggled, this, [this] {
        autostartInputsDirty_ = true;
        updateAutostartActionState();
    });
    connect(autostartUpdateBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleUpdateAutostart);
    connect(autostartCopyCmdBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::copyAutostartCommand);
    connect(autostartOpenDirBtn_, &ElaPushButton::clicked, this, [this] {
        openDirectory(snapshot_.paths.autostartDir(), tr("自启动目录"));
    });
    connect(autostartPreviewBtn_, &ElaPushButton::clicked, this, [this] {
        const QString content = Ldi::buildAutostartContent(
            snapshot_.executable,
            autostartDelaySpin_->value(),
            autostartDisablePluginsCheck_->isChecked(),
            snapshot_.paths.iconPath());
        showPreviewDialog(tr("开机自启动项（将写入内容预览）"), snapshot_.paths.autostartPath(), content);
    });

    connect(ctxpkgActionBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleInstallCtxpkg);
    connect(ctxpkgRemoveBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::handleRemoveCtxpkg);
    connect(ctxpkgPreviewBtn_, &ElaPushButton::clicked, this, [this] {
        const QString combined = tr("# MIME 定义：%1\n%2\n# 处理器条目：%3\n%4")
            .arg(snapshot_.paths.mimePackagePath(),
                 Ldi::buildCtxpkgMimeXml(),
                 snapshot_.paths.ctxpkgHandlerDesktopPath(),
                 Ldi::buildCtxpkgHandlerDesktopContent(snapshot_.executable, snapshot_.paths.iconPath()));
        showPreviewDialog(tr(".ctxpkg 插件包关联（待生成预览）"),
                          tr("包含 MIME 定义与隐藏式处理器 .desktop"),
                          combined);
    });

    connect(refreshBtn_, &ElaPushButton::clicked, this, [this] { refreshState(true); });
    connect(copyEnvBtn_, &ElaPushButton::clicked, this, &LinuxSettingsTab::copyEnvironmentInfo);
    connect(openDataDirBtn_, &ElaPushButton::clicked, this, [this] {
        openDirectory(resolveDataDirectory(), tr("应用数据目录"));
    });
    connect(openConfigDirBtn_, &ElaPushButton::clicked, this, [this] {
        openDirectory(snapshot_.paths.configHome, tr("XDG 配置目录"));
    });

    refreshState(true);
}

LinuxSettingsTab::~LinuxSettingsTab()
{
    if (commandTimeoutTimer_)
        commandTimeoutTimer_->stop();
    if (activeProcess_) {
        QProcess* proc = activeProcess_.data();
        activeProcess_.clear();
        proc->disconnect(this);
        if (proc->state() != QProcess::NotRunning) {
            proc->kill();
            proc->waitForFinished(500);
        }
    }
    pendingCommands_.clear();
}

bool LinuxSettingsTab::hasPendingOperations() const
{
    return !activeProcess_.isNull() || !pendingCommands_.isEmpty();
}

void LinuxSettingsTab::showEvent(QShowEvent* event)
{
    ElaScrollPage::showEvent(event);
    refreshState(!initialized_ || !autostartInputsDirty_);
}

QString LinuxSettingsTab::resolveDataDirectory() const
{
    const QString configPath = ConfigManager::instance().filePath();
    if (!configPath.isEmpty())
        return QFileInfo(configPath).absolutePath();
    return QDir::home().filePath(QStringLiteral("ClassTopLand-Next_Data"));
}

void LinuxSettingsTab::refreshState(bool syncAutostartInputs)
{
    snapshot_ = Ldi::inspect();
    envInfo_ = Ldi::collectEnvironmentInfo(resolveDataDirectory(), snapshot_.paths, snapshot_.executable);
    initialized_ = true;

    // Executable warnings
    QStringList warnings;
    if (snapshot_.executable.path.isEmpty() || !snapshot_.executable.exists) {
        warnings << tr("无法确认当前可执行文件路径，创建桌面入口可能失败。");
    } else if (!snapshot_.executable.isExecutable) {
        warnings << tr("当前可执行文件似乎缺少执行权限：%1").arg(snapshot_.executable.path);
    }
    if (snapshot_.executable.isTemporaryPath) {
        warnings << tr("当前正从临时目录（%1）运行；若清理或重新挂载后，已创建的启动项将失效。")
                        .arg(snapshot_.executable.path);
    }
    if (snapshot_.executable.isAppImage) {
        warnings << tr("检测到 AppImage 启动：移动或重命名 AppImage 文件后，请回到此页面点击「更新」。");
    }
    executableWarning_->setText(warnings.join(QLatin1Char('\n')));
    executableWarning_->setVisible(!warnings.isEmpty());

    // App desktop entry
    appDesktopDesc_->setText(formatEntryStatus(snapshot_.appDesktop));
    const bool appExists = snapshot_.appDesktop.status != Ldi::EntryStatus::Missing;
    const bool appNeedsUpdate = snapshot_.appDesktop.status == Ldi::EntryStatus::OutdatedPath
        || snapshot_.appDesktop.status == Ldi::EntryStatus::DisabledByFile
        || snapshot_.appDesktop.iconNeedsUpdate;
    setActionButtonStyle(appDesktopActionBtn_,
                         appExists ? tr("更新") : tr("创建"),
                         !appExists || appNeedsUpdate);

    // Desktop shortcut
    desktopShortcutDesc_->setText(formatEntryStatus(snapshot_.desktopShortcut, true));
    const bool shortcutExists = snapshot_.desktopShortcut.status != Ldi::EntryStatus::Missing;
    const bool shortcutNeedsUpdate = snapshot_.desktopShortcut.status == Ldi::EntryStatus::OutdatedPath
        || snapshot_.desktopShortcut.status == Ldi::EntryStatus::DisabledByFile
        || snapshot_.desktopShortcut.iconNeedsUpdate
        || (snapshot_.desktopShortcut.status == Ldi::EntryStatus::Active
            && !snapshot_.desktopShortcut.hasExecutableBit);
    setActionButtonStyle(desktopShortcutActionBtn_,
                         shortcutExists ? tr("更新") : tr("创建"),
                         shortcutNeedsUpdate);

    // Icon
    if (snapshot_.icon.isSymlink) {
        iconDesc_->setText(snapshot_.icon.errorMessage);
    } else if (snapshot_.icon.exists) {
        iconDesc_->setText(tr("已安装 256×256 PNG（%1）").arg(snapshot_.icon.path));
    } else {
        iconDesc_->setText(tr("尚未导出（创建桌面入口或启动项时将自动导出至 %1）").arg(snapshot_.icon.path));
    }

    // Autostart
    const bool autostartActive = snapshot_.autostart.status == Ldi::EntryStatus::Active
        || snapshot_.autostart.status == Ldi::EntryStatus::OutdatedPath;
    {
        const QSignalBlocker blocker(autostartSwitch_);
        autostartSwitch_->setIsToggled(autostartActive);
    }
    if (syncAutostartInputs) {
        const QSignalBlocker delayBlocker(autostartDelaySpin_);
        const QSignalBlocker pluginsBlocker(autostartDisablePluginsCheck_);
        autostartDelaySpin_->setValue(snapshot_.autostart.delaySeconds);
        autostartDisablePluginsCheck_->setChecked(snapshot_.autostart.disablePlugins);
        autostartInputsDirty_ = false;
    }
    autostartDesc_->setText(formatAutostartStatus(snapshot_.autostart));

    // .ctxpkg association
    ctxpkgDesc_->setText(QStringLiteral("%1\n%2")
                             .arg(formatEntryStatus(snapshot_.ctxpkgAssociation),
                                  formatMissingToolsHint(snapshot_.tools)));
    const bool ctxpkgExists = snapshot_.ctxpkgAssociation.status != Ldi::EntryStatus::Missing;
    const bool ctxpkgNeedsUpdate = snapshot_.ctxpkgAssociation.status == Ldi::EntryStatus::OutdatedPath
        || snapshot_.ctxpkgAssociation.iconNeedsUpdate;
    setActionButtonStyle(ctxpkgActionBtn_,
                         ctxpkgExists ? tr("更新") : tr("注册"),
                         ctxpkgNeedsUpdate);

    // Environment & directories
    envSummaryLabel_->setText(
        tr("%1 · %2 · 桌面：%3 · 会话：%4 · 合成：%5 · Qt %6")
            .arg(envInfo_.backendName,
                 envInfo_.osName,
                 envInfo_.desktopEnvironment,
                 envInfo_.sessionType,
                 envInfo_.compositingStatus,
                 envInfo_.qtVersion));
    executablePathLabel_->setText(
        tr("可执行文件（%1）：%2")
            .arg(envInfo_.executable.isAppImage ? tr("AppImage") : tr("普通二进制"),
                 envInfo_.executable.path.isEmpty() ? tr("未知") : envInfo_.executable.path));
    dataDirLabel_->setText(tr("应用数据目录：%1").arg(envInfo_.dataDir));
    xdgDirsLabel_->setText(
        tr("XDG_CONFIG_HOME：%1\nXDG_DATA_HOME：%2")
            .arg(envInfo_.paths.configHome, envInfo_.paths.dataHome));

    updateActionAvailability();
}

bool LinuxSettingsTab::autostartNeedsUpdate() const
{
    if (snapshot_.autostart.status == Ldi::EntryStatus::OutdatedPath)
        return true;
    if (snapshot_.autostart.status != Ldi::EntryStatus::Active)
        return false;
    return snapshot_.autostart.usesLegacyGnomeDelay
        || snapshot_.autostart.iconNeedsUpdate
        || autostartDelaySpin_->value() != snapshot_.autostart.delaySeconds
        || autostartDisablePluginsCheck_->isChecked() != snapshot_.autostart.disablePlugins;
}

void LinuxSettingsTab::updateAutostartActionState()
{
    const bool busy = hasPendingOperations();
    const bool autostartError = snapshot_.autostart.status == Ldi::EntryStatus::SymlinkOrError;
    const bool canUpdate = !busy && !autostartError
        && (snapshot_.autostart.status == Ldi::EntryStatus::Active
            || snapshot_.autostart.status == Ldi::EntryStatus::OutdatedPath);
    const bool highlight = canUpdate && autostartNeedsUpdate();
    AppUi::configureActionButton(autostartUpdateBtn_, highlight);
    AppUi::sizeCompactButton(autostartUpdateBtn_);
    autostartUpdateBtn_->setEnabled(canUpdate && autostartNeedsUpdate());
}

void LinuxSettingsTab::updateActionAvailability()
{
    const bool busy = hasPendingOperations();
    const bool hasExecutable = !snapshot_.executable.path.isEmpty() && snapshot_.executable.exists;

    const bool appSymlink = snapshot_.appDesktop.status == Ldi::EntryStatus::SymlinkOrError;
    appDesktopActionBtn_->setEnabled(!busy && hasExecutable && !appSymlink);
    appDesktopRemoveBtn_->setEnabled(!busy && !appSymlink && snapshot_.appDesktop.status != Ldi::EntryStatus::Missing);
    appDesktopPreviewBtn_->setEnabled(!busy);

    const bool shortcutSymlink = snapshot_.desktopShortcut.status == Ldi::EntryStatus::SymlinkOrError;
    desktopShortcutActionBtn_->setEnabled(!busy && hasExecutable && !shortcutSymlink);
    desktopShortcutRemoveBtn_->setEnabled(!busy && !shortcutSymlink
                                          && snapshot_.desktopShortcut.status != Ldi::EntryStatus::Missing);
    desktopShortcutPreviewBtn_->setEnabled(!busy);

    rebuildIconBtn_->setEnabled(!busy && !snapshot_.icon.isSymlink);
    openAppsDirBtn_->setEnabled(true);

    const bool autostartSymlink = snapshot_.autostart.status == Ldi::EntryStatus::SymlinkOrError;
    autostartSwitch_->setEnabled(!busy && !autostartSymlink && (hasExecutable || autostartSwitch_->getIsToggled()));
    autostartDelaySpin_->setEnabled(!busy && !autostartSymlink);
    autostartDisablePluginsCheck_->setEnabled(!busy && !autostartSymlink);
    autostartPreviewBtn_->setEnabled(!busy);
    autostartCopyCmdBtn_->setEnabled(hasExecutable);
    updateAutostartActionState();

    const bool ctxpkgSymlink = snapshot_.ctxpkgAssociation.status == Ldi::EntryStatus::SymlinkOrError;
    ctxpkgActionBtn_->setEnabled(!busy && hasExecutable && !ctxpkgSymlink);
    ctxpkgRemoveBtn_->setEnabled(!busy && !ctxpkgSymlink
                                 && snapshot_.ctxpkgAssociation.status != Ldi::EntryStatus::Missing);
    ctxpkgPreviewBtn_->setEnabled(!busy);

    refreshBtn_->setEnabled(!busy);
}

void LinuxSettingsTab::handleInstallAppDesktop()
{
    if (hasPendingOperations()) return;
    bool iconInstalled = false;
    QString error;
    if (!Ldi::installAppDesktop(snapshot_.paths, snapshot_.executable, &iconInstalled, &error)) {
        AppUi::error(this, tr("创建应用菜单项失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForAppDesktopRefresh(snapshot_.paths, iconInstalled),
                    tr("已保存"),
                    tr("已写入应用菜单项：%1").arg(snapshot_.paths.appDesktopPath()));
}

void LinuxSettingsTab::handleRemoveAppDesktop()
{
    if (hasPendingOperations()) return;
    if (!AppUi::confirm(this, tr("移除应用菜单项"),
                        tr("确定移除用户级应用菜单项吗？\n%1").arg(snapshot_.paths.appDesktopPath())))
        return;
    bool iconRemoved = false;
    QString error;
    if (!Ldi::removeAppDesktop(snapshot_.paths, &iconRemoved, &error)) {
        AppUi::error(this, tr("移除应用菜单项失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForAppDesktopRefresh(snapshot_.paths, iconRemoved),
                    tr("已移除"),
                    tr("已移除用户级应用菜单项。"));
}

void LinuxSettingsTab::handleInstallDesktopShortcut()
{
    if (hasPendingOperations()) return;
    bool iconInstalled = false;
    QString error;
    if (!Ldi::installDesktopShortcut(snapshot_.paths, snapshot_.executable, &iconInstalled, &error)) {
        AppUi::error(this, tr("创建桌面快捷方式失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForDesktopShortcutTrust(snapshot_.paths, iconInstalled),
                    tr("已保存"),
                    tr("已创建桌面快捷方式：%1").arg(snapshot_.paths.desktopShortcutPath()));
}

void LinuxSettingsTab::handleRemoveDesktopShortcut()
{
    if (hasPendingOperations()) return;
    if (!AppUi::confirm(this, tr("移除桌面快捷方式"),
                        tr("确定移除桌面快捷方式吗？\n%1").arg(snapshot_.paths.desktopShortcutPath())))
        return;
    bool iconRemoved = false;
    QString error;
    if (!Ldi::removeDesktopShortcut(snapshot_.paths, &iconRemoved, &error)) {
        AppUi::error(this, tr("移除桌面快捷方式失败：%1").arg(error));
        return;
    }
    if (iconRemoved) {
        enqueueCommands(Ldi::commandsForIconRefresh(snapshot_.paths),
                        tr("已移除"),
                        tr("已移除桌面快捷方式。"));
    } else {
        refreshState(false);
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已移除"),
                               tr("已移除桌面快捷方式。"), 3500, window());
    }
}

void LinuxSettingsTab::handleRebuildIcon()
{
    if (hasPendingOperations()) return;
    QString error;
    if (!Ldi::installIcon(snapshot_.paths, &error)) {
        AppUi::error(this, tr("导出应用图标失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForIconRefresh(snapshot_.paths),
                    tr("图标已更新"),
                    tr("已导出 256×256 PNG：%1").arg(snapshot_.paths.iconPath()));
}

void LinuxSettingsTab::handleAutostartToggle(bool enabled)
{
    if (hasPendingOperations()) return;
    if (enabled) {
        bool iconInstalled = false;
        QString error;
        if (!Ldi::installAutostart(snapshot_.paths, snapshot_.executable,
                                   autostartDelaySpin_->value(),
                                   autostartDisablePluginsCheck_->isChecked(),
                                   &iconInstalled, &error)) {
            refreshState(false);
            AppUi::error(this, tr("启用开机自启动失败：%1").arg(error));
            return;
        }
        autostartInputsDirty_ = false;
        if (iconInstalled) {
            enqueueCommands(Ldi::commandsForIconRefresh(snapshot_.paths),
                            tr("已启用自启动"),
                            tr("已写入：%1").arg(snapshot_.paths.autostartPath()));
        } else {
            refreshState(true);
            ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已启用自启动"),
                                   tr("已写入：%1").arg(snapshot_.paths.autostartPath()), 3500, window());
        }
        return;
    }

    bool wroteOverride = false;
    bool iconRemoved = false;
    QString error;
    if (!Ldi::disableAutostart(snapshot_.paths, &wroteOverride, &iconRemoved, &error)) {
        refreshState(false);
        AppUi::error(this, tr("关闭开机自启动失败：%1").arg(error));
        return;
    }
    autostartInputsDirty_ = false;
    if (iconRemoved) {
        enqueueCommands(Ldi::commandsForIconRefresh(snapshot_.paths),
                        tr("已关闭自启动"),
                        wroteOverride
                            ? tr("已写入 Hidden=true 覆盖系统级自启动条目。")
                            : tr("已移除用户自启动文件。"));
        return;
    }
    refreshState(true);
    ElaMessageBar::information(
        ElaMessageBarType::TopRight,
        tr("已关闭自启动"),
        wroteOverride
            ? tr("已写入 Hidden=true 覆盖系统级自启动条目。")
            : tr("已移除用户自启动文件。"),
        3500,
        window());
}

void LinuxSettingsTab::handleUpdateAutostart()
{
    if (hasPendingOperations()) return;
    bool iconInstalled = false;
    QString error;
    if (!Ldi::installAutostart(snapshot_.paths, snapshot_.executable,
                               autostartDelaySpin_->value(),
                               autostartDisablePluginsCheck_->isChecked(),
                               &iconInstalled, &error)) {
        AppUi::error(this, tr("更新自启动项失败：%1").arg(error));
        return;
    }
    autostartInputsDirty_ = false;
    if (iconInstalled) {
        enqueueCommands(Ldi::commandsForIconRefresh(snapshot_.paths),
                        tr("已更新"),
                        tr("已更新开机自启动项。"));
    } else {
        refreshState(true);
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已更新"),
                               tr("已更新开机自启动项。"), 3500, window());
    }
}

void LinuxSettingsTab::copyAutostartCommand()
{
    QStringList args;
    const int delay = autostartDelaySpin_->value();
    if (delay > 0)
        args << QStringLiteral("--autostart-delay") << QString::number(delay);
    if (autostartDisablePluginsCheck_->isChecked())
        args << QStringLiteral("--disable-plugins");
    const QString cmd = Ldi::buildShellCommandLine(snapshot_.executable.path, args);
    if (auto* clipboard = QApplication::clipboard())
        clipboard->setText(cmd);
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已复制"),
                           tr("已复制启动命令：%1").arg(cmd), 3500, window());
}

void LinuxSettingsTab::handleInstallCtxpkg()
{
    if (hasPendingOperations()) return;
    bool iconInstalled = false;
    QString error;
    if (!Ldi::installCtxpkgAssociation(snapshot_.paths, snapshot_.executable, &iconInstalled, &error)) {
        AppUi::error(this, tr("注册 .ctxpkg 文件关联失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForCtxpkgRefresh(snapshot_.paths, true, iconInstalled),
                    tr("已注册"),
                    tr("已写入 .ctxpkg MIME 类型与处理器条目。"));
}

void LinuxSettingsTab::handleRemoveCtxpkg()
{
    if (hasPendingOperations()) return;
    if (!AppUi::confirm(this, tr("移除 .ctxpkg 文件关联"),
                        tr("确定移除用户级 .ctxpkg MIME 类型和处理器条目吗？")))
        return;
    bool iconRemoved = false;
    QString error;
    if (!Ldi::removeCtxpkgAssociation(snapshot_.paths, &iconRemoved, &error)) {
        AppUi::error(this, tr("移除 .ctxpkg 文件关联失败：%1").arg(error));
        return;
    }
    enqueueCommands(Ldi::commandsForCtxpkgRefresh(snapshot_.paths, false, iconRemoved),
                    tr("已移除"),
                    tr("已移除用户级 .ctxpkg 文件关联。"));
}

void LinuxSettingsTab::copyEnvironmentInfo()
{
    if (auto* clipboard = QApplication::clipboard())
        clipboard->setText(envInfo_.toClipboardText());
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已复制"),
                           tr("已复制 Linux 环境信息到剪贴板。"), 3000, window());
}

void LinuxSettingsTab::openDirectory(const QString& path, const QString& label)
{
    if (path.isEmpty() || !QFileInfo::exists(path)) {
        ElaMessageBar::information(ElaMessageBarType::TopRight, tr("目录不存在"),
                                   tr("%1尚未创建：%2").arg(label, path), 3500, window());
        return;
    }
    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(path))) {
        ElaMessageBar::warning(ElaMessageBarType::TopRight, tr("打开失败"),
                               tr("无法调用系统文件管理器打开：%1").arg(path), 4000, window());
    }
}

void LinuxSettingsTab::showPreviewDialog(const QString& title, const QString& subtitle, const QString& content)
{
    auto* dialog = new AppUi::FormDialog(this, title, tr("复制内容"));
    dialog->setLeftButtonText(tr("关闭"));
    if (!subtitle.isEmpty())
        dialog->message(subtitle);

    auto* edit = new ElaPlainTextEdit(dialog);
    edit->setReadOnly(true);
    edit->setLineWrapMode(QPlainTextEdit::NoWrap);
    edit->setMinimumSize(460, 220);
    QFont mono(LinuxStyleTweaks::pickLinuxMonospaceFont());
    mono.setPixelSize(AppUi::Metrics::CaptionTextSize);
    edit->setFont(mono);
    edit->setPlainText(content);
    dialog->widget(edit);

    dialog->submit = [content] {
        if (auto* clipboard = QApplication::clipboard())
            clipboard->setText(content);
        return QString();
    };
    if (AppUi::run(dialog)) {
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已复制"),
                               tr("已复制预览内容到剪贴板。"), 2500, window());
    }
}

void LinuxSettingsTab::enqueueCommands(const QVector<Ldi::ExternalCommand>& commands,
                                       const QString& successTitle,
                                       const QString& successMessage)
{
    pendingCommands_ = commands;
    batchSuccessTitle_ = successTitle;
    batchSuccessMessage_ = successMessage;
    batchWarnings_.clear();
    batchMissingTools_.clear();
    refreshState(false);
    startNextCommand();
}

void LinuxSettingsTab::startNextCommand()
{
    while (!pendingCommands_.isEmpty()) {
        const Ldi::ExternalCommand cmd = pendingCommands_.first();
        const QString exe = QStandardPaths::findExecutable(cmd.program);
        if (exe.isEmpty()) {
            batchMissingTools_.append(cmd.program);
            pendingCommands_.removeFirst();
            continue;
        }

        auto* proc = new QProcess(this);
        activeProcess_ = proc;
        connect(proc, &QProcess::finished, this,
                [this, proc, cmd](int exitCode, QProcess::ExitStatus exitStatus) {
            if (activeProcess_ != proc) return;
            commandTimeoutTimer_->stop();
            activeProcess_.clear();
            if (!pendingCommands_.isEmpty())
                pendingCommands_.removeFirst();
            if (exitStatus != QProcess::NormalExit || exitCode != 0) {
                const QString stderrText = QString::fromLocal8Bit(proc->readAllStandardError()).trimmed();
                const QString detail = stderrText.isEmpty()
                    ? tr("退出码 %1").arg(exitCode)
                    : stderrText.left(120);
                batchWarnings_.append(tr("%1失败：%2").arg(cmd.description, detail));
            }
            proc->deleteLater();
            startNextCommand();
        });
        connect(proc, &QProcess::errorOccurred, this,
                [this, proc, cmd](QProcess::ProcessError processError) {
            if (activeProcess_ != proc) return;
            if (processError != QProcess::FailedToStart) return;
            commandTimeoutTimer_->stop();
            activeProcess_.clear();
            if (!pendingCommands_.isEmpty())
                pendingCommands_.removeFirst();
            batchWarnings_.append(tr("无法启动 %1：%2").arg(cmd.program, proc->errorString()));
            proc->deleteLater();
            startNextCommand();
        });

        commandTimeoutTimer_->start();
        proc->start(exe, cmd.arguments);
        updateActionAvailability();
        return;
    }

    finishCommandBatch();
}

void LinuxSettingsTab::finishCommandBatch()
{
    refreshState(false);
    if (batchWarnings_.isEmpty() && batchMissingTools_.isEmpty()) {
        ElaMessageBar::success(ElaMessageBarType::TopRight, batchSuccessTitle_,
                               batchSuccessMessage_, 3500, window());
        return;
    }
    QStringList notes;
    notes << batchSuccessMessage_;
    if (!batchMissingTools_.isEmpty()) {
        notes << tr("未找到可选命令：%1").arg(batchMissingTools_.join(QStringLiteral(", ")));
    }
    if (!batchWarnings_.isEmpty()) {
        notes << batchWarnings_.join(QStringLiteral("；"));
    }
    ElaMessageBar::warning(ElaMessageBarType::TopRight, batchSuccessTitle_,
                           notes.join(QStringLiteral("\n")), 5500, window());
}
