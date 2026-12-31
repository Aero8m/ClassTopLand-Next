#include "AutomationSettingsTab.h"
#include <QPointer>
#include "AutomationEditor.h"
#include "../../Core/Automation/AutomationService.h"
#include "../../Core/Model/Automation.h"
#include "../../Core/ProfileManager/ProfileManager.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include "../../Ui/UiWidgets.h"

#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaToggleSwitch.h>
#include <ElaWidgetToolsDef.h>
#include <QColor>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QPainter>
#include <QJsonDocument>
#include <QResizeEvent>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <algorithm>

namespace
{
const QString newRuleKey = QStringLiteral("__automation_new__");

bool hasSubject(const QString& name)
{
    const auto& subjects = ProfileManager::instance().baselineProfile().subjects;
    return std::any_of(subjects.cbegin(), subjects.cend(), [&](const Subject& subject) { return subject.name == name; });
}

bool pluginAvailable(const QJsonArray& plugins, const QString& role, const QString& plugin, const QString& id)
{
    for (const auto& value : plugins) {
        const auto obj = value.toObject();
        if (obj.value("automation").toString() == role && obj.value("plugin").toString() == plugin &&
            obj.value("id").toString() == id)
            return true;
    }
    return false;
}

bool missingNodes(const QJsonArray& nodes, bool tests, const QJsonArray& plugins)
{
    for (const auto& value : nodes) {
        const auto node = value.toObject();
        const QString type = node.value("type").toString();
        if (type == QStringLiteral("plugin")) {
            const bool found = tests ? pluginAvailable(plugins, QStringLiteral("condition"),
                                                       node.value("plugin").toString(), node.value("id").toString())
                                     : pluginAvailable(plugins, QStringLiteral("action"),
                                                       node.value("plugin").toString(), node.value("id").toString()) ||
                                           pluginAvailable(plugins, QStringLiteral("variable"),
                                                           node.value("plugin").toString(), node.value("id").toString());
            if (!found) return true;
        }
        if (missingNodes(node.value("tests").toArray(), true, plugins)) return true;
        if (missingNodes(node.value("steps").toArray(), false, plugins)) return true;
        if (missingNodes(node.value("else").toArray(), false, plugins)) return true;
    }
    return false;
}

bool flowMissingPlugin(const QJsonObject& flow, const QJsonArray& plugins)
{
    if (flow.value("event").toString() == QStringLiteral("plugin") &&
        !pluginAvailable(plugins, QStringLiteral("trigger"), flow.value("plugin").toString(), flow.value("id").toString()))
        return true;
    return missingNodes(flow.value("steps").toArray(), false, plugins);
}

QString weekdayText(const QList<int>& weekdays)
{
    if (weekdays.size() == 7) return QStringLiteral("每天");
    if (weekdays == QList<int>{1, 2, 3, 4, 5}) return QStringLiteral("工作日");
    const QStringList names{QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"), QStringLiteral("周四"),
                            QStringLiteral("周五"), QStringLiteral("周六"), QStringLiteral("周日")};
    QStringList result;
    for (int day : weekdays)
        if (day >= 1 && day <= 7) result.append(names[day - 1]);
    return result.join(QLatin1Char(' '));
}

QString courseText(const ReminderRule& rule)
{
    if (rule.course == ReminderRule::Course::Subject)
        return rule.subject.isEmpty() ? QStringLiteral("指定科目") : QStringLiteral("科目：%1").arg(rule.subject);
    if (rule.course == ReminderRule::Course::Period) return QStringLiteral("第 %1 节").arg(rule.period);
    return {};
}

QString ruleSummary(const ReminderRule& rule, const QJsonArray& plugins)
{
    const QJsonObject flow = Automation::flow(rule);
    const QString event = flow.value("event").toString();
    QString when;
    if (event == QStringLiteral("schedule")) {
        const QString time =
            rule.timing == ReminderRule::Timing::Fixed
                ? rule.time.toString(QStringLiteral("HH:mm"))
                : (rule.timing == ReminderRule::Timing::Start ? QStringLiteral("上课") : QStringLiteral("下课")) +
                      (rule.offsetMinutes == 0
                           ? QStringLiteral("时")
                           : QStringLiteral("%1 %2 分钟")
                                 .arg(rule.offsetMinutes < 0 ? QStringLiteral("前") : QStringLiteral("后"))
                                 .arg(qAbs(rule.offsetMinutes)));
        QStringList parts{weekdayText(rule.weekdays), time};
        if (!courseText(rule).isEmpty()) parts.append(courseText(rule));
        when = parts.join(QStringLiteral(" · "));
    } else {
        QString label = Automation::label(Automation::events(), event);
        if (event == QStringLiteral("plugin")) {
            for (const auto& value : plugins) {
                const auto obj = value.toObject();
                if (obj.value("automation").toString() == "trigger" &&
                    obj.value("plugin") == flow.value("plugin") && obj.value("id") == flow.value("id")) {
                    label = QStringLiteral("插件 · ") + obj.value("name").toString();
                    break;
                }
            }
        } else if (!flow.value("a").toString().isEmpty()) {
            label += QStringLiteral(" · ") + flow.value("a").toString();
        }
        when = label;
        if (weekdayText(rule.weekdays) != QStringLiteral("每天")) when += QStringLiteral(" · ") + weekdayText(rule.weekdays);
        if (!courseText(rule).isEmpty()) when += QStringLiteral(" · ") + courseText(rule);
    }
    return when + QStringLiteral(" · %1 个动作").arg(flow.value("steps").toArray().size());
}

QString ruleWarning(const ReminderRule& rule, const QJsonArray& plugins)
{
    QStringList warnings;
    if (rule.course == ReminderRule::Course::Subject && !hasSubject(rule.subject))
        warnings.append(QStringLiteral("科目不存在"));
    if (flowMissingPlugin(Automation::flow(rule), plugins)) warnings.append(QStringLiteral("插件不可用"));
    return warnings.join(QStringLiteral("、"));
}

class RuleRow final : public ElaPushButton
{
public:
    RuleRow(const QString& name, const QString& summary, bool enabled, bool selected, QWidget* parent,
            std::function<void()> clicked, std::function<void(bool)> toggled)
        : ElaPushButton(parent), name_(name), summary_(summary), selected_(selected)
    {
        setText({});
        setBorderRadius(8);
        setMinimumHeight(76);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
        setCursor(Qt::PointingHandCursor);
        setObjectName(QStringLiteral("automationRuleRow"));
        setAccessibleName(name);
        setToolTip(name + QStringLiteral("\n") + summary);
        nameFont_ = font();
        nameFont_.setPixelSize(14);
        nameFont_.setWeight(QFont::Medium);
        summaryFont_ = font();
        summaryFont_.setPixelSize(AppUi::Metrics::CaptionTextSize);

        auto* outer = new QHBoxLayout(this);
        outer->setContentsMargins(12, 12, 10, 12);
        outer->setSpacing(8);
        outer->addStretch(1);
        toggle_ = new ElaToggleSwitch(this);
        toggle_->setObjectName(QStringLiteral("automationRuleRowToggle"));
        toggle_->setAccessibleName(QStringLiteral("启用 %1").arg(name));
        toggle_->setIsToggled(enabled);
        outer->addWidget(toggle_, 0, Qt::AlignVCenter);

        // Text is painted by the row itself so it never inherits a button's
        // palette (ElaText inside ElaPushButton rendered white in light mode).
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
        connect(this, &QPushButton::clicked, this, [clicked] { if (clicked) clicked(); });
        connect(toggle_, &ElaToggleSwitch::toggled, this, [toggled](bool checked) { if (toggled) toggled(checked); });
    }

    ElaToggleSwitch* toggle() const { return toggle_; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override
    {
        const int labelWidth = labelWidthFor(width);
        const QFontMetrics nameMetrics(nameFont_);
        const QFontMetrics summaryMetrics(summaryFont_);
        const int nameHeight = nameMetrics.boundingRect(QRect(0, 0, labelWidth, 10000), Qt::TextWordWrap, name_).height();
        const int summaryHeight =
            summaryMetrics.boundingRect(QRect(0, 0, labelWidth, 10000), Qt::TextWordWrap, summary_).height();
        return qMax(76, 12 + nameHeight + 5 + summaryHeight + 12);
    }
    QSize sizeHint() const override
    {
        const int width = this->width() > 120 ? this->width() : 250;
        return {width, heightForWidth(width)};
    }
    QSize minimumSizeHint() const override { return {170, 76}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        const auto mode = eTheme->getThemeMode();
        const bool dark = mode == ElaThemeType::Dark;
        QColor background;
        if (selected_) {
            background = ElaThemeColor(mode, PrimaryNormal);
            background.setAlpha(isDown() ? (dark ? 84 : 74) : underMouse() ? (dark ? 66 : 58) : (dark ? 48 : 42));
        } else {
            background = isDown() ? ElaThemeColor(mode, BasicPress)
                                  : underMouse() ? ElaThemeColor(mode, BasicHover)
                                                 : ElaThemeColor(mode, BasicBase);
        }
        const QRectF frame = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        painter.setPen(QPen(hasFocus() ? ElaThemeColor(mode, PrimaryNormal) : ElaThemeColor(mode, BasicBorder),
                            hasFocus() ? 1.5 : 1.0));
        painter.setBrush(background);
        painter.drawRoundedRect(frame, 8, 8);

        const int labelWidth = labelWidthFor(width());
        const QFontMetrics nameMetrics(nameFont_);
        const QFontMetrics summaryMetrics(summaryFont_);
        const QRect nameBounds = nameMetrics.boundingRect(QRect(0, 0, labelWidth, 10000), Qt::TextWordWrap, name_);
        const QRect summaryBounds =
            summaryMetrics.boundingRect(QRect(0, 0, labelWidth, 10000), Qt::TextWordWrap, summary_);
        const int top = 12;
        const QColor nameColor = isEnabled() ? ElaThemeColor(mode, BasicText) : ElaThemeColor(mode, BasicTextDisable);
        const QColor summaryColor =
            isEnabled() ? ElaThemeColor(mode, BasicDetailsText) : ElaThemeColor(mode, BasicTextDisable);
        painter.setFont(nameFont_);
        painter.setPen(nameColor);
        painter.drawText(QRect(12, top, labelWidth, nameBounds.height()),
                         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, name_);
        painter.setFont(summaryFont_);
        painter.setPen(summaryColor);
        painter.drawText(QRect(12, top + nameBounds.height() + 5, labelWidth, summaryBounds.height()),
                         Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, summary_);
    }

private:
    int labelWidthFor(int width) const
    {
        const int toggleWidth = toggle_ ? toggle_->sizeHint().width() : 44;
        return qMax(80, width - 12 - 10 - toggleWidth - 8 - 10);
    }

    QString name_;
    QString summary_;
    QFont nameFont_;
    QFont summaryFont_;
    ElaToggleSwitch* toggle_ = nullptr;
    bool selected_ = false;
};
} // namespace

AutomationSettingsTab::AutomationSettingsTab(AutomationService* service, QWidget* parent)
    : QWidget(parent), service_(service), plugins_(service ? service->options() : QJsonArray{})
{
    setObjectName(QStringLiteral("automationSettingsTab"));
    buildUi();
    connect(&ProfileManager::instance(), &ProfileManager::baselineCommitted, this, &AutomationSettingsTab::refreshFromProfile);
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, &AutomationSettingsTab::refreshFromProfile);
    refreshFromProfile();
}

void AutomationSettingsTab::buildUi()
{
    using namespace AppUi;
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin,
                             Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin);
    root->setSpacing(12);

    auto* header = new QHBoxLayout;
    header->setSpacing(10);
    auto* title = text(tr("自动化"), this, Metrics::PageTitleSize);
    auto font = title->font();
    font.setWeight(QFont::Medium);
    title->setFont(font);
    profile_ = caption({}, this);
    profile_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    header->addWidget(title);
    header->addStretch();
    header->addWidget(profile_, 1);
    root->addLayout(header);

    status_ = caption({}, this);
    status_->setObjectName(QStringLiteral("automationStatus"));
    status_->hide();
    root->addWidget(status_);
    if (service_)
        connect(service_, &AutomationService::status, this, [this](const QString& message) {
            status_->setText(message);
            status_->setVisible(!message.isEmpty());
        });

    auto* body = new QHBoxLayout;
    body->setSpacing(Metrics::PageSpacing);
    root->addLayout(body, 1);

    listPane_ = new QWidget(this);
    listPane_->setObjectName(QStringLiteral("automationListPane"));
    auto* listLayout = new QVBoxLayout(listPane_);
    listLayout->setContentsMargins(0, 0, 0, 0);
    listLayout->setSpacing(8);
    auto* listHeader = new QHBoxLayout;
    listHeader->setSpacing(8);
    count_ = text({}, listPane_, Metrics::SectionTitleSize);
    auto countFont = count_->font();
    countFont.setWeight(QFont::Medium);
    count_->setFont(countFont);
    add_ = button(tr("＋ 新增规则"), listPane_, true);
    add_->setObjectName(QStringLiteral("addAutomationRule"));
    add_->setAccessibleName(tr("新增规则"));
    listHeader->addWidget(count_, 1);
    listHeader->addWidget(add_);
    listLayout->addLayout(listHeader);
    auto* note = caption(tr("这里只编辑当前档案的规则；只有已启用的规则会自动运行。规则可以执行系统命令、关闭窗口或关机，请只启用可信档案。"),
                         listPane_);
    note->setObjectName(QStringLiteral("automationSafetyNote"));
    listLayout->addWidget(note);

    listScroll_ = transparentScrollArea(listPane_);
    listScroll_->setObjectName(QStringLiteral("automationRuleListScroll"));
    rowsHost_ = new QWidget(listScroll_);
    rowsHost_->setObjectName(QStringLiteral("automationRuleRows"));
    rowsLayout_ = new QVBoxLayout(rowsHost_);
    rowsLayout_->setContentsMargins(0, 0, 4, 4);
    rowsLayout_->setSpacing(8);
    listScroll_->setWidget(rowsHost_);
    rowsHost_->setAutoFillBackground(false);
    listLayout->addWidget(listScroll_, 1);
    body->addWidget(listPane_);
    divider_ = divider(Qt::Vertical, this);
    divider_->setObjectName(QStringLiteral("automationPaneDivider"));
    divider_->hide();
    body->addWidget(divider_);

    detailPane_ = new QWidget(this);
    detailPane_->setObjectName(QStringLiteral("automationDetailPane"));
    detailLayout_ = new QVBoxLayout(detailPane_);
    detailLayout_->setContentsMargins(0, 0, 0, 0);
    detailLayout_->setSpacing(0);
    placeholder_ = text(tr("从左侧选择一条规则，或点击“新增规则”开始创建。"), detailPane_, 14);
    placeholder_->setObjectName(QStringLiteral("automationDetailPlaceholder"));
    placeholder_->setAlignment(Qt::AlignCenter);
    placeholder_->setWordWrap(true);
    detailLayout_->addWidget(placeholder_, 1);
    body->addWidget(detailPane_, 1);
    connect(add_, &ElaPushButton::clicked, this, &AutomationSettingsTab::addRule);
    rebuildList();
}

void AutomationSettingsTab::ensureEditor()
{
    if (editor_) return;
    editorHost_ = new QWidget(detailPane_);
    auto* hostLayout = new QHBoxLayout(editorHost_);
    hostLayout->setContentsMargins(0, 0, 0, 0);
    hostLayout->setSpacing(0);
    editor_ = new AutomationEditor::RuleEditor(plugins_, editorHost_);
    editor_->setMaximumWidth(840);
    editor_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    hostLayout->addStretch();
    hostLayout->addWidget(editor_, 1);
    hostLayout->addStretch();
    detailLayout_->addWidget(editorHost_, 1);
    editor_->onSave = [this](const ReminderRule& value) { return saveCurrent(value); };
    editor_->onDiscard = [this] { discardCurrent(); };
    editor_->onBack = [this] {
        detailVisible_ = false;
        updateResponsive();
    };
    editor_->onRun = [this] { runCurrent(); };
    editor_->onDuplicate = [this] { duplicateCurrent(); };
    editor_->onDelete = [this] { deleteCurrent(); };
    editor_->onEnabledEdited = [this] {
        QTimer::singleShot(0, this, [this] {
            if (!editor_) return;
            const QString key = newDraft_ ? newRuleKey : selectedId_;
            if (auto* toggle = rowToggles_.value(key)) {
                QSignalBlocker blocker(toggle);
                toggle->setIsToggled(editor_->enabledValue());
            }
        });
    };
}

void AutomationSettingsTab::rebuildList()
{
    if (!rowsLayout_) return;
    rebuilding_ = true;
    rowToggles_.clear();
    while (QLayoutItem* item = rowsLayout_->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    const auto& rules = ProfileManager::instance().baselineProfile().reminderRules;
    int total = rules.size();
    for (qsizetype index = 0; index < rules.size(); ++index) {
        const auto& rule = rules.at(index);
        const bool selected = !newDraft_ && selectedId_ == rule.id;
        const bool enabled = selected && editor_ && editor_->isDirty() ? editor_->enabledValue() : rule.enabled;
        const QString warning = ruleWarning(rule, plugins_);
        QString summary = ruleSummary(rule, plugins_);
        if (!warning.isEmpty()) summary = tr("不可用：%1").arg(warning) + QStringLiteral(" · ") + summary;
        auto* row = new RuleRow(rule.name, summary, enabled, selected, rowsHost_, [this, id = rule.id] {
            openRule(id);
        }, [this, id = rule.id](bool checked) { toggleRule(id, checked); });
        rowsLayout_->addWidget(row);
        rowToggles_.insert(rule.id, row->toggle());
    }
    if (newDraft_) {
        ++total;
        const bool enabled = editor_ ? editor_->enabledValue() : true;
        auto* row = new RuleRow(tr("新自动化（未保存）"), tr("填写触发、范围和动作后保存"), enabled, true, rowsHost_,
                                [this] {
                                    detailVisible_ = true;
                                    updateResponsive();
                                }, [this](bool checked) { toggleNewDraft(checked); });
        rowsLayout_->addWidget(row);
        rowToggles_.insert(newRuleKey, row->toggle());
    }
    if (total == 0) {
        auto* empty = AppUi::caption(tr("暂无自动化规则，点击“新增规则”创建第一条。"), rowsHost_);
        empty->setObjectName(QStringLiteral("automationRuleEmpty"));
        rowsLayout_->addWidget(empty);
    }
    rowsLayout_->addStretch(1);
    count_->setText(tr("规则（%1）").arg(total));
    rowsHost_->updateGeometry();
    rebuilding_ = false;
}

void AutomationSettingsTab::refreshFromProfile()
{
    const auto& manager = ProfileManager::instance();
    const auto temporary = manager.temporaryProfile();
    QString label = tr("当前档案：%1").arg(manager.baselineProfile().name);
    if (temporary) {
        const QString source = temporary->source == ProfileManager::TemporarySource::Local
            ? tr("本地临时档案") : tr("集控临时档案");
        label += tr("（%1「%2」生效中，修改将在恢复后生效）").arg(source, temporary->title);
    }
    profile_->setText(label);
    if (editor_ && editor_->isDirty()) {
        // Never replace a draft with a background profile update. Saving performs
        // the per-rule conflict check and reports if the same rule changed.
        rebuildList();
        updateResponsive();
        if (!newDraft_ && selectedId_.isEmpty()) setEditorVisible(false);
        return;
    }
    if (newDraft_) {
        rebuildList();
        updateResponsive();
        return;
    }
    if (!selectedId_.isEmpty()) {
        const auto* rule = selectedSavedRule();
        if (rule) {
            ensureEditor();
            rememberEditor(*rule);
            editor_->load(*rule, false, false);
            setEditorVisible(true);
            syncRunButton();
        } else {
            selectedId_.clear();
            detailVisible_ = false;
            if (editor_) {
                editor_->setDirty(false);
                editor_->clearError();
            }
            setEditorVisible(false);
        }
    } else {
        if (editor_) {
            editor_->setDirty(false);
            editor_->clearError();
        }
        setEditorVisible(false);
    }
    rebuildList();
    updateResponsive();
}

bool AutomationSettingsTab::leaveEditor()
{
    if (!editor_ || !editor_->isDirty()) return true;
    QPointer<AutomationSettingsTab> guard(this);
    const auto choice = AppUi::unsaved(this, tr("当前规则有未保存的修改"));
    if (!guard || !editor_) return false;
    if (choice == AppUi::UnsavedChoice::Cancel) return false;
    if (choice == AppUi::UnsavedChoice::Discard) {
        discardCurrent();
        return !editor_->isDirty();
    }
    QString localError;
    const ReminderRule value = editor_->readRule(&localError);
    if (!localError.isEmpty()) {
        detailVisible_ = true;
        updateResponsive();
        editor_->showError(localError);
        return false;
    }
    const QString saveError = saveCurrent(value);
    if (!saveError.isEmpty()) {
        detailVisible_ = true;
        updateResponsive();
        editor_->showError(saveError);
        return false;
    }
    editor_->markSaved(value);
    return !editor_->isDirty();
}

void AutomationSettingsTab::openRule(QString id)
{
    if (id == selectedId_ && !newDraft_) {
        detailVisible_ = true;
        updateResponsive();
        return;
    }
    QPointer<AutomationSettingsTab> guard(this);
    const auto profile = ProfileManager::instance().filePath();
    if (!leaveEditor() || !guard || profile != ProfileManager::instance().filePath()) return;
    const ReminderRule* rule = nullptr;
    const auto& rules = ProfileManager::instance().baselineProfile().reminderRules;
    for (const auto& candidate : rules)
        if (candidate.id == id) rule = &candidate;
    if (!rule) return;
    selectedId_ = id;
    newDraft_ = false;
    detailVisible_ = true;
    ensureEditor();
    rememberEditor(*rule);
    editor_->load(*rule, false, false);
    setEditorVisible(true);
    syncRunButton();
    rebuildList();
    updateResponsive();
}

void AutomationSettingsTab::addRule()
{
    QPointer<AutomationSettingsTab> guard(this);
    const auto profile = ProfileManager::instance().filePath();
    if (!leaveEditor() || !guard || profile != ProfileManager::instance().filePath()) return;
    ReminderRule rule;
    rule.name = tr("新自动化");
    rule.enabled = true;
    rule.weekdays = {1, 2, 3, 4, 5, 6, 7};
    rule.automation = QJsonObject{{"version", 1},
                                  {"event", "manual"},
                                  {"steps", QJsonArray{QJsonObject{{"type", "notify"}, {"a", ""}}}}};
    newDraft_ = true;
    selectedId_.clear();
    detailVisible_ = true;
    ensureEditor();
    editingOriginal_ = rule;
    editingProfilePath_ = ProfileManager::instance().filePath();
    editor_->load(rule, true, true);
    setEditorVisible(true);
    syncRunButton();
    rebuildList();
    updateResponsive();
    editor_->focusName();
}

void AutomationSettingsTab::discardCurrent()
{
    if (!editor_) return;
    if (newDraft_) {
        newDraft_ = false;
        selectedId_.clear();
        detailVisible_ = false;
        editor_->setDirty(false);
        editor_->clearError();
        setEditorVisible(false);
        rebuildList();
        updateResponsive();
        return;
    }
    if (const auto* rule = selectedSavedRule()) {
        rememberEditor(*rule);
        editor_->load(*rule, false, false);
        setEditorVisible(true);
        syncRunButton();
        editor_->clearError();
        if (auto* toggle = rowToggles_.value(selectedId_)) {
            QSignalBlocker blocker(toggle);
            toggle->setIsToggled(editor_->enabledValue());
        }
    } else {
        selectedId_.clear();
        detailVisible_ = false;
        editor_->setDirty(false);
        editor_->clearError();
        setEditorVisible(false);
        rebuildList();
        updateResponsive();
    }
}

QString AutomationSettingsTab::saveCurrent(const ReminderRule& value)
{
    auto& manager = ProfileManager::instance();
    if (manager.filePath() != editingProfilePath_)
        return tr("当前档案已切换，请放弃这条修改后重新打开规则。");
    QString error;
    if (!Reminders::validate(QList<ReminderRule>{value}, &error))
        return error.isEmpty() ? tr("规则校验失败。") : error;
    auto candidate = manager.baselineProfile();
    if (newDraft_) {
        candidate.reminderRules.append(value);
    } else {
        auto it = std::find_if(candidate.reminderRules.begin(), candidate.reminderRules.end(),
                               [&](const auto& rule) { return rule.id == selectedId_; });
        if (it == candidate.reminderRules.end() ||
            Reminders::toJson(QList<ReminderRule>{*it}) != Reminders::toJson(QList<ReminderRule>{editingOriginal_}))
            return tr("这条规则已被其他操作修改，请放弃当前草稿后重新打开。");
        *it = value;
    }
    if (!manager.commit(candidate, &error))
        return tr("保存失败：%1").arg(error);
    newDraft_ = false;
    selectedId_ = value.id;
    rememberEditor(value);
    editor_->setRunEnabled(true);
    rebuildList();
    updateResponsive();
    return {};
}

void AutomationSettingsTab::deleteCurrent()
{
    if (newDraft_) {
        discardCurrent();
        return;
    }
    const auto* rule = selectedSavedRule();
    if (!rule) return;
    QString message = tr("确定删除“%1”？").arg(rule->name);
    if (editor_ && editor_->isDirty()) message += tr("\n这条规则未保存的修改也会一并删除。");
    const QString profilePath = editingProfilePath_;
    const QString id = selectedId_;
    if (!AppUi::confirm(this, tr("删除自动化规则"), message)) return;
    if (ProfileManager::instance().filePath() != profilePath) {
        showError(tr("当前档案已切换，请重新选择要删除的规则"));
        return;
    }
    auto candidate = ProfileManager::instance().baselineProfile();
    const auto beforeSize = candidate.reminderRules.size();
    candidate.reminderRules.erase(
        std::remove_if(candidate.reminderRules.begin(), candidate.reminderRules.end(),
                       [&](const auto& item) { return item.id == id; }),
        candidate.reminderRules.end());
    if (candidate.reminderRules.size() == beforeSize) {
        showError(tr("该规则已被外部移除，请刷新列表"));
        return;
    }
    QString error;
    if (!ProfileManager::instance().commit(candidate, &error)) {
        showError(tr("删除失败：%1").arg(error));
        return;
    }
    selectedId_.clear();
    newDraft_ = false;
    detailVisible_ = false;
    editor_->setDirty(false);
    editor_->clearError();
    setEditorVisible(false);
    rebuildList();
    updateResponsive();
}

void AutomationSettingsTab::duplicateCurrent()
{
    if (newDraft_ || !editor_ || editor_->isDirty()) {
        showError(tr("请先保存或放弃当前修改，再复制规则。"));
        return;
    }
    const auto* source = selectedSavedRule();
    if (!source) return;
    ReminderRule copy = *source;
    copy.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    copy.name = source->name + tr(" 副本");
    auto candidate = ProfileManager::instance().baselineProfile();
    const auto it = std::find_if(candidate.reminderRules.begin(), candidate.reminderRules.end(),
                                 [&](const auto& rule) { return rule.id == source->id; });
    if (it == candidate.reminderRules.end()) {
        showError(tr("源规则已不存在，请刷新后重试。"));
        return;
    }
    candidate.reminderRules.insert(std::next(it), copy);
    QString error;
    if (!ProfileManager::instance().commit(candidate, &error)) {
        showError(tr("复制失败：%1").arg(error));
        return;
    }
    openRule(copy.id);
}

void AutomationSettingsTab::runCurrent()
{
    if (!service_) return;
    if (newDraft_ || (editor_ && editor_->isDirty())) {
        showError(tr("请先保存修改，再手动执行。"));
        return;
    }
    const auto* rule = selectedSavedRule();
    if (!rule) return;
    if (!rule->enabled) {
        showError(tr("这条规则已停用，请先启用并保存后再执行。"));
        return;
    }
    service_->manual(rule->id);
}

void AutomationSettingsTab::toggleRule(const QString& id, bool enabled)
{
    if (rebuilding_) return;
    if (selectedId_ == id && !newDraft_ && editor_ && editor_->isDirty()) {
        editor_->setEnabledFromList(enabled);
        return;
    }
    auto candidate = ProfileManager::instance().baselineProfile();
    auto it = std::find_if(candidate.reminderRules.begin(), candidate.reminderRules.end(),
                           [&](const auto& rule) { return rule.id == id; });
    if (it == candidate.reminderRules.end()) {
        rebuildList();
        return;
    }
    it->enabled = enabled;
    QString error;
    if (!ProfileManager::instance().commit(candidate, &error)) {
        AppUi::error(this, tr("修改启用状态失败：%1").arg(error));
        rebuildList();
    }
}

void AutomationSettingsTab::toggleNewDraft(bool enabled)
{
    if (rebuilding_ || !newDraft_ || !editor_) return;
    editor_->setEnabledFromList(enabled);
}

const ReminderRule* AutomationSettingsTab::selectedSavedRule() const
{
    if (selectedId_.isEmpty()) return nullptr;
    const auto& rules = ProfileManager::instance().baselineProfile().reminderRules;
    for (const auto& rule : rules)
        if (rule.id == selectedId_) return &rule;
    return nullptr;
}

void AutomationSettingsTab::rememberEditor(const ReminderRule& rule)
{
    editingOriginal_ = rule;
    editingProfilePath_ = ProfileManager::instance().filePath();
}

void AutomationSettingsTab::syncRunButton()
{
    if (editor_) editor_->setRunEnabled(!newDraft_);
}

void AutomationSettingsTab::showError(const QString& message)
{
    if (editor_ && editor_->isVisible())
        editor_->showError(message);
    else
        AppUi::error(this, message);
}

void AutomationSettingsTab::setEditorVisible(bool visible)
{
    if (editorHost_) editorHost_->setVisible(visible);
    if (editor_) editor_->setVisible(visible);
    if (placeholder_) placeholder_->setVisible(!visible);
}

bool AutomationSettingsTab::wideLayout() const
{
    return width() >= 920;
}

void AutomationSettingsTab::updateResponsive()
{
    const bool wide = wideLayout();
    wide_ = wide;
    if (wide) {
        listPane_->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        listPane_->setFixedWidth(250);
        listPane_->show();
        divider_->show();
        detailPane_->show();
        if (editor_) editor_->setBackVisible(false);
    } else {
        listPane_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        listPane_->setMinimumWidth(0);
        listPane_->setMaximumWidth(QWIDGETSIZE_MAX);
        divider_->hide();
        if (detailVisible_) {
            listPane_->hide();
            detailPane_->show();
            if (editor_) editor_->setBackVisible(true);
        } else {
            listPane_->show();
            detailPane_->hide();
        }
    }
}

bool AutomationSettingsTab::hasUnsavedInput() const
{
    return editor_ && editor_->isDirty();
}

void AutomationSettingsTab::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (listPane_ && detailPane_) updateResponsive();
}
