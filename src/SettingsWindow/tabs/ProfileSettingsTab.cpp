#include "ProfileSettingsTab.h"
#include "../../Ui/UiWidgets.h"
#include "../../Core/DataMigration/Converters.h"
#include "../../Core/ProfileManager/ProfileExchange.h"

#include <ElaComboBox.h>
#include <ElaLineEdit.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaTableView.h>
#include <ElaText.h>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QTimer>
#include <QDir>
#include <QHeaderView>
#include <QLayout>
#include <QHash>
#include <QRegularExpression>
#include <QScopedValueRollback>
#include <QShowEvent>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>

namespace {
constexpr qint64 kMaxImportBytes = 32 * 1024 * 1024;

QString sanitizeFileBase(QString name)
{
    name.replace(QRegularExpression(QStringLiteral(R"re([\\/:*?"<>|\x00-\x1f])re")), QStringLiteral("_"));
    return name.trimmed();
}

int chooseOption(QWidget* parent, const QString& title, const QStringList& options)
{
    auto* dialog = new AppUi::FormDialog(parent, title);
    auto* combo = new ElaComboBox(dialog);
    combo->addItems(options);
    dialog->widget(combo);
    return AppUi::run(dialog) ? combo->currentIndex() : -1;
}

bool selectImportRules(QWidget* parent, QJsonObject& root, bool& modified)
{
    modified = false;
    if (root.contains(QStringLiteral("ClassPlans"))) {
        const auto plans = root.value(QStringLiteral("ClassPlans")).toObject();
        const auto groups = root.value(QStringLiteral("ClassPlanGroups")).toObject();
        QStringList ids, names;
        int cycle = 0;
        for (const auto& item : plans) {
            const auto plan = item.toObject();
            const auto group = plan.value(QStringLiteral("AssociatedGroup")).toString();
            if (!ids.contains(group)) {
                ids.append(group);
                names.append(groups.value(group).toObject().value(QStringLiteral("Name"))
                                 .toString(group.isEmpty() ? QStringLiteral("默认") : group));
            }
            const auto rule = plan.value(QStringLiteral("TimeRule")).toObject();
            if (rule.value(QStringLiteral("WeekCountDiv")).toInt() &&
                rule.value(QStringLiteral("WeekCountDivTotal")).toInt() > 2)
                cycle = qMax(cycle, rule.value(QStringLiteral("WeekCountDivTotal")).toInt());
        }
        if (ids.size() <= 1 && !cycle) return true;
        const int index = ids.size() <= 1 ? 0 : chooseOption(parent, QStringLiteral("选择 ClassIsland 课表分组"), names);
        if (index < 0) return false;
        int selected = 1;
        if (cycle) {
            Migration::require(cycle <= 100, QStringLiteral("轮换周数过大"));
            QStringList weeks;
            for (int i = 1; i <= cycle; ++i) weeks.append(QStringLiteral("第 %1 周").arg(i));
            selected = 1 + chooseOption(parent, QStringLiteral("选择代表周，转换为每周课表"), weeks);
            if (!selected) return false;
        }
        QJsonObject filtered;
        for (auto it = plans.begin(); it != plans.end(); ++it) {
            auto plan = it.value().toObject();
            if (plan.value(QStringLiteral("AssociatedGroup")).toString() != ids[index]) continue;
            auto rule = plan.value(QStringLiteral("TimeRule")).toObject();
            if (cycle && rule.value(QStringLiteral("WeekCountDiv")).toInt()) {
                const int n = rule.value(QStringLiteral("WeekCountDivTotal")).toInt(2);
                Migration::require(n > 0, QStringLiteral("轮换周次无效"));
                if (rule.value(QStringLiteral("WeekCountDiv")).toInt() != (selected - 1) % n + 1) continue;
                rule[QStringLiteral("WeekCountDiv")] = 0;
                plan[QStringLiteral("TimeRule")] = rule;
            }
            filtered[it.key()] = plan;
        }
        root[QStringLiteral("ClassPlans")] = filtered;
        modified = true;
    } else if (root.contains(QStringLiteral("meta")) && root.contains(QStringLiteral("days"))) {
        const int cycle = root.value(QStringLiteral("meta")).toObject().value(QStringLiteral("maxWeekCycle")).toInt(2);
        bool complex = false;
        for (const auto key : {"days", "overrides"}) {
            for (const QJsonValue item : root.value(QLatin1String(key)).toArray()) {
                const auto weeks = item.toObject().value(QStringLiteral("weeks"));
                complex |= weeks.isArray() || (weeks.isDouble() && cycle != 2);
            }
        }
        if (!complex) return true;
        Migration::require(cycle > 0, QStringLiteral("无效的循环周数"));
        auto* dialog = new AppUi::FormDialog(parent, QStringLiteral("指定周次或多周循环"));
        auto* input = dialog->line(QStringLiteral("选择代表周，转换为每周课表"), QStringLiteral("1"));
        dialog->submit = [input] {
            return input->text().toInt() > 0 ? QString() : QStringLiteral("请输入正整数");
        };
        const bool accepted = AppUi::run(dialog);
        if (!accepted) return false;
        const int week = input->text().toInt();
        for (const auto key : {"days", "overrides"}) {
            const QString keyName = QLatin1String(key);
            if (!root.contains(keyName)) continue;
            QJsonArray filtered;
            for (const QJsonValue value : root.value(keyName).toArray()) {
                auto item = value.toObject();
                const auto rule = item.value(QStringLiteral("weeks"));
                if ((rule.isArray() && !rule.toArray().contains(week)) ||
                    (rule.isDouble() && rule.toInt() != (week - 1) % cycle + 1) ||
                    (rule == QStringLiteral("odd") && !(week % 2)) ||
                    (rule == QStringLiteral("even") && week % 2)) continue;
                item[QStringLiteral("weeks")] = QStringLiteral("all");
                filtered.append(item);
            }
            root[keyName] = filtered;
        }
        modified = true;
    }
    return true;
}

bool promptSemesterStartDate(QWidget* parent, Profile& profile)
{
    if (profile.semesterStartDate.isValid()) return true;
    auto* dialog = new AppUi::FormDialog(parent, profile.name);
    auto* date = dialog->line(QStringLiteral("学期第一天（yyyy-MM-dd）"));
    dialog->submit = [date] {
        return QDate::fromString(date->text().trimmed(), Qt::ISODate).isValid()
            ? QString() : QStringLiteral("请填写有效的日期");
    };
    const bool accepted = AppUi::run(dialog);
    if (!accepted) return false;
    profile.semesterStartDate = QDate::fromString(date->text().trimmed(), Qt::ISODate);
    return true;
}

QString formatDisplayName(ProfileExchange::Format format)
{
    switch (format) {
    case ProfileExchange::Format::NativeJson: return QStringLiteral("ClassTopLand Next JSON 完整档案");
    case ProfileExchange::Format::ClassTopLandTablesJson: return QStringLiteral("ClassTopLand 旧版 tables.json 课表");
    case ProfileExchange::Format::ClassIsland: return QStringLiteral("ClassIsland");
    case ProfileExchange::Format::ClassWidgets1: return QStringLiteral("Class Widgets 1");
    case ProfileExchange::Format::ClassWidgets2: return QStringLiteral("Class Widgets 2");
    case ProfileExchange::Format::CsesYaml: return QStringLiteral("CSES 课表");
    }
    return {};
}

bool confirmWithDetails(QWidget* parent, const QString& title, const QString& message, const QString& actionText)
{
    auto* dialog = new AppUi::FormDialog(parent, title, actionText);
    auto* details = new ElaScrollArea(dialog);
    details->setWidgetResizable(true);
    AppUi::enableTouchScrolling(details);
    details->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    details->viewport()->setAutoFillBackground(false);
    auto* notice = AppUi::text(message, details);
    notice->setMargin(8);
    notice->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    notice->setAutoFillBackground(false);
    details->setWidget(notice);
    details->setFixedHeight(220);
    dialog->widget(details);
    return AppUi::run(dialog);
}

class ProfileActionLayout final : public QLayout
{
public:
    ProfileActionLayout(int spacing, int groupGap)
        : spacing_(spacing), groupGap_(groupGap)
    {
        setContentsMargins(0, 0, 0, 0);
    }

    ~ProfileActionLayout() override
    {
        while (auto* item = ProfileActionLayout::takeAt(0))
            delete item;
    }

    void addPrimaryWidget(QWidget* widget) { addGroupWidget(widget, primary_); }
    void addSelectionWidget(QWidget* widget) { addGroupWidget(widget, selection_); }
    void setDividerWidget(QWidget* widget)
    {
        if (!widget || dividerItem_) return;
        addChildWidget(widget);
        dividerItem_ = new QWidgetItem(widget);
        items_.append(dividerItem_);
    }

    void addItem(QLayoutItem* item) override
    {
        items_.append(item);
        primary_.append(item);
    }

    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return doLayout(QRect(0, 0, width, 0), true); }
    int count() const override { return items_.size(); }
    QLayoutItem* itemAt(int index) const override { return items_.value(index); }

    QLayoutItem* takeAt(int index) override
    {
        if (index < 0 || index >= items_.size()) return nullptr;
        QLayoutItem* item = items_.takeAt(index);
        primary_.removeAll(item);
        selection_.removeAll(item);
        if (dividerItem_ == item) dividerItem_ = nullptr;
        return item;
    }

    void setGeometry(const QRect& rect) override
    {
        QLayout::setGeometry(rect);
        doLayout(rect, false);
    }

    QSize sizeHint() const override { return minimumSize(); }

    QSize minimumSize() const override
    {
        QSize size;
        for (const auto* group : {&primary_, &selection_}) {
            for (const QLayoutItem* item : *group) {
                if (!item->isEmpty())
                    size = size.expandedTo(itemSize(item));
            }
        }
        const QMargins margins = contentsMargins();
        size += QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
        return size;
    }

private:
    static constexpr int kDividerWidth = 1;

    static QSize itemSize(const QLayoutItem* item)
    {
        return item->sizeHint().expandedTo(item->minimumSize());
    }

    static void setItemGeometry(QLayoutItem* item, const QRect& target)
    {
        if (item->geometry() != target)
            item->setGeometry(target);
    }

    static void hideDivider(QLayoutItem* dividerItem)
    {
        if (!dividerItem) return;
        if (QWidget* widget = dividerItem->widget()) {
            const QRect empty(0, 0, 0, 0);
            if (widget->geometry() != empty)
                widget->setGeometry(empty);
        }
    }

    void addGroupWidget(QWidget* widget, QList<QLayoutItem*>& group)
    {
        addChildWidget(widget);
        auto* item = new QWidgetItem(widget);
        items_.append(item);
        group.append(item);
    }

    int groupWidth(const QList<QLayoutItem*>& group) const
    {
        int width = 0;
        int visible = 0;
        for (const QLayoutItem* item : group) {
            if (item->isEmpty()) continue;
            if (visible > 0) width += spacing_;
            width += itemSize(item).width();
            ++visible;
        }
        return width;
    }

    int groupHeight(const QList<QLayoutItem*>& group) const
    {
        int height = 0;
        for (const QLayoutItem* item : group) {
            if (!item->isEmpty())
                height = qMax(height, itemSize(item).height());
        }
        return height;
    }

    int layoutRow(const QList<QLayoutItem*>& group, int startX, int y, int rowHeight, bool testOnly,
                  int extraWidth = 0) const
    {
        int visible = 0;
        for (const QLayoutItem* item : group) {
            if (!item->isEmpty()) ++visible;
        }
        const int bonusBase = visible > 0 ? extraWidth / visible : 0;
        int bonusRem = visible > 0 ? extraWidth % visible : 0;
        int x = startX;
        for (QLayoutItem* item : group) {
            if (item->isEmpty()) continue;
            QSize size = itemSize(item);
            if (extraWidth > 0) {
                size.rwidth() += bonusBase + (bonusRem > 0 ? 1 : 0);
                if (bonusRem > 0) --bonusRem;
            }
            if (!testOnly) {
                const int offsetY = (rowHeight - size.height()) / 2;
                setItemGeometry(item, QRect(QPoint(x, y + offsetY), size));
            }
            x += size.width() + spacing_;
        }
        return x;
    }

    int layoutFlowGroup(const QList<QLayoutItem*>& group, const QRect& area, int startY, bool testOnly) const
    {
        const int rightLimit = area.x() + area.width();
        int y = startY;
        QList<QLayoutItem*> line;
        int x = area.x();
        int lineHeight = 0;
        bool hasItems = false;

        auto flushLine = [&] {
            if (line.isEmpty()) return;
            layoutRow(line, area.x(), y, lineHeight, testOnly);
            line.clear();
        };

        for (QLayoutItem* item : group) {
            if (item->isEmpty()) continue;
            hasItems = true;
            const QSize size = itemSize(item);
            if (!line.isEmpty() && x + size.width() > rightLimit) {
                flushLine();
                y += lineHeight + spacing_;
                x = area.x();
                lineHeight = 0;
            }
            line.append(item);
            x += size.width() + spacing_;
            lineHeight = qMax(lineHeight, size.height());
        }
        flushLine();
        return hasItems ? y + lineHeight : startY;
    }

    int doLayout(const QRect& rect, bool testOnly) const
    {
        int left = 0, top = 0, right = 0, bottom = 0;
        getContentsMargins(&left, &top, &right, &bottom);
        const QRect area = rect.adjusted(left, top, -right, -bottom);
        const int primaryW = groupWidth(primary_);
        const int selectionW = groupWidth(selection_);
        const bool hasBoth = primaryW > 0 && selectionW > 0;
        const int gap = hasBoth ? (dividerItem_ ? groupGap_ : spacing_ * 2) : 0;

        if (primaryW + gap + selectionW <= area.width()) {
            const int rowHeight = qMax(groupHeight(primary_), groupHeight(selection_));
            layoutRow(primary_, area.x(), area.y(), rowHeight, testOnly);
            if (hasBoth && dividerItem_) {
                if (!testOnly) {
                    const int inset = qMin(6, qMax(0, (rowHeight - 16) / 2));
                    const int dividerX = area.x() + primaryW + (groupGap_ - kDividerWidth) / 2;
                    setItemGeometry(dividerItem_, QRect(dividerX, area.y() + inset,
                                                        kDividerWidth, qMax(1, rowHeight - inset * 2)));
                }
            } else if (!testOnly) {
                hideDivider(dividerItem_);
            }
            const int selectionX = area.x() + (primaryW > 0 ? primaryW + gap : 0);
            layoutRow(selection_, selectionX, area.y(), rowHeight, testOnly);
            return area.y() + rowHeight + bottom - rect.y();
        }

        if (!testOnly) hideDivider(dividerItem_);
        const int alignExtra = (hasBoth && primaryW <= area.width() && selectionW <= area.width() &&
                                selectionW > primaryW)
            ? (selectionW - primaryW)
            : 0;
        int y = area.y();
        if (alignExtra > 0) {
            const int rowHeight = groupHeight(primary_);
            layoutRow(primary_, area.x(), y, rowHeight, testOnly, alignExtra);
            y += rowHeight;
        } else {
            y = layoutFlowGroup(primary_, area, y, testOnly);
        }
        if (hasBoth) y += spacing_;
        y = layoutFlowGroup(selection_, area, y, testOnly);
        return y + bottom - rect.y();
    }

    QList<QLayoutItem*> items_;
    QList<QLayoutItem*> primary_;
    QList<QLayoutItem*> selection_;
    QLayoutItem* dividerItem_ = nullptr;
    int spacing_;
    int groupGap_;
};
}

ProfileSettingsTab::ProfileSettingsTab(QWidget* parent) : ElaScrollPage(parent)
{
    using namespace AppUi;
    auto* layout = page(this, tr("档案管理"));
    auto* controls = section(layout, tr("档案操作"));
    auto* actionHost = controls->parentWidget();
    auto* actions = new ProfileActionLayout(Metrics::ActionSpacing, Metrics::ActionSpacing * 2 + 9);
    add_ = button(tr("添加档案"), actionHost, true);
    import_ = button(tr("导入档案"), actionHost);
    export_ = button(tr("导出档案"), actionHost);
    edit_ = compactButton(tr("编辑当前档案"), actionHost);
    switch_ = compactButton(tr("切换并重启"), actionHost);
    schedule_ = compactButton(tr("设为定时档案…"), actionHost);
    delete_ = compactButton(tr("删除"), actionHost);
    import_->setToolTip(tr("支持 ClassTopLand Next、旧版课表、ClassIsland、Class Widgets 1/2 和 CSES；导入为新档案"));
    export_->setToolTip(tr("导出选中档案已保存的内容，支持 ClassTopLand Next、旧版课表、ClassIsland、Class Widgets 1/2 和 CSES"));
    edit_->setToolTip(tr("其他档案需先切换后编辑"));
    schedule_->setToolTip(tr("为选中档案预设自动生效时段（不依赖集控）"));
    add_->setObjectName(QStringLiteral("addProfile"));
    import_->setObjectName(QStringLiteral("importProfile"));
    export_->setObjectName(QStringLiteral("exportProfile"));
    edit_->setObjectName(QStringLiteral("editCurrentProfile"));
    switch_->setObjectName(QStringLiteral("switchProfile"));
    schedule_->setObjectName(QStringLiteral("scheduleProfile"));
    delete_->setObjectName(QStringLiteral("deleteProfile"));
    for (auto* action : {add_, import_, export_}) actions->addPrimaryWidget(action);
    auto* actionDivider = divider(Qt::Vertical, actionHost);
    actionDivider->setMinimumSize(0, 0);
    actionDivider->setMaximumSize(1, QWIDGETSIZE_MAX);
    actionDivider->setGeometry(0, 0, 0, 0);
    actions->setDividerWidget(actionDivider);
    for (auto* action : {edit_, switch_, schedule_, delete_}) actions->addSelectionWidget(action);
    controls->addLayout(actions);
    auto* listSection = section(layout, tr("档案列表"));
    table_ = table(listSection, {tr("档案名称"), tr("文件名"), tr("状态")}, model_);
    table_->setObjectName(QStringLiteral("profileList"));
    table_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    table_->horizontalHeader()->resizeSection(2, 136);
    table_->setAccessibleName(tr("档案列表"));
    table_->setMinimumHeight(220);
    status_ = caption({}, this);
    status_->setObjectName(QStringLiteral("profileListStatus"));
    listSection->addWidget(status_);
    layout->addStretch();
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &ProfileSettingsTab::updateActions);
    connect(add_, &ElaPushButton::clicked, this, &ProfileSettingsTab::addProfile);
    connect(edit_, &ElaPushButton::clicked, this, &ProfileSettingsTab::profileEditorRequested);
    connect(switch_, &ElaPushButton::clicked, this, &ProfileSettingsTab::switchProfile);
    connect(schedule_, &ElaPushButton::clicked, this, [this] {
        const int index = selectedIndex();
        if (busy_ || index < 0 || !entries_[index].isValid()) return;
        emit scheduleProfileRequested(entries_[index].id);
    });
    connect(delete_, &ElaPushButton::clicked, this, &ProfileSettingsTab::deleteProfile);
    connect(import_, &ElaPushButton::clicked, this, &ProfileSettingsTab::importProfile);
    connect(export_, &ElaPushButton::clicked, this, &ProfileSettingsTab::exportProfile);
    updateActions();
}

int ProfileSettingsTab::selectedIndex() const
{
    const int index = AppUi::selected(table_);
    return index >= 0 && index < entries_.size() ? index : -1;
}

void ProfileSettingsTab::scheduleRefresh()
{
    if (refreshPending_) return;
    refreshPending_ = true;
    QTimer::singleShot(0, this, [this] {
        if (refreshPending_ && isVisible()) refreshProfiles();
        refreshPending_ = false;
    });
}

void ProfileSettingsTab::refreshProfiles(const QString& selectedId)
{
    refreshPending_ = false;
    QString selection = selectedId;
    const int oldIndex = selectedIndex();
    if (selection.isEmpty() && oldIndex >= 0) selection = entries_[oldIndex].id;
    QString error;
    entries_ = ProfileManager::instance().listProfiles(&error);
    model_->removeRows(0, model_->rowCount());
    int selectedRow = -1, currentRow = -1;
    for (int i = 0; i < entries_.size(); ++i) {
        const auto& entry = entries_[i];
        QString state = entry.current ? tr("当前使用") : tr("可切换");
        if (!entry.isValid()) state = entry.current ? tr("当前使用 · 文件异常") : tr("文件异常");
        AppUi::appendRow(model_, {entry.name, QFileInfo(entry.filePath).fileName(), state}, i);
        model_->item(i, 0)->setToolTip(entry.name + QLatin1Char('\n') + entry.filePath);
        if (!entry.isValid()) model_->item(i, 2)->setToolTip(entry.error);
        if (entry.id == selection) selectedRow = i;
        if (entry.current) currentRow = i;
    }
    if (selectedRow < 0) selectedRow = currentRow >= 0 ? currentRow : (entries_.isEmpty() ? -1 : 0);
    if (selectedRow >= 0) AppUi::select(table_, selectedRow);
    status_->setText(!error.isEmpty() ? tr("读取档案列表失败：%1").arg(error)
                       : entries_.isEmpty() ? tr("暂无档案")
                                            : tr("共 %1 个档案").arg(entries_.size()));
    updateActions();
}

void ProfileSettingsTab::showEvent(QShowEvent* event)
{
    ElaScrollPage::showEvent(event);
    // Ela marks the navigation host while restoring the real page after its snapshot.
    constexpr auto transitionRestore = "ElaPageTransitionRestore";
    const auto* host = parentWidget();
    if (property(transitionRestore).toBool() || (host && host->property(transitionRestore).toBool())) return;
    refreshProfiles();
}

void ProfileSettingsTab::updateActions()
{
    const int index = selectedIndex();
    const bool other = index >= 0 && !entries_[index].current;
    add_->setEnabled(!busy_);
    edit_->setEnabled(!busy_ && !ProfileManager::instance().filePath().isEmpty());
    switch_->setEnabled(!busy_ && other && entries_[index].isValid());
    schedule_->setEnabled(!busy_ && index >= 0 && entries_[index].isValid());
    delete_->setEnabled(!busy_ && other);
    import_->setEnabled(!busy_ && !ProfileManager::instance().filePath().isEmpty());
    export_->setEnabled(!busy_ && index >= 0 && entries_[index].isValid());
}

void ProfileSettingsTab::showError(const QString& message)
{
    AppUi::error(this, message);
}

void ProfileSettingsTab::addProfile()
{
    if (busy_) return;
    {
        QScopedValueRollback<bool> guard(busy_, true);
        updateActions();
        auto* dialog = new AppUi::FormDialog(this, tr("添加档案"), tr("创建"));
        auto* name = dialog->line(tr("档案名称"));
        name->setObjectName(QStringLiteral("newProfileName"));
        auto* mode = new ElaComboBox(dialog);
        mode->setObjectName(QStringLiteral("newProfileMode"));
        mode->addItems({tr("空白档案"), tr("复制当前已保存档案")});
        dialog->field(tr("创建方式"), mode);
        dialog->message(tr("创建后不会自动切换。复制仅使用已保存内容，不包含编辑窗口中的未保存更改。"));
        QString createdId;
        dialog->submit = [&] {
            QString error;
            ProfileManager::instance().createProfile(name->text(), mode->currentIndex() == 1, createdId, &error);
            return error;
        };
        const bool confirmed = AppUi::run(dialog);
        if (confirmed) refreshProfiles(createdId);
    }
    updateActions();
}
void ProfileSettingsTab::deleteProfile()
{
    const int index = selectedIndex();
    if (busy_ || index < 0 || entries_[index].current) return;
    const auto entry = entries_[index];
    {
        QScopedValueRollback<bool> guard(busy_, true);
        updateActions();
        if (AppUi::confirm(this, tr("删除档案"),
                tr("确定永久删除档案“%1”？\n文件：%2\n此操作无法撤销。")
                    .arg(entry.name, QFileInfo(entry.filePath).fileName()))) {
            QString error;
            if (ProfileManager::instance().removeProfile(entry.id, &error)) refreshProfiles();
            else showError(tr("删除失败：%1").arg(error));
        }
    }
    updateActions();
}

void ProfileSettingsTab::switchProfile()
{
    const int index = selectedIndex();
    if (busy_ || index < 0 || entries_[index].current || !entries_[index].isValid()) return;
    const auto entry = entries_[index];
    {
        QScopedValueRollback<bool> guard(busy_, true);
        updateActions();
        if (AppUi::confirm(this, tr("切换档案"),
                tr("切换到档案“%1”需要立即重启应用。\n如有未保存更改，将先询问如何处理。\n确定切换并重启？").arg(entry.name)))
            emit profileSwitchRequested(entry.id);
    }
    updateActions();
}

void ProfileSettingsTab::importProfile()
{
    if (busy_) return;
    {
        QScopedValueRollback<bool> guard(busy_, true);
        updateActions();
        auto operation = [&] {
            QFileDialog picker(this, tr("导入档案"));
            picker.setObjectName(QStringLiteral("importProfileFile"));
            picker.setFileMode(QFileDialog::ExistingFile);
            picker.setNameFilters({tr("所有支持的课表 (*.json *.yaml *.yml)"),
                                   tr("JSON 档案或第三方课表 (*.json)"),
                                   tr("CSES 课表 (*.yaml *.yml)")});
            if (picker.exec() != QDialog::Accepted) return;
            const QString path = picker.selectedFiles().value(0);
            const QString suffix = QFileInfo(path).suffix().toLower();
            if (suffix != QStringLiteral("json") && suffix != QStringLiteral("yaml") && suffix != QStringLiteral("yml")) {
                showError(tr("请选择 JSON 或 YAML 文件。")); return;
            }
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                showError(tr("导入失败：%1").arg(file.errorString())); return;
            }
            if (file.size() > kMaxImportBytes) {
                showError(tr("导入失败：文件超过 32 MiB 上限。")); return;
            }
            const QByteArray rawBytes = file.readAll();
            if (file.error() != QFileDevice::NoError) {
                showError(tr("导入失败：%1").arg(file.errorString())); return;
            }
            file.close();

            ProfileExchange::Format format = ProfileExchange::Format::NativeJson;
            Profile candidate;
            QStringList warnings;
            QString error;
            bool filtered = false;
            if (suffix == QStringLiteral("json")) {
                QJsonParseError parseError;
                const auto doc = QJsonDocument::fromJson(rawBytes, &parseError);
                if (parseError.error == QJsonParseError::NoError && doc.isObject()) {
                    QJsonObject root = doc.object();
                    if (!root.contains(QStringLiteral("profile")) && !root.contains(QStringLiteral("version"))) {
                        try {
                            if (!selectImportRules(this, root, filtered)) return;
                        } catch (const QString& message) {
                            showError(tr("导入失败：%1").arg(message)); return;
                        }
                        if (filtered) {
                            format = root.contains(QStringLiteral("ClassPlans"))
                                ? ProfileExchange::Format::ClassIsland
                                : ProfileExchange::Format::ClassWidgets2;
                            const QByteArray data = QJsonDocument(root).toJson();
                            if (!ProfileExchange::decode(data, format, candidate, &warnings, &error)) {
                                showError(tr("导入失败：%1").arg(error)); return;
                            }
                            if (format != ProfileExchange::Format::ClassIsland || candidate.name == QStringLiteral("未命名"))
                                candidate.name = QFileInfo(path).completeBaseName();
                            if (!ProfileExchange::validateTransfer(candidate, &error)) {
                                showError(tr("导入失败：%1").arg(error)); return;
                            }
                            warnings.append(tr("已按选择的分组或周次筛选课表"));
                        }
                    }
                }
            }
            if (!filtered && !ProfileExchange::readImportFile(path, candidate, format, &warnings, &error)) {
                showError(tr("导入失败：%1").arg(error)); return;
            }

            auto* dialog = new AppUi::FormDialog(this, tr("导入档案"), tr("导入"));
            auto* name = dialog->line(tr("档案名称"), candidate.name);
            name->setObjectName(QStringLiteral("importProfileName"));
            const bool needSemesterHint = !candidate.semesterStartDate.isValid() &&
                std::any_of(candidate.schedules.cbegin(), candidate.schedules.cend(),
                            [](const auto& w) { return w.mode != WeekScheduleMode::All; });
            ElaLineEdit* semesterDate = nullptr;
            if (needSemesterHint) {
                semesterDate = dialog->line(tr("学期第一天（yyyy-MM-dd，可选）"));
                semesterDate->setObjectName(QStringLiteral("importSemesterStartDate"));
            }
            QString message = tr("识别格式：%1\n%2 个科目 · %3 条时间线 · %4 张周课表\n导入后创建新档案，不会自动切换或覆盖已有档案。")
                                  .arg(formatDisplayName(format))
                                  .arg(candidate.subjects.size())
                                  .arg(candidate.timeLines.size())
                                  .arg(candidate.schedules.size());
            if (format == ProfileExchange::Format::ClassTopLandTablesJson)
                message += tr("\n常规课表按全部周次导入；缺失星期补为空课表，科目自动生成，教师为空，不生成时间线。暂不支持非空附加课表。");
            if (format == ProfileExchange::Format::CsesYaml)
                message += tr("\nCSES 教室字段将被忽略。");
            if (needSemesterHint)
                message += tr("\n检测到单双周课表，留空可在导入后于“基本信息”中设置学期第一天。");
            if (!warnings.isEmpty()) message += QLatin1Char('\n') + warnings.join(QLatin1Char('\n'));
            dialog->message(message);
            QString createdId;
            dialog->submit = [&] {
                candidate.name = name->text().trimmed();
                if (semesterDate) {
                    const QString text = semesterDate->text().trimmed();
                    if (!text.isEmpty()) {
                        const QDate parsed = QDate::fromString(text, Qt::ISODate);
                        if (!parsed.isValid() || parsed.toString(Qt::ISODate) != text)
                            return tr("学期第一天请填写有效的 yyyy-MM-dd 日期，或留空");
                        candidate.semesterStartDate = parsed;
                    } else {
                        candidate.semesterStartDate = {};
                    }
                }
                QString failure;
                if (!ProfileExchange::validateTransfer(candidate, &failure)) return failure;
                ProfileManager::instance().createProfile(candidate, createdId, &failure);
                return failure;
            };
            const bool confirmed = AppUi::run(dialog);
            if (confirmed) {
                refreshProfiles(createdId);
                ElaMessageBar::success(ElaMessageBarType::TopRight, tr("导入成功"), tr("已创建档案“%1”。").arg(candidate.name), 4000, window());
            }
        };
        operation();
    }
    updateActions();
}

void ProfileSettingsTab::exportProfile()
{
    const int index = selectedIndex();
    if (busy_ || index < 0 || !entries_[index].isValid()) return;
    const auto entry = entries_[index];
    {
        QScopedValueRollback<bool> guard(busy_, true);
        updateActions();
        auto operation = [&] {
            QFileDialog picker(this, tr("导出档案"));
            picker.setObjectName(QStringLiteral("exportProfileFile"));
            picker.setAcceptMode(QFileDialog::AcceptSave);
            picker.setFileMode(QFileDialog::AnyFile);
            const QString nativeFilter = tr("ClassTopLand Next 档案 (*.json)");
            const QString tablesFilter = tr("ClassTopLand 旧版课表 (*.json)");
            const QString islandFilter = tr("ClassIsland 课表 (*.json)");
            const QString cw1Filter = tr("Class Widgets 1 课表 (*.json)");
            const QString cw2Filter = tr("Class Widgets 2 课表 (*.json)");
            const QString csesFilter = tr("CSES 课表 (*.yaml *.yml)");
            picker.setNameFilters({nativeFilter, tablesFilter, islandFilter, cw1Filter, cw2Filter, csesFilter});
            picker.setDefaultSuffix(QStringLiteral("json"));
            const QString defaultBase = sanitizeFileBase(entry.name).isEmpty() ? entry.id : sanitizeFileBase(entry.name);
            picker.selectFile(defaultBase + QStringLiteral(".json"));
            connect(&picker, &QFileDialog::filterSelected, &picker, [&picker, csesFilter, tablesFilter, defaultBase](const QString& filter) {
                const bool yaml = filter == csesFilter;
                picker.setDefaultSuffix(yaml ? QStringLiteral("yaml") : QStringLiteral("json"));
                if (filter == tablesFilter) {
                    picker.selectFile(picker.directory().filePath(QStringLiteral("tables.json")));
                    return;
                }
                const auto files = picker.selectedFiles();
                const QString base = files.isEmpty() ? defaultBase : QFileInfo(files.first()).completeBaseName();
                picker.selectFile((base.isEmpty() ? defaultBase : base) + QLatin1Char('.') + picker.defaultSuffix());
            });
            if (picker.exec() != QDialog::Accepted) return;
            QString path = picker.selectedFiles().value(0);
            const QString selectedFilter = picker.selectedNameFilter();
            const ProfileExchange::Format format = selectedFilter == tablesFilter ? ProfileExchange::Format::ClassTopLandTablesJson
                : selectedFilter == islandFilter ? ProfileExchange::Format::ClassIsland
                : selectedFilter == cw1Filter ? ProfileExchange::Format::ClassWidgets1
                : selectedFilter == cw2Filter ? ProfileExchange::Format::ClassWidgets2
                : selectedFilter == csesFilter ? ProfileExchange::Format::CsesYaml
                : ProfileExchange::Format::NativeJson;
            const bool cses = format == ProfileExchange::Format::CsesYaml;
            const bool tables = format == ProfileExchange::Format::ClassTopLandTablesJson;
            if (QFileInfo(path).suffix().isEmpty()) path += cses ? QStringLiteral(".yaml") : QStringLiteral(".json");
            const QString suffix = QFileInfo(path).suffix().toLower();
            if ((!cses && suffix != QStringLiteral("json")) ||
                (cses && suffix != QStringLiteral("yaml") && suffix != QStringLiteral("yml"))) {
                showError(tr("文件扩展名与选中的导出格式不一致。")); return;
            }
            auto& manager = ProfileManager::instance();
            if (manager.isManagedExportPath(path)) {
                showError(tr("不能覆盖应用配置或受管理的档案文件，请选择其他位置。")); return;
            }
            Profile candidate;
            QByteArray contents;
            QStringList warnings;
            QString error;
            if (!manager.readProfile(entry.id, candidate, &error) ||
                !ProfileExchange::validateTransfer(candidate, &error)) {
                showError(tr("导出失败：%1").arg(error)); return;
            }
            if (candidate.name.trimmed().isEmpty()) candidate.name = entry.id;
            if (format == ProfileExchange::Format::ClassWidgets2 && !promptSemesterStartDate(this, candidate)) return;
            if (Migration::external(format) && Migration::conflicts(candidate)) {
                QStringList options;
                QHash<QString, int> nameCounts;
                for (const auto& week : candidate.schedules) ++nameCounts[week.name];
                for (int i = 0; i < candidate.schedules.size(); ++i) {
                    const auto& week = candidate.schedules[i];
                    options.append(nameCounts.value(week.name) > 1
                        ? tr("%1（第 %2 项）").arg(week.name).arg(i + 1) : week.name);
                }
                const int selected = chooseOption(this, tr("%1 · 选择一张周课表导出").arg(candidate.name), options);
                if (selected < 0) return;
                const auto selectedWeek = candidate.schedules.at(selected);
                candidate.schedules = {selectedWeek};
                candidate.activeWeekScheduleId.clear();
                candidate.dateOverrides.clear();
            }
            if (tables) {
                if (candidate.schedules.isEmpty()) { showError(tr("没有可导出的周课表。")); return; }
                auto* dialog = new AppUi::FormDialog(this, tr("导出 ClassTopLand 课表"), tr("导出"));
                auto* weeks = new ElaComboBox(dialog);
                weeks->setObjectName(QStringLiteral("exportTablesWeekSchedule"));
                QHash<QString, int> nameCounts;
                for (const auto& week : candidate.schedules) ++nameCounts[week.name];
                int defaultIndex = 0;
                for (int i = 0; i < candidate.schedules.size(); ++i) {
                    const auto& week = candidate.schedules[i];
                    const QString label = nameCounts.value(week.name) > 1 ? tr("%1（第 %2 项）").arg(week.name).arg(i + 1) : week.name;
                    weeks->addItem(label, week.id);
                    weeks->setItemData(i, week.id, Qt::ToolTipRole);
                    if (week.id == candidate.activeWeekScheduleId) defaultIndex = i;
                }
                weeks->setCurrentIndex(defaultIndex);
                dialog->field(tr("周课表"), weeks);
                auto* details = new ElaScrollArea(dialog);
                details->setWidgetResizable(true);
                AppUi::enableTouchScrolling(details);
                details->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
                details->viewport()->setAutoFillBackground(false);
                auto* notice = AppUi::text({}, details);
                notice->setObjectName(QStringLiteral("exportTablesWarnings"));
                notice->setMargin(8);
                notice->setAlignment(Qt::AlignLeft | Qt::AlignTop);
                details->setWidget(notice);
                notice->setAutoFillBackground(false);
                dialog->field(tr("转换说明"), details);
                details->setFixedHeight(220);
                QString conversionError;
                auto preview = [&] {
                    const bool valid = ProfileExchange::serialize(candidate, format, contents, &warnings, &conversionError,
                                                                   weeks->currentData().toString());
                    notice->setText(valid ? warnings.join(QLatin1Char('\n')) : tr("无法导出：%1").arg(conversionError));
                    for (auto* action : dialog->findChildren<ElaPushButton*>())
                        if (action->text() == tr("导出")) action->setEnabled(valid);
                    details->ensureVisible(0, 0);
                };
                const auto previewConnection = connect(weeks, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog, preview);
                preview();
                dialog->submit = [&] { return conversionError; };
                const bool confirmed = AppUi::run(dialog);
                disconnect(previewConnection);
                if (!confirmed) return;
            } else if (!ProfileExchange::serialize(candidate, format, contents, &warnings, &error)) {
                showError(tr("导出失败：%1").arg(error)); return;
            } else if (format != ProfileExchange::Format::NativeJson) {
                QString message = cses
                    ? tr("将导出整个档案的科目与日课表。\nCSES 不保存档案名称、周课表分组名称和 ID、时间线及当前周课表选择。完整备份请使用 JSON。")
                    : tr("导出格式：%1\n%2 个科目 · %3 张周课表\n不同应用支持的功能不同，完整备份请使用 ClassTopLand Next JSON 档案。")
                          .arg(formatDisplayName(format))
                          .arg(candidate.subjects.size())
                          .arg(candidate.schedules.size());
                if (!warnings.isEmpty()) message += QLatin1Char('\n') + warnings.join(QLatin1Char('\n'));
                if (!confirmWithDetails(this, tr("导出 %1").arg(formatDisplayName(format)), message, tr("导出"))) return;
            }
            // Recheck after the confirmation's nested event loop.
            if (manager.isManagedExportPath(path)) { showError(tr("不能覆盖应用配置或受管理的档案文件，请选择其他位置。")); return; }
            if (!ProfileExchange::writeFile(path, contents, &error)) { showError(tr("导出失败：%1").arg(error)); return; }
            ElaMessageBar::success(ElaMessageBarType::TopRight, tr("导出成功"), tr("已导出档案“%1”。").arg(candidate.name), 4000, window());
        };
        operation();
    }
    updateActions();
}
