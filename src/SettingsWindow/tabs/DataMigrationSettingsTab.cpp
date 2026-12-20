#include "DataMigrationSettingsTab.h"
#include "../../Ui/UiWidgets.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Core/ProfileManager/ProfileManager.h"
#include <ElaCheckBox.h>
#include <ElaComboBox.h>
#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaProgressBar.h>
#include <ElaText.h>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QVBoxLayout>
#include <QtConcurrentRun>

using namespace Qt::StringLiterals;
using namespace Migration;

namespace {
QDir dataRoot() { return QFileInfo(ConfigManager::instance().filePath()).absoluteDir(); }

ElaCheckBox* check(AppUi::FormDialog* dialog, const QString& text, bool checked = false)
{
    auto* box = new ElaCheckBox(text, dialog);
    box->setChecked(checked);
    dialog->widget(box);
    return box;
}

QString password(QWidget* parent, bool create)
{
    auto* dialog = new AppUi::FormDialog(parent, create ? u"设置备份密码"_s : u"打开备份"_s);
    dialog->message(create ? u"包含插件、会话、集控设备身份和 API Key。请妥善保管密码，遗失后无法找回。"_s :
                             u"只恢复来自可信设备的备份。"_s);
    auto* first = dialog->line(u"密码"_s);
    first->setEchoMode(QLineEdit::Password);
    auto* repeat = create ? dialog->line(u"再次输入"_s) : nullptr;
    if (repeat) repeat->setEchoMode(QLineEdit::Password);
    dialog->submit = [first, repeat] {
        if (first->text().isEmpty()) return u"请输入密码"_s;
        if (repeat && first->text() != repeat->text()) return u"两次密码不一致"_s;
        return QString();
    };
    return AppUi::run(dialog) ? first->text() : QString();
}

void complete(QWidget* parent, const QString& path)
{
    auto* dialog = new AppUi::FormDialog(parent, u"导出完成"_s, u"打开文件夹"_s);
    dialog->message(QDir::toNativeSeparators(path));
    if (AppUi::run(dialog)) QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(path).isDir() ? path : QFileInfo(path).absolutePath()));
}
}

DataMigrationSettingsTab::DataMigrationSettingsTab(QWidget* parent) : ElaScrollPage(parent)
{
    auto* layout = AppUi::page(this, tr("数据迁移"));
    auto* backups = AppUi::section(layout, tr("备份与恢复"));
    auto row = [this](QVBoxLayout* card, const QString& label) {
        auto* line = new QHBoxLayout;
        line->setSpacing(AppUi::Metrics::ActionSpacing);
        line->addWidget(AppUi::text(label, this), 1);
        card->addLayout(line);
        return line;
    };
    auto action = [this](QHBoxLayout* line, const QString& label, auto callback) {
        auto* button = AppUi::button(label, this);
        actions_.append(button);
        line->addWidget(button);
        connect(button, &ElaPushButton::clicked, this, callback);
    };
    action(row(backups, tr("备份全部档案、设置、插件、会话及凭据")), tr("导出备份"), [this] { backup(); });
    action(row(backups, tr("从加密备份选择要恢复的数据")), tr("选择备份"), [this] { restore(); });
    auto* progress = new QHBoxLayout;
    progress->setSpacing(AppUi::Metrics::ActionSpacing);
    status_ = AppUi::caption({}, this);
    cancel_ = AppUi::button(tr("取消"), this);
    cancel_->hide();
    connect(cancel_, &ElaPushButton::clicked, this, [this] {
        canceled_ = true;
        status_->setText(tr("正在取消，尚未写入数据…"));
        cancel_->hide();
    });
    progress->addWidget(status_, 1);
    progress->addWidget(cancel_);
    progress_ = new ElaProgressBar(this);
    progress_->setRange(0, 0);
    progress_->hide();
    status_->hide();
    layout->insertLayout(1, progress);
    layout->insertWidget(2, progress_);
    layout->addWidget(AppUi::caption(tr("只导出已保存的数据。恢复默认追加档案，同名自动编号；如需仅导入或导出课表，请前往「设置 → 档案管理」。"), this));
    layout->addStretch();
}

template<class Work, class Done>
void DataMigrationSettingsTab::start(const QString& title, Work work, Done done)
{
    using Result = std::pair<decltype(work()), QString>;
    busy_ = true;
    canceled_ = false;
    cancel_->show();
    progress_->show();
    status_->show();
    status_->setText(title);
    for (auto* button : actions_) button->setEnabled(false);
    auto* watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcher<Result>::finished, this, [this, watcher, done] {
        auto result = watcher->result();
        watcher->deleteLater();
        busy_ = false;
        for (auto* button : actions_) button->setEnabled(true);
        cancel_->hide();
        progress_->hide();
        status_->setVisible(canceled_);
        status_->setText(canceled_ ? tr("已取消") : QString());
        if (canceled_) return;
        try {
            if (!result.second.isEmpty()) throw result.second;
            done(result.first);
        } catch (const QString& message) { AppUi::error(this, message); }
    });
    watcher->setFuture(QtConcurrent::run([work]() -> Result {
        try { return {work(), {}}; }
        catch (const QString& error) { return {{}, error}; }
        catch (const std::exception& e) { return {{}, QString::fromUtf8(e.what())}; }
    }));
}

void DataMigrationSettingsTab::imported(const QStringList& ids)
{
    if (ids.isEmpty()) return;
    emit profilesChanged();
    status_->show();
    status_->setText(tr("已追加 %1 个档案").arg(ids.size()));
    auto* dialog = new AppUi::FormDialog(this, tr("导入完成"), tr("继续"));
    auto* action = new ElaComboBox(dialog);
    action->addItem(tr("打开档案管理"));
    for (const auto& id : ids) {
        Profile profile;
        if (ProfileManager::instance().readProfile(id, profile))
            action->addItem(tr("切换并重启 · %1").arg(profile.name), id);
    }
    dialog->widget(action);
    if (!AppUi::run(dialog)) return;
    if (action->currentIndex() == 0) emit openProfiles();
    else emit profileSwitchRequested(action->currentData().toString());
}

void DataMigrationSettingsTab::backup()
{
    const auto secret = password(this, true);
    if (secret.isEmpty()) return;
    auto path = QFileDialog::getSaveFileName(this, tr("保存完整备份"),
        u"ClassTopLand-Next_"_s + QDate::currentDate().toString(Qt::ISODate) + u".ctxbackup"_s, tr("加密备份 (*.ctxbackup)"));
    if (path.isEmpty()) return;
    if (!path.endsWith(u".ctxbackup"_s, Qt::CaseInsensitive)) path += u".ctxbackup"_s;
    const auto root = dataRoot();
    const auto parent = QFileInfo(path).dir().canonicalPath();
    if (parent.compare(root.canonicalPath(), Qt::CaseInsensitive) == 0 || parent.startsWith(root.canonicalPath() + '/', Qt::CaseInsensitive))
        return AppUi::error(this, tr("请将备份保存到应用数据目录之外"));
    start(tr("正在收集并校验已保存的数据…"), [root] { return capture(root); }, [this, secret, path](const Backup& data) {
        auto* dialog = new AppUi::FormDialog(this, tr("完整备份"), tr("加密导出"));
        dialog->message(tr("%1 个档案 · %2 个插件 · %3 个文件\n包含 API Key、会话和集控凭证。")
                            .arg(data.profiles.size()).arg(data.pluginFolders.size()).arg(data.files.size()));
        for (const auto& message : data.warnings) dialog->message(message);
        if (!AppUi::run(dialog)) return;
        start(tr("正在压缩和加密…"), [data, secret] { return seal(data.files, secret); }, [this, path](const QByteArray& bytes) {
            atomicWrite(path, bytes);
            complete(this, path);
        });
    });
}

void DataMigrationSettingsTab::restore()
{
    const auto path = QFileDialog::getOpenFileName(this, tr("打开完整备份"), {}, tr("加密备份 (*.ctxbackup)"));
    if (path.isEmpty()) return;
    const auto secret = password(this, false);
    if (secret.isEmpty()) return;
    start(tr("正在解密并校验备份…"), [path, secret] { return openArchive(path, secret); },
          [this, secret](const Backup& data) { previewRestore(data, secret); });
}

void DataMigrationSettingsTab::previewRestore(const Backup& data, const QString& secret)
{
    const auto root = dataRoot();
    auto* dialog = new AppUi::FormDialog(this, tr("选择恢复内容"), tr("继续"));
    dialog->message(tr("%1 · 构建 %2\n%3 个档案，%4 个插件。默认追加档案，其他选项会影响本机数据。")
                        .arg(data.created, data.build.left(10)).arg(data.profiles.size()).arg(data.pluginFolders.size()));
    for (const auto& profile : data.profiles) dialog->message(MigrationReport{profile}.summary());
    auto* profiles = check(dialog, tr("全部课表档案"), true);
    auto* settings = check(dialog, tr("替换应用设置"));
    auto* current = check(dialog, tr("切换到备份中的当前档案"));
    auto* plugins = check(dialog, tr("恢复插件和私有数据，导入后需重新授权启用"));
    auto* agent = check(dialog, tr("替换 AI Agent 配置、草稿和会话"));
    auto* credentials = check(dialog, tr("恢复供应商 API Key"));
    auto* cloud = check(dialog, tr("替换集控配对和设备身份"));
    cloud->setEnabled(data.files.contains(u"cloud/state.json"_s));
    auto* other = check(dialog, tr("追加其他用户文件（已有文件不覆盖）"));
    for (auto* box : {current, cloud}) connect(box, &ElaCheckBox::toggled, profiles, [profiles](bool on) {
        if (on) profiles->setChecked(true);
    });
    for (const auto& warning : data.warnings) dialog->message(warning);
    dialog->submit = [=] {
        if (credentials->isChecked() && !agent->isChecked() && !credentialsMatch(data, ConfigManager::instance().config()))
            return u"供应商 ID 或地址不同，请同时勾选恢复 AI Agent 配置和会话"_s;
        if (!profiles->isChecked() && (current->isChecked() || cloud->isChecked())) return u"切换档案或恢复集控需要导入档案"_s;
        if (!profiles->isChecked() && !settings->isChecked() && !plugins->isChecked() && !agent->isChecked() &&
            !credentials->isChecked() && !other->isChecked()) return u"请至少选择一项"_s;
        return QString();
    };
    if (!AppUi::run(dialog)) return;
    Options o{profiles->isChecked(), settings->isChecked(), current->isChecked(), plugins->isChecked(),
              agent->isChecked(), credentials->isChecked(), cloud->isChecked(), other->isChecked(), {}};
    if (!o.settings && !o.current && !o.plugins && !o.agent && !o.credentials && !o.cloud && !o.other) {
        imported(appendProfiles(data.profiles.values()));
        return;
    }
    if (o.credentials && !AppUi::confirm(this, tr("覆盖 API Key"), tr("仅覆盖与备份中供应商 ID 和地址对应的密钥。确认继续？"))) return;
    if (o.cloud && !AppUi::confirm(this, tr("恢复集控身份"), tr("两台设备使用同一身份会造成同步冲突。请先停用原设备，确认后再继续。"))) return;
    if (o.plugins) {
        const auto& local = ConfigManager::instance().config().pluginConfig.plugins;
        auto* replace = new AppUi::FormDialog(this, tr("审核插件"), tr("确认"));
        replace->message(tr("勾选需要替换的冲突插件。未勾选的冲突项保留本机版本和数据。"));
        QMap<QString, ElaCheckBox*> boxes;
        for (auto it = data.pluginFolders.begin(); it != data.pluginFolders.end(); ++it) {
            if (local.contains(it.key()) || root.exists(u"plugins/"_s + it.value()) || root.exists(u"plugin-data/"_s + it.key()))
                boxes[it.key()] = check(replace, tr("替换 %1").arg(it.key()));
            else replace->message(tr("新增 %1").arg(it.key()));
        }
        if (!AppUi::run(replace)) return;
        for (auto it = boxes.begin(); it != boxes.end(); ++it) if (it.value()->isChecked()) o.replace.insert(it.key());
    }
    if (!AppUi::confirm(this, tr("恢复并重启"), tr("退出后将创建加密回滚记录并应用所选内容。若恢复中断，下次启动需要本次备份密码。"))) return;
    emit restoreRequested([root, data, o, secret] { return Migration::restore(root, data, o, secret); });
}
