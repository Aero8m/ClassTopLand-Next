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
#include <QJsonDocument>
#include <QRegularExpression>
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

int choose(QWidget* parent, const QString& title, const QStringList& options)
{
    auto* dialog = new AppUi::FormDialog(parent, title);
    auto* combo = new ElaComboBox(dialog);
    combo->addItems(options);
    dialog->widget(combo);
    return AppUi::run(dialog) ? combo->currentIndex() : -1;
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

bool preview(QWidget* parent, const QList<MigrationReport>& reports, const QString& action)
{
    auto* dialog = new AppUi::FormDialog(parent, u"迁移预览 · %1 个档案"_s.arg(reports.size()), action);
    for (const auto& item : reports) dialog->message(item.summary());
    return AppUi::run(dialog);
}

bool semester(QWidget* parent, Profile& profile)
{
    if (profile.semesterStartDate.isValid()) return true;
    auto* dialog = new AppUi::FormDialog(parent, profile.name);
    auto* date = dialog->line(u"学期第一天（yyyy-MM-dd）"_s);
    dialog->submit = [date] {
        return QDate::fromString(date->text(), Qt::ISODate).isValid() ? QString() : u"请填写有效的日期"_s;
    };
    if (!AppUi::run(dialog)) return false;
    profile.semesterStartDate = QDate::fromString(date->text(), Qt::ISODate);
    return true;
}

bool selectRules(QWidget* parent, Object& root)
{
    if (root.contains("ClassPlans")) {
        const auto plans = root["ClassPlans"].toObject();
        const auto groups = root["ClassPlanGroups"].toObject();
        QStringList ids, names;
        int cycle = 0;
        for (const auto& item : plans) {
            const auto plan = item.toObject();
            const auto group = plan["AssociatedGroup"].toString();
            if (!ids.contains(group)) {
                ids.append(group);
                names.append(groups[group].toObject()["Name"].toString(group.isEmpty() ? u"默认"_s : group));
            }
            const auto rule = plan["TimeRule"].toObject();
            if (rule["WeekCountDiv"].toInt() && rule["WeekCountDivTotal"].toInt() > 2)
                cycle = qMax(cycle, rule["WeekCountDivTotal"].toInt());
        }
        if (ids.size() <= 1 && !cycle) return true;
        const int index = ids.size() <= 1 ? 0 : choose(parent, u"选择 ClassIsland 课表分组"_s, names);
        if (index < 0) return false;
        int selected = 1;
        if (cycle) {
            require(cycle <= 100, u"轮换周数过大"_s);
            QStringList weeks;
            for (int i = 1; i <= cycle; ++i) weeks.append(u"第 %1 周"_s.arg(i));
            selected = 1 + choose(parent, u"选择代表周，转换为每周课表"_s, weeks);
            if (!selected) return false;
        }
        Object filtered;
        for (auto it = plans.begin(); it != plans.end(); ++it) {
            auto plan = it.value().toObject();
            if (plan["AssociatedGroup"].toString() != ids[index]) continue;
            auto rule = plan["TimeRule"].toObject();
            if (cycle && rule["WeekCountDiv"].toInt()) {
                const int n = rule["WeekCountDivTotal"].toInt(2);
                require(n > 0, u"轮换周次无效"_s);
                if (rule["WeekCountDiv"].toInt() != (selected - 1) % n + 1) continue;
                rule["WeekCountDiv"] = 0;
                plan["TimeRule"] = rule;
            }
            filtered[it.key()] = plan;
        }
        root["ClassPlans"] = filtered;
    } else if (root.contains("meta") && root.contains("days")) {
        const int cycle = root["meta"].toObject()["maxWeekCycle"].toInt(2);
        bool complex = false;
        for (const auto key : {"days", "overrides"})
            for (const QJsonValue item : root[key].toArray())
                complex |= item["weeks"].isArray() || (item["weeks"].isDouble() && cycle != 2);
        if (!complex) return true;
        require(cycle > 0, u"无效的循环周数"_s);
        auto* dialog = new AppUi::FormDialog(parent, u"指定周次或多周循环"_s);
        auto* input = dialog->line(u"选择代表周，转换为每周课表"_s, u"1"_s);
        dialog->submit = [input] { return input->text().toInt() > 0 ? QString() : u"请输入正整数"_s; };
        if (!AppUi::run(dialog)) return false;
        const int week = input->text().toInt();
        for (const auto key : {"days", "overrides"}) {
            Array filtered;
            for (const QJsonValue value : root[key].toArray()) {
                auto item = value.toObject();
                const auto rule = value["weeks"];
                if ((rule.isArray() && !rule.toArray().contains(week)) || (rule.isDouble() && rule.toInt() != (week - 1) % cycle + 1) ||
                    (rule == "odd" && !(week % 2)) || (rule == "even" && week % 2)) continue;
                item["weeks"] = "all";
                filtered.append(item);
            }
            root[key] = filtered;
        }
    }
    return true;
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
    auto* schedules = AppUi::section(layout, tr("课表迁移"));
    const QList<QPair<QString, Format>> formats{
        {tr("ClassTopLand Next"), Format::NativeJson}, {tr("ClassTopLand 旧版"), Format::ClassTopLandTablesJson},
        {tr("ClassIsland"), Format::ClassIsland}, {tr("Class Widgets 1"), Format::ClassWidgets1},
        {tr("Class Widgets 2"), Format::ClassWidgets2}, {tr("CSES"), Format::CsesYaml}};
    for (const auto& pair : formats) {
        auto* line = row(schedules, pair.first);
        action(line, tr("导入"), [this, f = pair.second] { importFiles(f); });
        action(line, tr("导出"), [this, f = pair.second] { exportFiles(f); });
    }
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
    layout->addWidget(AppUi::caption(tr("只导出已保存的数据。导入会追加档案，同名自动编号。不同应用支持的功能不同，请在迁移预览中核对转换提示。"), this));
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

void DataMigrationSettingsTab::importFiles(Format format)
{
    const auto files = QFileDialog::getOpenFileNames(this, tr("导入课表"), {}, format == Format::CsesYaml ?
        tr("CSES (*.yaml *.yml);;所有课表 (*.json *.yaml *.yml)") : tr("JSON (*.json);;所有课表 (*.json *.yaml *.yml)"));
    if (files.isEmpty()) return;
    start(tr("正在识别文件…"), [files] {
        QMap<QString, Object> roots;
        for (const auto& path : files) {
            QFile file(path);
            require(file.open(QIODevice::ReadOnly) && file.size() <= 32 * 1024 * 1024, u"课表无法打开或超过 32 MiB："_s + path);
            if (path.endsWith(u".json"_s, Qt::CaseInsensitive)) roots[path] = QJsonDocument::fromJson(file.readAll()).object();
        }
        return roots;
    }, [this, files](const QMap<QString, Object>& roots) {
        QMap<QString, QByteArray> selections;
        for (auto it = roots.begin(); it != roots.end(); ++it) {
            auto root = it.value();
            if (root.contains("profile") || root.contains("version")) continue;
            if (!selectRules(this, root)) return;
            if (root != it.value()) selections[it.key()] = QJsonDocument(root).toJson();
        }
        start(tr("正在校验 %1 个课表…").arg(files.size()), [files, selections] { return readSchedules(files, selections); },
              [this](QList<MigrationReport> reports) {
            QList<Profile> profiles;
            for (auto& item : reports) {
                if (!item.profile.semesterStartDate.isValid() &&
                    std::any_of(item.profile.schedules.cbegin(), item.profile.schedules.cend(),
                                [](const auto& w) { return w.mode != Mode::All; }) && !semester(this, item.profile)) return;
                profiles.append(item.profile);
            }
            if (preview(this, reports, tr("追加档案"))) imported(appendProfiles(profiles));
        });
    });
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

void DataMigrationSettingsTab::exportFiles(Format format)
{
    auto& manager = ProfileManager::instance();
    QString error;
    const auto list = manager.listProfiles(&error);
    if (!error.isEmpty()) return AppUi::error(this, error);
    auto* dialog = new AppUi::FormDialog(this, tr("选择导出的档案"), tr("预览"));
    auto* all = check(dialog, tr("全选"));
    QList<ElaCheckBox*> choices;
    for (const auto& entry : list) {
        auto* box = check(dialog, entry.name + u" · "_s + entry.id, entry.current && entry.isValid());
        box->setEnabled(entry.isValid());
        if (entry.isValid()) connect(all, &ElaCheckBox::toggled, box, &ElaCheckBox::setChecked);
        choices.append(box);
    }
    dialog->submit = [choices] {
        return std::any_of(choices.begin(), choices.end(), [](auto* box) { return box->isChecked(); }) ? QString() : u"请至少选择一个档案"_s;
    };
    if (!AppUi::run(dialog)) return;
    QStringList ids;
    for (int i = 0; i < list.size(); ++i) if (choices[i]->isChecked()) ids.append(list[i].id);
    QList<Profile> profiles;
    for (const auto& id : ids) {
        Profile profile;
        if (!manager.readProfile(id, profile, &error)) return AppUi::error(this, error);
        if (profile.name.trimmed().isEmpty()) profile.name = id;
        if (format == Format::ClassWidgets2 && !semester(this, profile)) return;
        if ((format == Format::ClassTopLandTablesJson && profile.schedules.size() > 1) ||
            (external(format) && conflicts(profile))) {
            QStringList options;
            for (const auto& week : std::as_const(profile.schedules)) options.append(week.name);
            const int selected = choose(this, tr("%1 · 选择一张周课表导出").arg(profile.name), options);
            if (selected < 0) return;
            const auto selectedWeek = profile.schedules.at(selected);
            profile.schedules = {selectedWeek};
            profile.activeWeekScheduleId.clear();
            profile.dateOverrides.clear();
        }
        profiles.append(profile);
    }
    start(tr("正在转换 %1 个档案…").arg(ids.size()), [profiles, format] { return convertSchedules(profiles, format); },
          [this, format](const QList<MigrationReport>& reports) {
        if (!preview(this, reports, tr("选择位置"))) return;
        const bool yaml = format == Format::CsesYaml, batch = reports.size() > 1;
        const auto ext = yaml ? u".yaml"_s : u".json"_s;
        const auto dir = batch ? QFileDialog::getExistingDirectory(this, tr("导出到文件夹")) : QString();
        if (batch && dir.isEmpty()) return;
        QSet<QString> used;
        QStringList paths;
        for (const auto& item : reports) {
            QString name = item.profile.name;
            name.replace(QRegularExpression(uR"re([\\/:*?"<>|\x00-\x1f])re"_s), u"_"_s);
            if (batch) name = uniqueName(name, used);
            else if (format == Format::ClassTopLandTablesJson) name = u"tables"_s;
            auto path = batch ? QDir(dir).filePath(name + ext) : QFileDialog::getSaveFileName(this, tr("导出课表"),
                            name + ext, yaml ? tr("CSES (*.yaml)") : tr("JSON (*.json)"));
            if (path.isEmpty()) return;
            if (QFileInfo(path).suffix().isEmpty()) path += ext;
            require(!ProfileManager::instance().isManagedExportPath(path), tr("不能覆盖应用管理的档案或配置"));
            require(!batch || !QFileInfo::exists(path), tr("目标已存在，请选择空目录：%1").arg(path));
            paths.append(path);
        }
        for (int i = 0; i < reports.size(); ++i) {
            QString failure;
            if (!ProfileExchange::writeFile(paths[i], reports[i].contents, &failure))
                throw tr("已完成 %1 个，导出失败：%2").arg(i).arg(failure);
        }
        complete(this, batch ? dir : paths.first());
    });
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
