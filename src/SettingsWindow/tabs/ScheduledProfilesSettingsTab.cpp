#include "ScheduledProfilesSettingsTab.h"
#include "ScheduledProfileDialog.h"

#include "../../Core/CloudSync/CloudScheduledProfiles.h"
#include "../../Core/ProfileManager/ProfileManager.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileCoordinator.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileTypes.h"
#include "../../Ui/UiWidgets.h"

#include <ElaComboBox.h>
#include <ElaFlowLayout.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaTableView.h>
#include <ElaText.h>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QShowEvent>
#include <QStandardItemModel>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace {

enum class FilterKind {
    All,
    Upcoming,
    Active,
    Ended,
    Canceled,
    Abnormal
};

QString formatWindow(const QDateTime& startUtc, const QDateTime& endUtc)
{
    return QStringLiteral("%1 — %2")
        .arg(startUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")),
             endUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")));
}

QString formatFullTime(const QDateTime& utc)
{
    return utc.isValid()
        ? utc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
        : QObject::tr("—");
}

} // namespace

ScheduledProfilesSettingsTab::ScheduledProfilesSettingsTab(LocalScheduledProfiles* local,
                                                           CloudScheduledProfiles* cloud,
                                                           ScheduledProfileCoordinator* coordinator,
                                                           QWidget* parent)
    : ElaScrollPage(parent), local_(local), cloud_(cloud), coordinator_(coordinator)
{
    using namespace AppUi;
    setObjectName(QStringLiteral("scheduledProfilesSettingsTab"));
    auto* layout = page(this, tr("定时档案"));

    // Corrupt manifest warning banner (hidden unless manifest.json is corrupt)
    auto* corruptLayout = card(layout, tr("本地定时档案清单异常"));
    corruptCard_ = corruptLayout->parentWidget();
    corruptMessage_ = errorText({}, this);
    corruptMessage_->setObjectName(QStringLiteral("scheduledCorruptMessage"));
    corruptLayout->addWidget(corruptMessage_);
    auto* corruptActions = new QHBoxLayout;
    resetCorruptButton_ = button(tr("备份损坏文件并重置"), this);
    resetCorruptButton_->setObjectName(QStringLiteral("scheduledResetCorrupt"));
    corruptActions->addWidget(resetCorruptButton_);
    corruptActions->addStretch();
    corruptLayout->addLayout(corruptActions);
    corruptCard_->hide();

    // Active status card
    auto* statusLayout = section(layout, tr("当前状态"));
    activeStatus_ = text(tr("当前使用日常档案"), this, Metrics::SectionTitleSize);
    activeStatus_->setObjectName(QStringLiteral("scheduledActiveStatus"));
    activeDetail_ = caption({}, this);
    activeDetail_->setObjectName(QStringLiteral("scheduledActiveDetail"));
    statusLayout->addWidget(activeStatus_);
    statusLayout->addWidget(activeDetail_);
    auto* activeActions = new QHBoxLayout;
    endActiveButton_ = button(tr("立即结束当前本地计划"), this);
    endActiveButton_->setObjectName(QStringLiteral("scheduledEndActiveNow"));
    endActiveButton_->hide();
    activeActions->addWidget(endActiveButton_);
    activeActions->addStretch();
    statusLayout->addLayout(activeActions);

    // Local actions card
    auto* controls = section(layout, tr("操作与筛选"));
    auto* actions = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    actions->setIsAnimation(false);
    createButton_ = button(tr("新建定时档案"), this, true);
    editButton_ = button(tr("编辑"), this);
    refreshSnapButton_ = button(tr("更新快照"), this);
    cancelButton_ = button(tr("取消计划"), this);
    duplicateButton_ = button(tr("再排一次"), this);
    deleteButton_ = button(tr("删除记录"), this);
    createButton_->setObjectName(QStringLiteral("scheduledCreate"));
    editButton_->setObjectName(QStringLiteral("scheduledEdit"));
    refreshSnapButton_->setObjectName(QStringLiteral("scheduledRefreshSnap"));
    cancelButton_->setObjectName(QStringLiteral("scheduledCancel"));
    duplicateButton_->setObjectName(QStringLiteral("scheduledDuplicate"));
    deleteButton_->setObjectName(QStringLiteral("scheduledDelete"));
    for (auto* btn : {createButton_, editButton_, refreshSnapButton_, cancelButton_, duplicateButton_, deleteButton_})
        actions->addWidget(btn);
    controls->addLayout(actions);

    auto* filterRow = new QHBoxLayout;
    filterRow->setSpacing(Metrics::ActionSpacing);
    filterRow->addWidget(caption(tr("状态筛选："), this));
    filterCombo_ = new ElaComboBox(this);
    filterCombo_->setObjectName(QStringLiteral("scheduledFilter"));
    filterCombo_->addItem(tr("全部"), static_cast<int>(FilterKind::All));
    filterCombo_->addItem(tr("待生效"), static_cast<int>(FilterKind::Upcoming));
    filterCombo_->addItem(tr("生效中"), static_cast<int>(FilterKind::Active));
    filterCombo_->addItem(tr("已结束"), static_cast<int>(FilterKind::Ended));
    filterCombo_->addItem(tr("已取消"), static_cast<int>(FilterKind::Canceled));
    filterCombo_->addItem(tr("异常（失败/错过）"), static_cast<int>(FilterKind::Abnormal));
    filterRow->addWidget(filterCombo_);
    filterRow->addStretch();
    controls->addLayout(filterRow);

    // Local table
    auto* listSection = section(layout, tr("本地定时档案"));
    localTable_ = table(listSection,
                        {tr("标题"), tr("来源档案"), tr("生效时段"), tr("规则策略"), tr("状态")},
                        localModel_);
    localTable_->setObjectName(QStringLiteral("scheduledLocalList"));
    localTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    localTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    localTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    localTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    localTable_->horizontalHeader()->resizeSection(3, 108);
    localTable_->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    localTable_->setMinimumHeight(220);
    listStatus_ = caption({}, this);
    listStatus_->setObjectName(QStringLiteral("scheduledListStatus"));
    listSection->addWidget(listStatus_);

    // Read-only cloud scheduled profiles section (shown only when entries exist)
    auto* cloudGroup = new SettingsSection;
    cloudGroup->setTitle(tr("集控定时档案（只读）"));
    layout->addWidget(cloudGroup);
    cloudSectionWidget_ = cloudGroup;
    auto* cloudSection = cloudGroup->bodyLayout();
    cloudSection->addWidget(caption(
        tr("由集控服务器下发并自动预缓存。集控计划与本地计划重叠时优先执行集控计划；如需调整请联系管理员。"), this));
    cloudTable_ = table(cloudSection, {tr("标题"), tr("生效时段"), tr("规则策略"), tr("缓存状态")}, cloudModel_);
    cloudTable_->setObjectName(QStringLiteral("scheduledCloudList"));
    cloudTable_->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    cloudTable_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    cloudTable_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Fixed);
    cloudTable_->horizontalHeader()->resizeSection(2, 108);
    cloudTable_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Fixed);
    cloudTable_->horizontalHeader()->resizeSection(3, 110);
    cloudTable_->setMinimumHeight(140);
    cloudSectionWidget_->hide();

    layout->addWidget(caption(
        tr("创建本地定时档案时将固化一份档案快照，之后修改或删除来源档案不会影响已排期计划；"
           "计划结束或取消后自动清理快照文件，保留最近 %1 条历史元数据。")
            .arg(ScheduledProfiles::kMaxHistoryEntries), this));
    layout->addStretch();

    connect(createButton_, &ElaPushButton::clicked, this, [this] { createEntry(); });
    connect(editButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::editSelected);
    connect(refreshSnapButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::refreshSelectedSnapshot);
    connect(cancelButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::cancelSelected);
    connect(duplicateButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::duplicateSelected);
    connect(deleteButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::deleteSelected);
    connect(endActiveButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::endSelectedNow);
    connect(resetCorruptButton_, &ElaPushButton::clicked, this, &ScheduledProfilesSettingsTab::resetCorrupt);
    connect(filterCombo_, qOverload<int>(&ElaComboBox::currentIndexChanged), this, [this] { refresh(); });
    connect(localTable_->selectionModel(), &QItemSelectionModel::selectionChanged,
            this, &ScheduledProfilesSettingsTab::updateActions);
    connect(localTable_, &ElaTableView::doubleClicked, this, [this] { showDetails(); });

    if (local_) connect(local_, &LocalScheduledProfiles::changed, this, &ScheduledProfilesSettingsTab::scheduleRefresh);
    if (cloud_) connect(cloud_, &CloudScheduledProfiles::changed, this, &ScheduledProfilesSettingsTab::scheduleRefresh);
    if (coordinator_) connect(coordinator_, &ScheduledProfileCoordinator::changed, this, &ScheduledProfilesSettingsTab::scheduleRefresh);

    refresh();
}

void ScheduledProfilesSettingsTab::scheduleRefresh()
{
    if (refreshPending_) return;
    refreshPending_ = true;
    QTimer::singleShot(0, this, [this] {
        if (refreshPending_ && isVisible()) refresh();
        refreshPending_ = false;
    });
}

void ScheduledProfilesSettingsTab::showEvent(QShowEvent* event)
{
    ElaScrollPage::showEvent(event);
    constexpr auto transitionRestore = "ElaPageTransitionRestore";
    const auto* host = parentWidget();
    if (property(transitionRestore).toBool() || (host && host->property(transitionRestore).toBool())) return;
    refresh();
}

void ScheduledProfilesSettingsTab::openCreateForProfile(const QString& profileId)
{
    QTimer::singleShot(0, this, [this, profileId] {
        if (!isVisible()) return;
        createEntry(profileId);
    });
}

int ScheduledProfilesSettingsTab::selectedLocalIndex() const
{
    const int idx = AppUi::selected(localTable_);
    return idx >= 0 && idx < filteredEntries_.size() ? idx : -1;
}

bool ScheduledProfilesSettingsTab::matchesFilter(const LocalScheduledProfiles::Entry& entry,
                                                 const QDateTime& nowUtc) const
{
    const auto filter = static_cast<FilterKind>(filterCombo_->currentData().toInt());
    const auto phase = ScheduledProfiles::phaseForWindow(entry.status, entry.startsAtUtc, entry.endsAtUtc, nowUtc);
    switch (filter) {
    case FilterKind::All: return true;
    case FilterKind::Upcoming: return phase == ScheduledProfiles::Phase::Upcoming;
    case FilterKind::Active: return phase == ScheduledProfiles::Phase::Active;
    case FilterKind::Ended:
        return entry.status == ScheduledProfiles::EntryStatus::Active && phase == ScheduledProfiles::Phase::Ended;
    case FilterKind::Canceled: return phase == ScheduledProfiles::Phase::Canceled;
    case FilterKind::Abnormal:
        return entry.status == ScheduledProfiles::EntryStatus::Failed ||
               entry.status == ScheduledProfiles::EntryStatus::Missed;
    }
    return true;
}

QString ScheduledProfilesSettingsTab::statusText(const LocalScheduledProfiles::Entry& entry,
                                                 const QDateTime& nowUtc) const
{
    if (entry.status == ScheduledProfiles::EntryStatus::Canceled) return tr("已取消");
    if (entry.status == ScheduledProfiles::EntryStatus::Failed) return tr("应用失败");
    if (entry.status == ScheduledProfiles::EntryStatus::Missed) return tr("已错过");
    const auto phase = ScheduledProfiles::phaseForWindow(entry.status, entry.startsAtUtc, entry.endsAtUtc, nowUtc);
    if (phase == ScheduledProfiles::Phase::Upcoming) return tr("待生效");
    if (phase == ScheduledProfiles::Phase::Active) {
        if (coordinator_ && coordinator_->isLocalOverridden(entry.id))
            return tr("被集控覆盖");
        return tr("生效中");
    }
    return tr("已结束");
}

void ScheduledProfilesSettingsTab::refresh(const QString& selectedId)
{
    refreshPending_ = false;
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();

    // Corrupt banner
    const bool corrupt = local_ && local_->isCorrupt();
    if (corruptCard_) corruptCard_->setVisible(corrupt);
    if (corrupt) {
        corruptMessage_->setText(
            tr("无法加载 %1：%2\n为防止覆盖原始数据，当前已暂停写入。可先手动检查原文件，或点击下方按钮备份损坏文件并重置为空清单。")
                .arg(local_->manifestPath(), local_->loadError()));
    }

    // Active status summary
    const auto active = coordinator_ ? coordinator_->activeInfo() : std::nullopt;
    if (active) {
        const QString sourceText = active->source == ScheduledProfiles::Source::Cloud
            ? tr("集控临时档案") : tr("本地临时档案");
        activeStatus_->setText(tr("%1生效中：%2").arg(sourceText, active->title));
        QString detail = tr("%1 — %2 · %3 · 将于 %4 自动恢复")
            .arg(active->startsAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                 active->endsAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                 ScheduledProfiles::rulesModeDisplayName(active->rulesMode),
                 active->endsAtUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm")));
        if (!active->overriddenLocalTitle.isEmpty()) {
            detail += tr("\n已优先覆盖本地计划「%1」。").arg(active->overriddenLocalTitle);
        }
        activeDetail_->setText(detail);
        endActiveButton_->setVisible(active->source == ScheduledProfiles::Source::Local && !corrupt);
    } else {
        activeStatus_->setText(tr("当前使用日常档案：%1")
                                   .arg(ProfileManager::instance().baselineProfile().name));
        QString nextLine = tr("当前无生效中的定时档案。");
        QDateTime soonest;
        QString soonestLabel;
        if (local_) {
            for (const auto& e : local_->entries()) {
                if (e.status == ScheduledProfiles::EntryStatus::Active && e.startsAtUtc > nowUtc) {
                    if (!soonest.isValid() || e.startsAtUtc < soonest) {
                        soonest = e.startsAtUtc;
                        soonestLabel = tr("本地「%1」").arg(e.title);
                    }
                }
            }
        }
        if (cloud_) {
            for (const auto& e : cloud_->entries()) {
                if (e.cached && e.startsAtUtc > nowUtc) {
                    if (!soonest.isValid() || e.startsAtUtc < soonest) {
                        soonest = e.startsAtUtc;
                        soonestLabel = tr("集控「%1」").arg(e.title);
                    }
                }
            }
        }
        if (soonest.isValid()) {
            nextLine = tr("下一项：%1，将于 %2 开始")
                .arg(soonestLabel, soonest.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
        }
        activeDetail_->setText(nextLine);
        endActiveButton_->hide();
    }

    // Local table
    QString keepId = selectedId;
    const int oldIdx = selectedLocalIndex();
    if (keepId.isEmpty() && oldIdx >= 0) keepId = filteredEntries_.at(oldIdx).id;

    filteredEntries_.clear();
    if (local_) {
        auto all = local_->entries();
        std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) {
            if (a.startsAtUtc != b.startsAtUtc) return a.startsAtUtc > b.startsAtUtc;
            return a.id > b.id;
        });
        for (const auto& entry : all) {
            if (matchesFilter(entry, nowUtc)) filteredEntries_.append(entry);
        }
    }

    localModel_->removeRows(0, localModel_->rowCount());
    int selectedRow = -1;
    for (int i = 0; i < filteredEntries_.size(); ++i) {
        const auto& e = filteredEntries_.at(i);
        const QString status = statusText(e, nowUtc);
        const QString sourceName = e.sourceProfileName.isEmpty() ? e.sourceProfileId : e.sourceProfileName;
        AppUi::appendRow(localModel_,
                         {e.title, sourceName, formatWindow(e.startsAtUtc, e.endsAtUtc),
                          ScheduledProfiles::rulesModeDisplayName(e.rulesMode), status},
                         i);
        localModel_->item(i, 0)->setToolTip(
            e.note.isEmpty() ? e.title : e.title + QLatin1Char('\n') + e.note);
        QString statusTip = status;
        if (coordinator_ && coordinator_->isLocalOverridden(e.id)) {
            statusTip = tr("当前被集控定时档案「%1」覆盖").arg(coordinator_->overriddenByTitle(e.id));
        } else if (!e.reason.isEmpty()) {
            statusTip = e.reason;
        }
        localModel_->item(i, 4)->setToolTip(statusTip);
        if (e.id == keepId) selectedRow = i;
    }
    if (selectedRow < 0 && !filteredEntries_.isEmpty()) selectedRow = 0;
    if (selectedRow >= 0) AppUi::select(localTable_, selectedRow);
    const int totalCount = local_ ? local_->entries().size() : 0;
    listStatus_->setText(
        corrupt ? tr("清单异常，请先恢复或重置")
                : (totalCount == 0 ? tr("暂无本地定时档案，可为考试周或临时活动预设自动切换计划")
                                   : tr("显示 %1 / 共 %2 条记录").arg(filteredEntries_.size()).arg(totalCount)));

    // Cloud read-only table
    const auto cloudEntries = cloud_ ? cloud_->entries() : QList<CloudScheduledProfiles::Entry>{};
    if (cloudSectionWidget_) cloudSectionWidget_->setVisible(!cloudEntries.isEmpty());
    cloudModel_->removeRows(0, cloudModel_->rowCount());
    for (int i = 0; i < cloudEntries.size(); ++i) {
        const auto& e = cloudEntries.at(i);
        const auto mode = ScheduledProfiles::rulesModeFromString(e.rulesMode);
        QString cacheLabel = e.cached ? tr("已缓存") : tr("待缓存");
        if (e.cached && e.startsAtUtc <= nowUtc && nowUtc < e.endsAtUtc) cacheLabel = tr("生效中");
        AppUi::appendRow(cloudModel_,
                         {e.title, formatWindow(e.startsAtUtc, e.endsAtUtc),
                          ScheduledProfiles::rulesModeDisplayName(mode), cacheLabel},
                         i);
        cloudModel_->item(i, 0)->setToolTip(e.title);
    }

    updateActions();
}

void ScheduledProfilesSettingsTab::updateActions()
{
    const bool ready = local_ && !local_->isCorrupt();
    const int idx = selectedLocalIndex();
    createButton_->setEnabled(ready);
    if (!ready || idx < 0) {
        for (auto* btn : {editButton_, refreshSnapButton_, cancelButton_, duplicateButton_, deleteButton_})
            btn->setEnabled(false);
        return;
    }
    const auto& entry = filteredEntries_.at(idx);
    const auto phase = ScheduledProfiles::phaseForWindow(
        entry.status, entry.startsAtUtc, entry.endsAtUtc, QDateTime::currentDateTimeUtc());
    const bool upcoming = phase == ScheduledProfiles::Phase::Upcoming;
    const bool active = phase == ScheduledProfiles::Phase::Active;
    editButton_->setEnabled(upcoming);
    refreshSnapButton_->setEnabled(upcoming && !entry.sourceProfileId.isEmpty());
    cancelButton_->setEnabled(upcoming || active);
    duplicateButton_->setEnabled(true);
    deleteButton_->setEnabled(!upcoming && !active);
}

void ScheduledProfilesSettingsTab::createEntry(const QString& preselectedProfileId)
{
    if (!local_ || local_->isCorrupt()) return;
    QString createdId;
    if (ScheduledProfileDialog::showCreate(this, local_, coordinator_, preselectedProfileId, &createdId)) {
        if (coordinator_) coordinator_->evaluate();
        refresh(createdId);
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("创建成功"),
                               tr("已添加本地定时档案计划。"), 3500, window());
    }
}

void ScheduledProfilesSettingsTab::editSelected()
{
    const int idx = selectedLocalIndex();
    if (!local_ || idx < 0) return;
    const auto entry = filteredEntries_.at(idx);
    if (ScheduledProfileDialog::showEdit(this, local_, coordinator_, entry)) {
        if (coordinator_) coordinator_->evaluate();
        refresh(entry.id);
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已保存"),
                               tr("定时档案计划已更新。"), 3500, window());
    }
}

void ScheduledProfilesSettingsTab::duplicateSelected()
{
    const int idx = selectedLocalIndex();
    if (!local_ || idx < 0) return;
    QString createdId;
    if (ScheduledProfileDialog::showDuplicate(this, local_, coordinator_, filteredEntries_.at(idx), &createdId)) {
        if (coordinator_) coordinator_->evaluate();
        refresh(createdId);
        ElaMessageBar::success(ElaMessageBarType::TopRight, tr("创建成功"),
                               tr("已复制为新的定时档案计划。"), 3500, window());
    }
}

void ScheduledProfilesSettingsTab::refreshSelectedSnapshot()
{
    const int idx = selectedLocalIndex();
    if (!local_ || idx < 0) return;
    const auto entry = filteredEntries_.at(idx);
    if (entry.sourceProfileId.isEmpty()) {
        AppUi::error(this, tr("该计划未记录来源档案，无法更新快照。"));
        return;
    }
    Profile source;
    QString error;
    if (!ProfileManager::instance().readProfile(entry.sourceProfileId, source, &error)) {
        AppUi::error(this, tr("无法读取来源档案「%1」：%2").arg(entry.sourceProfileName, error));
        return;
    }
    bool riskConfirmed = false;
    if (entry.rulesMode == ScheduledProfiles::RulesMode::Replace) {
        const auto risks = ScheduledProfiles::classifyAutomationRisks(source);
        if (!risks.isEmpty()) {
            QStringList lines{tr("更新后的档案包含以下高风险或自定义音频动作：")};
            for (const auto& item : risks) {
                QStringList labels;
                for (const auto& act : item.actions)
                    labels.append(ScheduledProfiles::actionDisplayName(act));
                lines.append(tr("• %1：%2").arg(item.ruleName, labels.join(QStringLiteral("、"))));
            }
            lines.append(tr("是否确认更新快照？"));
            if (!AppUi::confirm(this, tr("确认自动化动作"), lines.join(QLatin1Char('\n')))) return;
            riskConfirmed = true;
        }
    }
    if (!local_->refreshSnapshot(entry.id, source, source.name, riskConfirmed, &error)) {
        AppUi::error(this, tr("更新快照失败：%1").arg(error));
        return;
    }
    refresh(entry.id);
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已更新快照"),
                           tr("已从来源档案「%1」重新固化快照。").arg(source.name), 3500, window());
}

void ScheduledProfilesSettingsTab::cancelSelected()
{
    const int idx = selectedLocalIndex();
    if (!local_ || idx < 0) return;
    const auto entry = filteredEntries_.at(idx);
    if (!AppUi::confirm(this, tr("取消定时档案"),
                        tr("确认取消「%1」？取消后将清理快照文件；如正在生效，将立即恢复日常档案。").arg(entry.title))) {
        return;
    }
    QString error;
    if (!local_->cancelEntry(entry.id, {}, &error)) {
        AppUi::error(this, tr("取消失败：%1").arg(error));
        return;
    }
    if (coordinator_) coordinator_->evaluate();
    refresh(entry.id);
}

void ScheduledProfilesSettingsTab::endSelectedNow()
{
    if (!local_ || !coordinator_) return;
    const auto active = coordinator_->activeInfo();
    if (!active || active->source != ScheduledProfiles::Source::Local) return;
    if (!AppUi::confirm(this, tr("立即结束临时档案"),
                        tr("确认提前结束「%1」并立即恢复日常档案？").arg(active->title))) {
        return;
    }
    QString error;
    if (!local_->endNow(active->id, &error)) {
        AppUi::error(this, tr("结束失败：%1").arg(error));
        return;
    }
    coordinator_->evaluate();
    refresh(active->id);
}

void ScheduledProfilesSettingsTab::deleteSelected()
{
    const int idx = selectedLocalIndex();
    if (!local_ || idx < 0) return;
    const auto entry = filteredEntries_.at(idx);
    if (!AppUi::confirm(this, tr("删除记录"),
                        tr("确认永久删除定时档案记录「%1」？此操作不会影响来源档案。").arg(entry.title))) {
        return;
    }
    QString error;
    if (!local_->removeEntry(entry.id, &error)) {
        AppUi::error(this, tr("删除失败：%1").arg(error));
        return;
    }
    refresh();
}

void ScheduledProfilesSettingsTab::resetCorrupt()
{
    if (!local_ || !local_->isCorrupt()) return;
    if (!AppUi::confirm(this, tr("备份并重置清单"),
                        tr("将把损坏的清单文件重命名备份，并创建一个全新的空清单。\n确定继续？"))) {
        return;
    }
    QString backupPath;
    QString error;
    if (!local_->resetCorruptManifest(&backupPath, &error)) {
        AppUi::error(this, tr("重置失败：%1").arg(error));
        return;
    }
    if (coordinator_) coordinator_->evaluate();
    refresh();
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已重置"),
                           backupPath.isEmpty() ? tr("已初始化空清单。")
                                                : tr("原文件已备份至：%1").arg(backupPath),
                           5000, window());
}

void ScheduledProfilesSettingsTab::showDetails()
{
    const int idx = selectedLocalIndex();
    if (idx < 0) return;
    const auto& e = filteredEntries_.at(idx);
    const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
    QStringList lines{
        tr("标题：%1").arg(e.title),
        tr("状态：%1").arg(statusText(e, nowUtc)),
        tr("来源档案：%1").arg(e.sourceProfileName.isEmpty() ? e.sourceProfileId : e.sourceProfileName),
        tr("生效时段：%1 — %2（参考时区 %3）")
            .arg(formatFullTime(e.startsAtUtc), formatFullTime(e.endsAtUtc), e.timezone),
        tr("规则策略：%1").arg(ScheduledProfiles::rulesModeDisplayName(e.rulesMode)),
        tr("快照状态：%1").arg(e.snapshotAvailable ? tr("已固化（可用）") : tr("已清理或不可用")),
        tr("创建时间：%1").arg(formatFullTime(e.createdAtUtc)),
        tr("激活时间：%1").arg(formatFullTime(e.activatedAtUtc)),
        tr("恢复时间：%1").arg(formatFullTime(e.revertedAtUtc)),
        tr("取消时间：%1").arg(formatFullTime(e.canceledAtUtc)),
        tr("SHA-256：%1").arg(e.sha256)
    };
    if (!e.reason.isEmpty()) lines.append(tr("说明/原因：%1").arg(e.reason));
    if (!e.note.isEmpty()) lines.append(tr("备注：%1").arg(e.note));

    auto* dialog = new AppUi::FormDialog(this, tr("定时档案详情"), tr("关闭"));
    for (auto* btn : dialog->findChildren<ElaPushButton*>()) {
        if (btn->text() == tr("取消")) btn->hide();
    }
    auto* scroll = new ElaScrollArea(dialog);
    scroll->setWidgetResizable(true);
    AppUi::enableTouchScrolling(scroll);
    scroll->viewport()->setAutoFillBackground(false);
    auto* content = AppUi::text(lines.join(QLatin1Char('\n')), scroll);
    content->setMargin(8);
    content->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    content->setAutoFillBackground(false);
    content->setTextInteractionFlags(Qt::TextSelectableByMouse);
    scroll->setWidget(content);
    scroll->setFixedHeight(280);
    dialog->widget(scroll);
    dialog->submit = [] { return QString(); };
    AppUi::run(dialog);
}
