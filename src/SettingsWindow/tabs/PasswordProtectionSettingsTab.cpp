#include "PasswordProtectionSettingsTab.h"

#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Ui/SettingsLayout.h"
#include "../../Ui/UiWidgets.h"

#include <ElaLineEdit.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace {
void bindReturnSubmit(AppUi::FormDialog* dialog, std::initializer_list<ElaLineEdit*> edits)
{
    for (auto* edit : edits) {
        QObject::connect(edit, &QLineEdit::returnPressed, dialog, &AppUi::FormDialog::onMiddleButtonClicked);
    }
}
} // namespace

PasswordProtectionSettingsTab::PasswordProtectionSettingsTab(QWidget* parent)
    : ElaScrollPage(parent)
{
    using namespace AppUi;
    setObjectName(QStringLiteral("passwordProtectionSettingsTab"));
    auto* layout = page(this, tr("密码保护"));

    auto* statusBody = section(layout, tr("保护状态"));
    enableSwitch_ = new ElaToggleSwitch(this);
    enableSwitch_->setObjectName(QStringLiteral("passwordProtectionEnableSwitch"));
    enableSwitch_->setAccessibleName(tr("启用密码保护"));
    auto* enableRow = addRow(
        statusBody,
        tr("启用密码保护"),
        enableSwitch_,
        tr("开启后，每次点击系统托盘图标打开快捷面板、双击打开插件包，以及卸载程序时，都需要输入密码。"));
    statusDescription_ = enableRow->findChild<ElaText*>(QStringLiteral("_ctlRowDescription"));

    auto* manageBody = section(layout, tr("密码管理"));
    changePasswordButton_ = button(tr("修改密码"), this);
    changePasswordButton_->setObjectName(QStringLiteral("changeProtectionPasswordButton"));
    addRow(manageBody, tr("保护密码"), changePasswordButton_,
           tr("修改密码前需先验证当前密码。"));

    auto* infoBody = section(layout, tr("说明"));
    infoBody->addWidget(caption(
        tr("此功能仅用于防止他人随意操作托盘面板或卸载程序，不会加密本地配置文件或课表档案。"),
        this));
    infoBody->addWidget(caption(
        tr("应用内自动更新与集控下发不受本地密码限制。"),
        this));
    infoBody->addWidget(caption(
        tr("若遗忘密码，可退出程序后在用户数据目录的 MainConfig.json 中移除 passwordProtectionConfig 字段以恢复。"),
        this));

    layout->addStretch();

    connect(enableSwitch_, &ElaToggleSwitch::toggled,
            this, &PasswordProtectionSettingsTab::handleToggle);
    connect(changePasswordButton_, &ElaPushButton::clicked,
            this, &PasswordProtectionSettingsTab::changePassword);
    connect(&ConfigManager::instance(), &ConfigManager::committed,
            this, &PasswordProtectionSettingsTab::refreshState);

    refreshState();
}

void PasswordProtectionSettingsTab::refreshState()
{
    const bool enabled = ConfigManager::instance().config().passwordProtectionConfig.enabled;
    const QSignalBlocker blocker(enableSwitch_);
    enableSwitch_->setIsToggled(enabled);
    changePasswordButton_->setEnabled(enabled);
    if (statusDescription_) {
        statusDescription_->setText(enabled
            ? tr("已启用。点击托盘图标打开快捷面板、双击打开插件包，以及卸载程序时都需要输入密码。")
            : tr("开启后，每次点击系统托盘图标打开快捷面板、双击打开插件包，以及卸载程序时，都需要输入密码。"));
    }
}

void PasswordProtectionSettingsTab::handleToggle(bool enabled)
{
    const bool currentlyEnabled = ConfigManager::instance().config().passwordProtectionConfig.enabled;
    if (enabled == currentlyEnabled) return;
    if (enabled) enableProtection();
    else disableProtection();
    refreshState();
}

void PasswordProtectionSettingsTab::enableProtection()
{
    auto* dialog = new AppUi::FormDialog(this, tr("设置保护密码"), tr("启用"));
    dialog->message(tr("启用后，点击托盘图标、双击安装插件包以及卸载程序时都需要输入此密码。"));
    auto* first = dialog->line(tr("新密码"));
    first->setEchoMode(QLineEdit::Password);
    auto* confirm = dialog->line(tr("确认密码"));
    confirm->setEchoMode(QLineEdit::Password);
    bindReturnSubmit(dialog, {first, confirm});

    dialog->submit = [first, confirm] {
        if (first->text().isEmpty()) return tr("请输入密码");
        if (first->text() != confirm->text()) return tr("两次输入的密码不一致");
        auto& manager = ConfigManager::instance();
        Config candidate = manager.config();
        candidate.passwordProtectionConfig = PasswordProtection::create(first->text());
        QString saveError;
        if (!manager.commit(candidate, &saveError)) {
            return tr("保存失败：%1").arg(saveError);
        }
        return QString();
    };
    if (AppUi::run(dialog)) {
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已启用"),
                               tr("密码保护已开启。"), 4000, window());
    }
}

void PasswordProtectionSettingsTab::disableProtection()
{
    auto* dialog = new AppUi::FormDialog(this, tr("关闭密码保护"), tr("关闭保护"));
    dialog->message(tr("请输入当前密码以关闭密码保护。"));
    auto* current = dialog->line(tr("当前密码"));
    current->setEchoMode(QLineEdit::Password);
    bindReturnSubmit(dialog, {current});

    dialog->submit = [current] {
        if (current->text().isEmpty()) return tr("请输入当前密码");
        auto& manager = ConfigManager::instance();
        if (!PasswordProtection::verify(manager.config().passwordProtectionConfig, current->text()))
            return tr("当前密码错误");
        Config candidate = manager.config();
        candidate.passwordProtectionConfig = PasswordProtectionConfig{};
        QString saveError;
        if (!manager.commit(candidate, &saveError)) {
            return tr("保存失败：%1").arg(saveError);
        }
        return QString();
    };
    if (AppUi::run(dialog)) {
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已关闭"),
                               tr("密码保护已关闭。"), 4000, window());
    }
}

void PasswordProtectionSettingsTab::changePassword()
{
    if (!ConfigManager::instance().config().passwordProtectionConfig.enabled) return;
    auto* dialog = new AppUi::FormDialog(this, tr("修改保护密码"), tr("保存"));
    auto* current = dialog->line(tr("当前密码"));
    current->setEchoMode(QLineEdit::Password);
    auto* next = dialog->line(tr("新密码"));
    next->setEchoMode(QLineEdit::Password);
    auto* confirm = dialog->line(tr("确认新密码"));
    confirm->setEchoMode(QLineEdit::Password);
    bindReturnSubmit(dialog, {current, next, confirm});

    dialog->submit = [current, next, confirm] {
        if (current->text().isEmpty()) return tr("请输入当前密码");
        auto& manager = ConfigManager::instance();
        if (!PasswordProtection::verify(manager.config().passwordProtectionConfig, current->text()))
            return tr("当前密码错误");
        if (next->text().isEmpty()) return tr("请输入新密码");
        if (next->text() != confirm->text()) return tr("两次输入的新密码不一致");
        Config candidate = manager.config();
        candidate.passwordProtectionConfig = PasswordProtection::create(next->text());
        QString saveError;
        if (!manager.commit(candidate, &saveError)) {
            return tr("保存失败：%1").arg(saveError);
        }
        return QString();
    };
    if (AppUi::run(dialog)) {
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已更新"),
                               tr("保护密码已修改。"), 4000, window());
    }
}
