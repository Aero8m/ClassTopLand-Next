#include "ScheduledProfileDialog.h"

#include "../../Core/ProfileManager/ProfileManager.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileCoordinator.h"
#include "../../Core/ScheduledProfiles/ScheduledProfileTypes.h"
#include "../../Ui/UiWidgets.h"

#include <ElaCalendarPicker.h>
#include <ElaCheckBox.h>
#include <ElaComboBox.h>
#include <ElaLineEdit.h>
#include <ElaPlainTextEdit.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaText.h>
#include <QHBoxLayout>
#include <QHash>
#include <QPointer>
#include <QScreen>
#include <QTimeZone>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <memory>
#include <optional>

namespace {

enum class DialogMode {
    Create,
    Edit,
    Duplicate
};

QDateTime roundedNowPlusMinutes(int minutes)
{
    QDateTime local = QDateTime::currentDateTime().addSecs(minutes * 60);
    const QTime t = local.time();
    local.setTime(QTime(t.hour(), t.minute(), 0));
    return local;
}

QDateTime combineLocal(ElaCalendarPicker* datePicker, AppUi::TimePicker* timePicker)
{
    const QDate d = datePicker->getSelectedDate();
    const QTime t = timePicker->time();
    if (!d.isValid() || !t.isValid()) return {};
    return QDateTime(d, t, QTimeZone::systemTimeZone()).toUTC();
}

void setLocalDateTime(ElaCalendarPicker* datePicker, AppUi::TimePicker* timePicker, const QDateTime& localDt)
{
    const QDateTime effective = localDt.isValid() ? localDt.toLocalTime() : roundedNowPlusMinutes(10);
    datePicker->setSelectedDate(effective.date());
    timePicker->setTime(effective.time());
}

QString formatWindowText(const QDateTime& startUtc, const QDateTime& endUtc)
{
    return QStringLiteral("%1 — %2")
        .arg(startUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
             endUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
}

QString formatDuration(qint64 seconds)
{
    if (seconds <= 0) return QObject::tr("无效");
    const qint64 days = seconds / 86400;
    const qint64 hours = (seconds % 86400) / 3600;
    const qint64 mins = (seconds % 3600) / 60;
    const qint64 secs = seconds % 60;
    QStringList parts;
    if (days > 0) parts.append(QObject::tr("%1 天").arg(days));
    if (hours > 0) parts.append(QObject::tr("%1 小时").arg(hours));
    if (mins > 0) parts.append(QObject::tr("%1 分钟").arg(mins));
    if (secs > 0 && days == 0) parts.append(QObject::tr("%1 秒").arg(secs));
    return parts.join(QLatin1Char(' '));
}

QString currentTimezoneId()
{
    const QByteArray id = QTimeZone::systemTimeZoneId();
    return id.isEmpty() ? QStringLiteral("UTC") : QString::fromUtf8(id);
}

QString profileSummaryText(const Profile& profile)
{
    return QObject::tr("%1 个科目 · %2 条时间线 · %3 张周课表 · %4 条规则")
        .arg(profile.subjects.size())
        .arg(profile.timeLines.size())
        .arg(profile.schedules.size())
        .arg(profile.reminderRules.size());
}

QString rulesModeHint(ScheduledProfiles::RulesMode mode)
{
    switch (mode) {
    case ScheduledProfiles::RulesMode::Clear:
        return QObject::tr("推荐考试使用，避免日常铃声");
    case ScheduledProfiles::RulesMode::Replace:
        return QObject::tr("生效期间运行所选档案自带的自动化与提醒规则");
    case ScheduledProfiles::RulesMode::Preserve:
        return QObject::tr("生效期间继续运行日常档案的自动化与提醒规则");
    }
    return {};
}

bool openDialog(DialogMode mode, QWidget* parent, LocalScheduledProfiles* local,
                ScheduledProfileCoordinator* coordinator,
                const std::optional<LocalScheduledProfiles::Entry>& existing,
                const QString& preselectedProfileId, QString* outScheduleId)
{
    if (!local || !parent) return false;

    const QString dialogTitle = mode == DialogMode::Edit
        ? QObject::tr("编辑定时档案")
        : (mode == DialogMode::Duplicate ? QObject::tr("再排一次") : QObject::tr("新建定时档案"));
    const QString actionLabel = mode == DialogMode::Edit ? QObject::tr("保存") : QObject::tr("创建");

    auto* dialog = new AppUi::FormDialog(parent, dialogTitle, actionLabel);
    dialog->setObjectName(QStringLiteral("scheduledProfileDialog"));
    dialog->setMinimumWidth(560);
    if (auto* outerScroll = dialog->findChild<ElaScrollArea*>()) {
        if (auto* outerBody = outerScroll->widget()) {
            if (auto* outerLayout = outerBody->layout()) {
                outerLayout->setContentsMargins(24, 16, 24, 16);
                outerLayout->setSpacing(10);
            }
        }
        int maxContentHeight = 420;
        if (auto* scr = parent->window()->screen()) {
            maxContentHeight = qBound(340, static_cast<int>(scr->availableGeometry().height() * 0.65) - 96, 480);
        }
        outerScroll->setMaximumHeight(maxContentHeight);
        outerScroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        outerScroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    }

    auto* form = new QWidget(dialog);
    auto* formLayout = new QVBoxLayout(form);
    formLayout->setContentsMargins(0, 0, 0, 0);
    formLayout->setSpacing(8);

    // Helper for compact left-labeled row
    constexpr int kLabelWidth = 64;
    auto addInlineRow = [&](const QString& labelText, QWidget* control, Qt::Alignment align = Qt::AlignVCenter) {
        auto* row = new QWidget(form);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(AppUi::Metrics::ActionSpacing);
        auto* lbl = AppUi::caption(labelText, row);
        lbl->setFixedWidth(kLabelWidth);
        lbl->setAlignment(Qt::AlignLeft | align);
        rowLayout->addWidget(lbl, 0, align);
        rowLayout->addWidget(control, 1);
        formLayout->addWidget(row);
    };

    // Row 1: Source profile & title side-by-side
    QString listErr;
    const auto allProfiles = ProfileManager::instance().listProfiles(&listErr);
    QList<ProfileManager::Entry> validProfiles;
    for (const auto& entry : allProfiles) {
        if (entry.isValid()) validProfiles.append(entry);
    }

    auto* sourceCombo = new ElaComboBox(form);
    sourceCombo->setObjectName(QStringLiteral("scheduledSourceProfile"));
    sourceCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    sourceCombo->setMinimumWidth(160);
    int initialSourceIndex = -1;
    bool originalSourceExists = false;
    const QString desiredSourceId = !preselectedProfileId.isEmpty()
        ? preselectedProfileId
        : (existing ? existing->sourceProfileId : QString());

    for (const auto& entry : validProfiles) {
        const QString label = entry.current
            ? QObject::tr("%1（当前）").arg(entry.name)
            : entry.name;
        sourceCombo->addItem(label, entry.id);
        if (entry.id == desiredSourceId) {
            initialSourceIndex = sourceCombo->count() - 1;
            originalSourceExists = true;
        }
    }
    if (mode == DialogMode::Edit && existing && !originalSourceExists) {
        sourceCombo->addItem(QObject::tr("%1（已删除）").arg(existing->sourceProfileName), QString());
        initialSourceIndex = sourceCombo->count() - 1;
    }
    if (initialSourceIndex < 0 && sourceCombo->count() > 0) {
        for (int i = 0; i < validProfiles.size(); ++i) {
            if (validProfiles.at(i).current) { initialSourceIndex = i; break; }
        }
        if (initialSourceIndex < 0) initialSourceIndex = 0;
    }
    if (initialSourceIndex >= 0) sourceCombo->setCurrentIndex(initialSourceIndex);

    auto* titleEdit = new ElaLineEdit(form);
    titleEdit->setObjectName(QStringLiteral("scheduledTitle"));
    titleEdit->setMaxLength(ScheduledProfiles::kMaxTitleLength);
    titleEdit->setPlaceholderText(QObject::tr("例如：期中考试 · 数学"));
    if (existing) {
        titleEdit->setText(existing->title);
    } else if (sourceCombo->currentIndex() >= 0 && !sourceCombo->currentData().toString().isEmpty()) {
        const QString id = sourceCombo->currentData().toString();
        for (const auto& entry : validProfiles) {
            if (entry.id == id) { titleEdit->setText(entry.name); break; }
        }
    }
    bool titleManuallyEdited = existing.has_value();

    auto* topGrid = new QWidget(form);
    auto* topLayout = new QHBoxLayout(topGrid);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(12);
    auto makeColumn = [&](const QString& label, QWidget* editor) {
        auto* col = new QWidget(topGrid);
        auto* colLayout = new QVBoxLayout(col);
        colLayout->setContentsMargins(0, 0, 0, 0);
        colLayout->setSpacing(4);
        colLayout->addWidget(AppUi::caption(label, col));
        editor->setAccessibleName(label);
        colLayout->addWidget(editor);
        return col;
    };
    topLayout->addWidget(makeColumn(QObject::tr("来源档案"), sourceCombo), 1);
    topLayout->addWidget(makeColumn(QObject::tr("计划标题"), titleEdit), 1);
    formLayout->addWidget(topGrid);

    ElaCheckBox* refreshSnapCheck = nullptr;
    if (mode == DialogMode::Edit) {
        refreshSnapCheck = new ElaCheckBox(QObject::tr("从来源档案重新生成快照"), form);
        refreshSnapCheck->setObjectName(QStringLiteral("scheduledRefreshSnapshot"));
        refreshSnapCheck->setEnabled(originalSourceExists);
        if (!originalSourceExists) {
            refreshSnapCheck->setToolTip(QObject::tr("原来源档案已不存在，将继续沿用当前已固化的快照"));
        }
        formLayout->addWidget(refreshSnapCheck);
    }

    // Start & end pickers
    QDateTime defaultStartLocal;
    QDateTime defaultEndLocal;
    if (mode == DialogMode::Edit && existing) {
        defaultStartLocal = existing->startsAtUtc.toLocalTime();
        defaultEndLocal = existing->endsAtUtc.toLocalTime();
    } else if (mode == DialogMode::Duplicate && existing) {
        const qint64 durationSecs = qBound<qint64>(
            static_cast<qint64>(ScheduledProfiles::kMinDurationSeconds),
            existing->startsAtUtc.secsTo(existing->endsAtUtc),
            static_cast<qint64>(ScheduledProfiles::kMaxDurationSeconds));
        defaultStartLocal = roundedNowPlusMinutes(10);
        defaultEndLocal = defaultStartLocal.addSecs(durationSecs);
    } else {
        defaultStartLocal = roundedNowPlusMinutes(10);
        defaultEndLocal = defaultStartLocal.addSecs(120 * 60);
    }

    auto makeDateTimeControl = [&](const QString& dateName, const QString& timeName,
                                   const QDateTime& initial, ElaCalendarPicker*& outDate,
                                   AppUi::TimePicker*& outTime) -> QWidget* {
        auto* row = new QWidget(form);
        auto* layout = new QHBoxLayout(row);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(AppUi::Metrics::ActionSpacing);
        outDate = new ElaCalendarPicker(row);
        outDate->setObjectName(dateName);
        outDate->setMinimumWidth(148);
        outTime = new AppUi::TimePicker(initial.time(), row);
        outTime->setObjectName(timeName);
        outDate->setSelectedDate(initial.date());
        layout->addWidget(outDate);
        layout->addWidget(outTime);
        layout->addStretch();
        return row;
    };

    ElaCalendarPicker* startDate = nullptr;
    AppUi::TimePicker* startTime = nullptr;
    ElaCalendarPicker* endDate = nullptr;
    AppUi::TimePicker* endTime = nullptr;
    addInlineRow(QObject::tr("开始时间"),
                 makeDateTimeControl(QStringLiteral("scheduledStartDate"),
                                     QStringLiteral("scheduledStartTime"),
                                     defaultStartLocal, startDate, startTime));
    addInlineRow(QObject::tr("结束时间"),
                 makeDateTimeControl(QStringLiteral("scheduledEndDate"),
                                     QStringLiteral("scheduledEndTime"),
                                     defaultEndLocal, endDate, endTime));

    // Quick duration buttons (timezone moved to summary line to avoid wrapping)
    const QString tz = currentTimezoneId();
    auto* presetsRow = new QWidget(form);
    auto* presetsOuter = new QHBoxLayout(presetsRow);
    presetsOuter->setContentsMargins(0, 0, 0, 0);
    presetsOuter->setSpacing(AppUi::Metrics::ActionSpacing);
    auto* presetsLbl = AppUi::caption(QObject::tr("快捷时长"), presetsRow);
    presetsLbl->setFixedWidth(kLabelWidth);
    presetsOuter->addWidget(presetsLbl, 0, Qt::AlignVCenter);
    const QList<int> durations{60, 90, 120, 150};
    for (int minutes : durations) {
        auto* btn = AppUi::compactButton(QObject::tr("%1 分").arg(minutes), presetsRow);
        btn->setToolTip(QObject::tr("将结束时间设为开始后 %1 分钟").arg(minutes));
        QObject::connect(btn, &ElaPushButton::clicked, dialog, [startDate, startTime, endDate, endTime, minutes] {
            const QDateTime startUtc = combineLocal(startDate, startTime);
            if (!startUtc.isValid()) return;
            setLocalDateTime(endDate, endTime, startUtc.toLocalTime().addSecs(minutes * 60));
        });
        presetsOuter->addWidget(btn);
    }
    presetsOuter->addStretch();
    formLayout->addWidget(presetsRow);

    // Rules mode selector (ElaComboBox keeps consistent sizing and alignment with other settings dialogs)
    auto* modeCombo = new ElaComboBox(form);
    modeCombo->setObjectName(QStringLiteral("scheduledRulesMode"));
    modeCombo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    modeCombo->addItem(QObject::tr("清空规则（推荐考试使用，避免日常铃声）"),
                       static_cast<int>(ScheduledProfiles::RulesMode::Clear));
    modeCombo->addItem(QObject::tr("使用档案规则（运行所选档案自带规则）"),
                       static_cast<int>(ScheduledProfiles::RulesMode::Replace));
    modeCombo->addItem(QObject::tr("保留日常规则（沿用日常档案规则）"),
                       static_cast<int>(ScheduledProfiles::RulesMode::Preserve));
    const auto initialMode = existing ? existing->rulesMode : ScheduledProfiles::RulesMode::Clear;
    modeCombo->setCurrentIndex(qMax(0, modeCombo->findData(static_cast<int>(initialMode))));
    modeCombo->setToolTip(rulesModeHint(initialMode));
    addInlineRow(QObject::tr("规则策略"), modeCombo, Qt::AlignVCenter);

    // Compact note input with vertically centered label
    auto* noteEdit = new ElaPlainTextEdit(form);
    noteEdit->setObjectName(QStringLiteral("scheduledNote"));
    noteEdit->setPlaceholderText(QObject::tr("选填，最多 500 字（例如：期中数学考试，考前断网可用）"));
    noteEdit->setFixedHeight(52);
    if (existing) noteEdit->setPlainText(existing->note);
    addInlineRow(QObject::tr("说明"), noteEdit, Qt::AlignVCenter);

    // Live preview & warning labels
    formLayout->addSpacing(2);
    auto* summaryLabel = AppUi::caption({}, form);
    summaryLabel->setObjectName(QStringLiteral("scheduledSummary"));
    summaryLabel->setWordWrap(true);
    formLayout->addWidget(summaryLabel);

    auto* conflictLabel = AppUi::errorText({}, form);
    conflictLabel->setObjectName(QStringLiteral("scheduledConflict"));
    conflictLabel->hide();
    formLayout->addWidget(conflictLabel);

    auto* riskLabel = AppUi::warningText({}, form);
    riskLabel->setObjectName(QStringLiteral("scheduledRisks"));
    riskLabel->hide();
    formLayout->addWidget(riskLabel);

    auto* riskConfirmCheck = new ElaCheckBox(
        QObject::tr("我已核对并确认在生效期间运行上述自动化动作"), form);
    riskConfirmCheck->setObjectName(QStringLiteral("scheduledRiskConfirm"));
    riskConfirmCheck->hide();
    formLayout->addWidget(riskConfirmCheck);

    dialog->widget(form);

    struct State {
        DialogMode mode = DialogMode::Create;
        QPointer<LocalScheduledProfiles> local;
        QPointer<ScheduledProfileCoordinator> coordinator;
        std::optional<LocalScheduledProfiles::Entry> existing;
        QList<ProfileManager::Entry> validProfiles;
        QHash<QString, std::optional<Profile>> profileCache;
        std::optional<Profile> existingSnapshot;
        bool titleManuallyEdited = false;
        bool currentHasRisks = false;
        QString createdId;
        QString tz;
        QPointer<ElaComboBox> sourceCombo;
        QPointer<ElaCheckBox> refreshSnapCheck;
        QPointer<ElaLineEdit> titleEdit;
        QPointer<ElaCalendarPicker> startDate;
        QPointer<AppUi::TimePicker> startTime;
        QPointer<ElaCalendarPicker> endDate;
        QPointer<AppUi::TimePicker> endTime;
        QPointer<ElaComboBox> modeCombo;
        QPointer<ElaPlainTextEdit> noteEdit;
        QPointer<ElaText> summaryLabel;
        QPointer<ElaText> conflictLabel;
        QPointer<ElaText> riskLabel;
        QPointer<ElaCheckBox> riskConfirmCheck;

        ScheduledProfiles::RulesMode selectedMode() const
        {
            return static_cast<ScheduledProfiles::RulesMode>(modeCombo->currentData().toInt());
        }

        bool loadSelectedSource(Profile& out, QString& outName, QString* err)
        {
            if (!sourceCombo) return false;
            const QString id = sourceCombo->currentData().toString();
            if (id.isEmpty()) {
                if (err) *err = QObject::tr("请选择有效的来源档案");
                return false;
            }
            if (!profileCache.contains(id)) {
                Profile loaded;
                QString readErr;
                if (ProfileManager::instance().readProfile(id, loaded, &readErr)) {
                    profileCache.insert(id, loaded);
                } else {
                    profileCache.insert(id, std::nullopt);
                    if (err) *err = readErr;
                    return false;
                }
            }
            const auto& cached = profileCache.value(id);
            if (!cached) {
                if (err) *err = QObject::tr("无法读取选中的来源档案");
                return false;
            }
            out = *cached;
            outName = out.name;
            for (const auto& entry : validProfiles) {
                if (entry.id == id) { outName = entry.name; break; }
            }
            return true;
        }

        void updatePreview()
        {
            if (!local || !summaryLabel || !conflictLabel || !riskLabel || !riskConfirmCheck ||
                !startDate || !startTime || !endDate || !endTime || !modeCombo) return;
            const auto rulesMode = selectedMode();
            modeCombo->setToolTip(rulesModeHint(rulesMode));
            const bool wantRefresh = (mode != DialogMode::Edit) ||
                (refreshSnapCheck && refreshSnapCheck->isChecked());
            QStringList summaryParts;
            Profile inspectedProfile;
            bool haveProfile = false;
            QString readErr;
            if (wantRefresh) {
                QString dummyName;
                haveProfile = loadSelectedSource(inspectedProfile, dummyName, &readErr);
                if (!haveProfile)
                    summaryParts.append(QObject::tr("档案读取失败：%1").arg(readErr));
            } else if (existingSnapshot) {
                inspectedProfile = *existingSnapshot;
                haveProfile = true;
            } else {
                summaryParts.append(QObject::tr("当前快照不可用，请勾选重新生成快照"));
            }

            if (haveProfile) {
                summaryParts.append(QObject::tr("快照：%1").arg(profileSummaryText(inspectedProfile)));
            }

            const QDateTime startUtc = combineLocal(startDate, startTime);
            const QDateTime endUtc = combineLocal(endDate, endTime);
            if (startUtc.isValid() && endUtc.isValid()) {
                const qint64 secs = startUtc.secsTo(endUtc);
                summaryParts.append(secs > 0
                    ? QObject::tr("时长：%1").arg(formatDuration(secs))
                    : QObject::tr("时长无效"));
            }
            summaryParts.append(QObject::tr("时区：%1").arg(tz));
            summaryLabel->setText(summaryParts.join(QStringLiteral("  ·  ")));
            summaryLabel->setToolTip(QObject::tr("保存后按 UTC 绝对时刻执行"));

            const QString excludeId = (mode == DialogMode::Edit && existing) ? existing->id : QString();
            const auto conflicts = coordinator
                ? coordinator->findConflicts(startUtc, endUtc, excludeId)
                : local->findLocalOverlaps(startUtc, endUtc, excludeId);
            if (!conflicts.isEmpty()) {
                QStringList lines;
                for (const auto& c : conflicts) {
                    const QString kind = c.source == ScheduledProfiles::Source::Cloud
                        ? QObject::tr("集控计划（优先）") : QObject::tr("本地计划");
                    lines.append(QObject::tr("时段冲突：%1「%2」（%3）")
                                     .arg(kind, c.title, formatWindowText(c.startsAtUtc, c.endsAtUtc)));
                }
                conflictLabel->setText(lines.join(QLatin1Char('\n')));
                conflictLabel->show();
            } else {
                conflictLabel->hide();
            }

            currentHasRisks = false;
            if (rulesMode == ScheduledProfiles::RulesMode::Replace) {
                if (!wantRefresh && existing && existing->rulesMode != ScheduledProfiles::RulesMode::Replace) {
                    riskLabel->setText(QObject::tr("原快照未包含自动化规则，切换到“使用档案规则”需勾选“从来源档案重新生成快照”。"));
                    riskLabel->show();
                    riskConfirmCheck->hide();
                } else if (haveProfile) {
                    const auto risks = ScheduledProfiles::classifyAutomationRisks(inspectedProfile);
                    if (!risks.isEmpty()) {
                        currentHasRisks = true;
                        QStringList lines{QObject::tr("检测到以下自动化规则包含高风险或自定义音频动作：")};
                        bool anyAudio = false;
                        for (const auto& item : risks) {
                            QStringList labels;
                            for (const auto& act : item.actions)
                                labels.append(ScheduledProfiles::actionDisplayName(act));
                            lines.append(QObject::tr("• %1：%2").arg(item.ruleName, labels.join(QStringLiteral("、"))));
                            if (item.hasFileAudio) anyAudio = true;
                        }
                        if (anyAudio) {
                            lines.append(QObject::tr("提示：本地定时档案允许自定义音频动作，请确认音频文件在本机可访问。"));
                        }
                        riskLabel->setText(lines.join(QLatin1Char('\n')));
                        riskLabel->show();
                        riskConfirmCheck->show();
                    } else {
                        riskLabel->hide();
                        riskConfirmCheck->hide();
                    }
                } else {
                    riskLabel->hide();
                    riskConfirmCheck->hide();
                }
            } else {
                riskLabel->hide();
                riskConfirmCheck->hide();
            }
        }
    };

    auto state = std::make_shared<State>();
    state->mode = mode;
    state->local = local;
    state->coordinator = coordinator;
    state->existing = existing;
    state->validProfiles = validProfiles;
    state->titleManuallyEdited = titleManuallyEdited;
    state->tz = tz;
    state->sourceCombo = sourceCombo;
    state->refreshSnapCheck = refreshSnapCheck;
    state->titleEdit = titleEdit;
    state->startDate = startDate;
    state->startTime = startTime;
    state->endDate = endDate;
    state->endTime = endTime;
    state->modeCombo = modeCombo;
    state->noteEdit = noteEdit;
    state->summaryLabel = summaryLabel;
    state->conflictLabel = conflictLabel;
    state->riskLabel = riskLabel;
    state->riskConfirmCheck = riskConfirmCheck;

    if (mode == DialogMode::Edit && existing && existing->snapshotAvailable) {
        Profile snap;
        if (local->loadProfile(existing->id, snap, nullptr))
            state->existingSnapshot = std::move(snap);
    }

    QObject::connect(titleEdit, &ElaLineEdit::textEdited, dialog, [state] { state->titleManuallyEdited = true; });
    QObject::connect(sourceCombo, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog, [state] {
        if (!state->sourceCombo) return;
        const QString id = state->sourceCombo->currentData().toString();
        if (state->mode == DialogMode::Edit && state->refreshSnapCheck) {
            const bool canRefresh = !id.isEmpty();
            state->refreshSnapCheck->setEnabled(canRefresh);
            if (canRefresh && state->existing && id != state->existing->sourceProfileId) {
                state->refreshSnapCheck->setChecked(true);
            } else if (!canRefresh) {
                state->refreshSnapCheck->setChecked(false);
            }
        }
        if (!state->titleManuallyEdited && !id.isEmpty() && state->titleEdit) {
            for (const auto& entry : state->validProfiles) {
                if (entry.id == id) { state->titleEdit->setText(entry.name); break; }
            }
        }
        if (state->riskConfirmCheck) state->riskConfirmCheck->setChecked(false);
        state->updatePreview();
    });
    if (refreshSnapCheck) {
        QObject::connect(refreshSnapCheck, &ElaCheckBox::toggled, dialog, [state] {
            if (state->riskConfirmCheck) state->riskConfirmCheck->setChecked(false);
            state->updatePreview();
        });
    }
    QObject::connect(modeCombo, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog, [state] { state->updatePreview(); });
    QObject::connect(startDate, &ElaCalendarPicker::selectedDateChanged, dialog, [state] { state->updatePreview(); });
    QObject::connect(endDate, &ElaCalendarPicker::selectedDateChanged, dialog, [state] { state->updatePreview(); });
    QObject::connect(startTime, &AppUi::TimePicker::timeChanged, dialog, [state] { state->updatePreview(); });
    QObject::connect(endTime, &AppUi::TimePicker::timeChanged, dialog, [state] { state->updatePreview(); });

    state->updatePreview();

    dialog->submit = [state]() -> QString {
        if (!state->local) return QObject::tr("定时档案服务不可用");
        state->updatePreview();
        const QString noteText = state->noteEdit->toPlainText();
        if (noteText.size() > ScheduledProfiles::kMaxNoteLength)
            return QObject::tr("说明不能超过 %1 个字符").arg(ScheduledProfiles::kMaxNoteLength);
        const auto rulesMode = state->selectedMode();
        if (state->currentHasRisks && !state->riskConfirmCheck->isChecked())
            return QObject::tr("请先勾选确认高风险自动化或自定义音频动作");

        const QDateTime startUtc = combineLocal(state->startDate, state->startTime);
        const QDateTime endUtc = combineLocal(state->endDate, state->endTime);
        const auto cloudWindows = state->coordinator
            ? state->coordinator->cloudWindows() : QList<ScheduledProfiles::ExternalWindow>{};
        QString error;

        if (state->mode == DialogMode::Edit && state->existing) {
            LocalScheduledProfiles::UpdateRequest req;
            req.title = state->titleEdit->text();
            req.note = noteText;
            req.startsAtUtc = startUtc;
            req.endsAtUtc = endUtc;
            req.timezone = state->tz;
            req.rulesMode = rulesMode;
            req.refreshSnapshot = state->refreshSnapCheck && state->refreshSnapCheck->isChecked();
            req.riskConfirmed = state->riskConfirmCheck->isChecked();
            if (req.refreshSnapshot) {
                req.sourceProfileId = state->sourceCombo->currentData().toString();
                if (!state->loadSelectedSource(req.sourceProfile, req.sourceProfileName, &error))
                    return error;
            }
            if (!state->local->updateEntry(state->existing->id, req, cloudWindows, &error))
                return error;
            state->createdId = state->existing->id;
            return {};
        }

        LocalScheduledProfiles::CreateRequest req;
        req.sourceProfileId = state->sourceCombo->currentData().toString();
        if (!state->loadSelectedSource(req.sourceProfile, req.sourceProfileName, &error))
            return error;
        req.title = state->titleEdit->text();
        req.note = noteText;
        req.startsAtUtc = startUtc;
        req.endsAtUtc = endUtc;
        req.timezone = state->tz;
        req.rulesMode = rulesMode;
        req.riskConfirmed = state->riskConfirmCheck->isChecked();
        if (!state->local->createEntry(req, cloudWindows, state->createdId, &error))
            return error;
        return {};
    };

    const bool ok = AppUi::run(dialog);
    if (ok && outScheduleId) *outScheduleId = state->createdId;
    return ok;
}

} // namespace

namespace ScheduledProfileDialog {

bool showCreate(QWidget* parent, LocalScheduledProfiles* local,
                ScheduledProfileCoordinator* coordinator,
                const QString& preselectedProfileId, QString* outScheduleId)
{
    return openDialog(DialogMode::Create, parent, local, coordinator,
                      std::nullopt, preselectedProfileId, outScheduleId);
}

bool showEdit(QWidget* parent, LocalScheduledProfiles* local,
              ScheduledProfileCoordinator* coordinator,
              const LocalScheduledProfiles::Entry& entry)
{
    return openDialog(DialogMode::Edit, parent, local, coordinator, entry, {}, nullptr);
}

bool showDuplicate(QWidget* parent, LocalScheduledProfiles* local,
                   ScheduledProfileCoordinator* coordinator,
                   const LocalScheduledProfiles::Entry& entry, QString* outScheduleId)
{
    return openDialog(DialogMode::Duplicate, parent, local, coordinator, entry, {}, outScheduleId);
}

} // namespace ScheduledProfileDialog
