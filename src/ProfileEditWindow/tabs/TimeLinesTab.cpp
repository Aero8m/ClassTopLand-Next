#include "TimeLinesTab.h"
#include "../ProfileEditSession.h"
#include "../../Ui/UiWidgets.h"
#include "../widgets/TimeLineCanvas.h"
#include <ElaCheckBox.h>
#include <ElaComboBox.h>
#include <ElaFlowLayout.h>
#include <ElaLineEdit.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaScrollPageArea.h>
#include <ElaText.h>
#include <QBoxLayout>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollBar>
#include <QShortcut>
#include <QSignalBlocker>
#include <QTimer>
#include <QUndoCommand>
#include <QUndoStack>
#include <QVBoxLayout>
#include <algorithm>
#include <functional>
#include <memory>

namespace {
bool samePoints(const QList<TimeLinePoint>& a, const QList<TimeLinePoint>& b)
{
    if (a.size() != b.size()) return false;
    for (int i = 0; i < a.size(); ++i)
        if (a[i].startTime != b[i].startTime || a[i].endTime != b[i].endTime) return false;
    return true;
}
QString formatPointTime(QTime time)
{
    if (!time.isValid()) return {};
    return time.second() == 0 ? time.toString(QStringLiteral("HH:mm")) : time.toString(QStringLiteral("HH:mm:ss"));
}
QString weekModeSuffix(WeekScheduleMode mode)
{
    if (mode == WeekScheduleMode::Odd) return QStringLiteral("（单周）");
    if (mode == WeekScheduleMode::Even) return QStringLiteral("（双周）");
    return {};
}
class PointsCommand final : public QUndoCommand {
public:
    PointsCommand(const QString& title, std::function<void(bool)> apply) : QUndoCommand(title), apply_(std::move(apply)) {}
    void undo() override { apply_(false); }
    void redo() override { apply_(true); }
private:
    std::function<void(bool)> apply_;
};
}

TimeLinesTab::TimeLinesTab(ProfileEditSession* session, QWidget* parent) : ElaScrollPage(parent), session_(session)
{
    using namespace AppUi;
    undo_ = new QUndoStack(this);
    auto* layout = page(this, tr("时间线管理"));
    auto* selector = section(layout, tr("时间线"));
    lines_ = new ElaComboBox; lines_->setAccessibleName(tr("时间线"));
    lines_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    lines_->setMinimumWidth(220);
    lines_->setMaximumWidth(360);
    lines_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    lines_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto* lineRow = new QHBoxLayout;
    lineRow->setSpacing(Metrics::ActionSpacing);
    lineRow->addWidget(lines_, 1);
    lineRow->addStretch(1);
    selector->addLayout(lineRow);
    auto* actions = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    actions->setIsAnimation(false);
    auto* create = compactButton(tr("新增时间线"), nullptr, true);
    duplicateLine_ = compactButton(tr("复制时间线"));
    rename_ = compactButton(tr("重命名"));
    removeLine_ = compactButton(tr("删除时间线"));
    buildFromSchedule_ = compactButton(tr("从课表构建"));
    for (auto* control : {create, duplicateLine_, rename_, removeLine_, buildFromSchedule_})
        actions->addWidget(control);
    selector->addLayout(actions);
    auto* tools = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    tools->setIsAnimation(false);
    add_ = compactButton(tr("新增时段"), nullptr, true);
    duplicatePoint_ = compactButton(tr("复制时段"));
    remove_ = compactButton(tr("删除"));
    auto* undo = compactButton(tr("撤销"));
    auto* redo = compactButton(tr("重做"));
    for (auto* control : {add_, duplicatePoint_, remove_, undo, redo})
        tools->addWidget(control);
    layout->addLayout(tools);
    auto* content = new QWidget(this);
    columns_ = new QBoxLayout(QBoxLayout::LeftToRight, content);
    columns_->setContentsMargins(0, 0, 0, 0); columns_->setSpacing(Metrics::PageSpacing);
    auto* axis = new ElaScrollPageArea(content);
    configureCard(axis);
    axis->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* axisLayout = new QVBoxLayout(axis); axisLayout->setContentsMargins(12, 12, 12, 12); axisLayout->setSpacing(8);
    auto* zoomTools = new QHBoxLayout;
    zoomTools->setSpacing(Metrics::ActionSpacing);
    zoomOut_ = compactButton(QStringLiteral("−")); zoomIn_ = compactButton(QStringLiteral("+"));
    for (auto* control : {zoomOut_, zoomIn_}) control->setFixedWidth(44);
    zoomOut_->setAccessibleName(tr("缩小")); zoomIn_->setAccessibleName(tr("放大"));
    auto* resetZoom = compactButton(tr("重置")); zoomText_ = caption(QStringLiteral("100%"), axis); zoomText_->setAlignment(Qt::AlignCenter);
    zoomTools->addWidget(zoomOut_); zoomTools->addWidget(zoomText_); zoomTools->addWidget(zoomIn_); zoomTools->addStretch(); zoomTools->addWidget(resetZoom);
    axisLayout->addLayout(zoomTools);
    empty_ = caption(tr("暂无时段"), axis); axisLayout->addWidget(empty_);
    scroll_ = transparentScrollArea(axis, {}); scroll_->setObjectName(QStringLiteral("timeLineScroll"));
    scroll_->setIsGrabGesture(false); scroll_->setIsOverShoot(Qt::Vertical, false);
    scroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    canvas_ = new TimeLineCanvas; scroll_->setWidget(canvas_); axisLayout->addWidget(scroll_);
    columns_->addWidget(axis, 1);
    auto* panel = new ElaScrollPageArea(content);
    panel->setObjectName(QStringLiteral("timeLineEditorPanel"));
    configureCard(panel);
    panel->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    auto* panelLayout = new QVBoxLayout(panel);
    configureCardLayout(panelLayout);
    auto* panelHeading = text(tr("编辑时段"), panel, Metrics::SectionTitleSize);
    auto panelFont = panelHeading->font(); panelFont.setWeight(QFont::Medium); panelHeading->setFont(panelFont);
    panelLayout->addWidget(panelHeading);
    editor_ = new QWidget(panel); auto* fields = new QVBoxLayout(editor_); fields->setContentsMargins(0, 0, 0, 0); fields->setSpacing(Metrics::CardSpacing);
    fields->addWidget(text(tr("开始时间"))); start_ = new TimePicker(QTime(8, 0)); start_->setObjectName(QStringLiteral("timeLineStart"));
    start_->setAccessibleName(tr("开始时间")); fields->addWidget(start_);
    fields->addWidget(text(tr("结束时间"))); end_ = new TimePicker(QTime(8, 45)); end_->setObjectName(QStringLiteral("timeLineEnd"));
    end_->setAccessibleName(tr("结束时间")); fields->addWidget(end_);
    panelLayout->addWidget(editor_); panelLayout->addStretch(); columns_->addWidget(panel);
    layout->addWidget(content); layout->addStretch();
    connect(create, &ElaPushButton::clicked, this, [this] { editLine(true); });
    connect(duplicateLine_, &ElaPushButton::clicked, this, &TimeLinesTab::duplicateLine);
    connect(rename_, &ElaPushButton::clicked, this, [this] { editLine(false); });
    connect(removeLine_, &ElaPushButton::clicked, this, &TimeLinesTab::removeLine);
    connect(buildFromSchedule_, &ElaPushButton::clicked, this, &TimeLinesTab::buildFromSchedules);
    connect(lines_, qOverload<int>(&ElaComboBox::currentIndexChanged), this, &TimeLinesTab::switchLine);
    connect(add_, &ElaPushButton::clicked, this, [this] { addPoint(); });
    connect(duplicatePoint_, &ElaPushButton::clicked, this, &TimeLinesTab::duplicatePoint);
    connect(remove_, &ElaPushButton::clicked, this, &TimeLinesTab::removePoint);
    const auto doUndo = [this] { canvas_->cancelDrag(); undo_->undo(); };
    const auto doRedo = [this] { canvas_->cancelDrag(); undo_->redo(); };
    connect(undo, &ElaPushButton::clicked, this, doUndo); connect(redo, &ElaPushButton::clicked, this, doRedo);
    undo->setEnabled(false); redo->setEnabled(false);
    connect(undo_, &QUndoStack::canUndoChanged, undo, &ElaPushButton::setEnabled);
    connect(undo_, &QUndoStack::canRedoChanged, redo, &ElaPushButton::setEnabled);
    auto* undoKey = new QShortcut(QKeySequence::Undo, this); undoKey->setContext(Qt::WidgetWithChildrenShortcut);
    auto* redoKey = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Y), this); redoKey->setContext(Qt::WidgetWithChildrenShortcut);
    connect(undoKey, &QShortcut::activated, this, doUndo); connect(redoKey, &QShortcut::activated, this, doRedo);
    connect(zoomOut_, &ElaPushButton::clicked, this, [this] { changeZoom(canvas_->zoom() - 25); });
    connect(zoomIn_, &ElaPushButton::clicked, this, [this] { changeZoom(canvas_->zoom() + 25); });
    connect(resetZoom, &ElaPushButton::clicked, this, [this] { changeZoom(100); });
    connect(canvas_, &TimeLineCanvas::selectionRequested, this, [this] { syncSelection(); });
    connect(canvas_, &TimeLineCanvas::timeChangeRequested, this, [this](int index, QTime start, QTime end) {
        auto points = displayed_; if (index < 0 || index >= points.size()) return;
        points[index] = TimeLinePoint(start, end); QString message;
        if (!pushChange(points, index, tr("调整时段"), &message)) error(this, message);
    });
    connect(canvas_, &TimeLineCanvas::invalidChange, this, [this](const QString& message) { error(this, message); });
    connect(canvas_, &TimeLineCanvas::addRequested, this, &TimeLinesTab::addPoint);
    connect(canvas_, &TimeLineCanvas::previewChanged, this, [this](QTime start, QTime end) {
        if (start.isValid()) start_->setTime(start);
        if (end.isValid()) end_->setTime(end);
    });
    connect(canvas_, &TimeLineCanvas::previewFinished, this, &TimeLinesTab::syncSelection);
    connect(start_, &TimePicker::timeChanged, this, &TimeLinesTab::changeSelectedTime);
    connect(end_, &TimePicker::timeChanged, this, &TimeLinesTab::changeSelectedTime);
    connect(session_, &ProfileEditSession::changed, this, &TimeLinesTab::refresh);
    connect(session_, &ProfileEditSession::draftReset, this, [this] {
        undo_->clear(); canvas_->cancelDrag(); canvas_->setSelectedIndex(-1); syncSelection(); scrollToSelection(true);
    });
    refresh(); updateLayout();
}
void TimeLinesTab::refresh()
{
    const int previous = lines_->currentIndex();
    { QSignalBlocker blocker(lines_); lines_->clear();
      for (const auto& line : session_->draft().timeLines) lines_->addItem(line.name);
      if (lines_->count()) lines_->setCurrentIndex(qBound(0, previous, lines_->count() - 1)); }
    if (currentLine_ != lines_->currentIndex()) { switchLine(); return; }
    const bool enabled = currentLine_ >= 0;
    const bool hasSchedules = !session_->draft().schedules.isEmpty();
    duplicateLine_->setEnabled(enabled);
    rename_->setEnabled(enabled); removeLine_->setEnabled(enabled); add_->setEnabled(enabled); canvas_->setEnabled(enabled);
    buildFromSchedule_->setEnabled(hasSchedules);
    buildFromSchedule_->setToolTip(hasSchedules ? QString() : tr("请先在“课表管理”中添加周课表"));
    const auto points = enabled ? session_->draft().timeLines[currentLine_].timePoints : QList<TimeLinePoint>();
    if (!samePoints(points, displayed_)) {
        if (!applying_) undo_->clear();
        displayed_ = points; canvas_->setTimePoints(points);
    }
    empty_->setVisible(points.isEmpty()); syncSelection();
}
void TimeLinesTab::switchLine()
{
    canvas_->cancelDrag(); undo_->clear(); currentLine_ = lines_->currentIndex();
    displayed_ = currentLine_ >= 0 ? session_->draft().timeLines[currentLine_].timePoints : QList<TimeLinePoint>();
    canvas_->setTimePoints(displayed_); canvas_->setSelectedIndex(-1);
    refresh(); scrollToSelection(true);
}
void TimeLinesTab::syncSelection()
{
    const int index = canvas_->selectedIndex();
    const bool selected = index >= 0 && index < displayed_.size();
    duplicatePoint_->setEnabled(selected);
    remove_->setEnabled(selected); editor_->setEnabled(selected);
    if (selected) { start_->setTime(displayed_[index].startTime); end_->setTime(displayed_[index].endTime); }
}
void TimeLinesTab::editLine(bool create)
{
    using namespace AppUi;
    const int index = currentLine_;
    if (!create && (index < 0 || index >= session_->draft().timeLines.size())) return;
    const quint64 revision = session_->resetRevision();
    auto* dialog = new FormDialog(this, create ? tr("新增时间线") : tr("重命名时间线"));
    auto* name = dialog->line(tr("名称"), create ? QString() : session_->draft().timeLines[index].name);
    dialog->submit = [this, revision, create, index, name] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        const auto value = name->text().trimmed();
        if (value.isEmpty()) return tr("时间线名称不能为空");
        if (create) session_->edit().timeLines.append(TimeLine(value));
        else {
            auto& lines = session_->edit().timeLines;
            if (index < 0 || index >= lines.size())
                return tr("时间线已变化，请关闭并重新打开此窗口");
            lines[index].name = value;
        }
        session_->notifyChanged(); return QString();
    };
    if (run(dialog) && create) lines_->setCurrentIndex(lines_->count() - 1);
}
void TimeLinesTab::duplicateLine()
{
    using namespace AppUi;
    const int sourceIndex = currentLine_;
    if (sourceIndex < 0 || sourceIndex >= session_->draft().timeLines.size()) return;
    const quint64 revision = session_->resetRevision();
    const auto& source = session_->draft().timeLines[sourceIndex];
    const QString defaultName = ProfileEditSession::suggestUniqueTimeLineName(
        session_->draft().timeLines, tr("%1 副本").arg(source.name.trimmed()));
    auto* dialog = new FormDialog(this, tr("复制时间线"));
    dialog->message(tr("将复制“%1”的全部 %2 个时段。").arg(source.name).arg(source.timePoints.size()));
    auto* name = dialog->line(tr("新名称"), defaultName);
    dialog->submit = [this, revision, sourceIndex, name] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        QString message;
        session_->duplicateTimeLine(sourceIndex, name->text(), &message);
        return message;
    };
    if (run(dialog)) lines_->setCurrentIndex(lines_->count() - 1);
}
void TimeLinesTab::buildFromSchedules()
{
    using namespace AppUi;
    if (session_->draft().schedules.isEmpty()) return;
    const quint64 revision = session_->resetRevision();
    auto* dialog = new FormDialog(this, tr("从课表构建时间线"), tr("构建"));
    auto* scope = new ElaComboBox(dialog);
    scope->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    scope->addItem(tr("全部周课表"), -1);
    const auto& schedules = session_->draft().schedules;
    for (int i = 0; i < schedules.size(); ++i) {
        const QString label = schedules[i].name.trimmed().isEmpty()
            ? tr("未命名课表 %1").arg(i + 1) : schedules[i].name.trimmed();
        scope->addItem(label + weekModeSuffix(schedules[i].mode), i);
    }
    dialog->field(tr("扫描范围"), scope);

    auto* mode = new ElaComboBox(dialog);
    mode->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    mode->addItem(tr("追加新时间线（跳过已有重复）"), 0);
    mode->addItem(tr("替换现有全部时间线"), 1);
    dialog->field(tr("应用方式"), mode);

    auto* replaceWarning = warningText({}, dialog);
    replaceWarning->hide();
    dialog->widget(replaceWarning);

    auto* skippedWarning = warningText({}, dialog);
    skippedWarning->hide();
    dialog->widget(skippedWarning);

    auto* summary = caption({}, dialog);
    dialog->widget(summary);

    auto* previewContainer = new QWidget(dialog);
    previewContainer->setMinimumWidth(0);
    previewContainer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    auto* previewLayout = new QVBoxLayout(previewContainer);
    previewLayout->setContentsMargins(0, 0, 0, 0);
    previewLayout->setSpacing(Metrics::ActionSpacing);
    dialog->widget(previewContainer);

    struct PreviewRow
    {
        QPointer<ElaCheckBox> check;
        QPointer<ElaLineEdit> name;
        QPointer<ElaText> meta;
        ProfileEditSession::BuiltTimeLineCandidate candidate;
    };
    auto rows = std::make_shared<QList<PreviewRow>>();

    const auto metaText = [](const ProfileEditSession::BuiltTimeLineCandidate& candidate, bool replace) {
        QString span;
        if (!candidate.timePoints.isEmpty()) {
            span = tr("%1 – %2").arg(formatPointTime(candidate.timePoints.first().startTime),
                                     formatPointTime(candidate.timePoints.last().endTime));
        }
        QString status;
        if (replace)
            status = tr("替换后生成");
        else if (candidate.existsInDraft)
            status = tr("与“%1”相同（默认跳过）").arg(candidate.existingName);
        else
            status = tr("新建");
        return span.isEmpty()
            ? tr("%1 个时段 · %2").arg(candidate.timePoints.size()).arg(status)
            : tr("%1 个时段 · %2 · %3").arg(candidate.timePoints.size()).arg(span, status);
    };

    const auto updateModePresentation = [this, revision, mode, replaceWarning, rows, metaText](bool resetChecks) {
        if (session_->resetRevision() != revision) return;
        const bool replace = mode->currentData().toInt() == 1;
        const int existingCount = int(session_->draft().timeLines.size());
        if (replace && existingCount > 0) {
            replaceWarning->setText(tr("将删除现有的 %1 条时间线，并在点击“构建”后再次确认。").arg(existingCount));
            replaceWarning->show();
        } else {
            replaceWarning->hide();
        }
        for (auto& row : *rows) {
            if (resetChecks && row.check) {
                const bool shouldCheck = replace || !row.candidate.existsInDraft;
                row.check->setChecked(shouldCheck);
            }
            if (row.name && row.check) row.name->setEnabled(row.check->isChecked());
            if (row.meta) row.meta->setText(metaText(row.candidate, replace));
        }
    };

    const auto rebuildPreview = [this, revision, scope, mode, skippedWarning, summary, previewContainer, previewLayout,
                                 rows, metaText, updateModePresentation] {
        if (session_->resetRevision() != revision) return;
        rows->clear();
        while (auto* item = previewLayout->takeAt(0)) {
            if (auto* w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
        const auto result = ProfileEditSession::previewTimeLinesFromSchedules(
            session_->draft(), scope->currentData().toInt());
        if (!result.skippedDays.isEmpty()) {
            skippedWarning->setText(tr("已跳过 %1 个无效或时段重叠的日课表：\n%2")
                .arg(result.skippedDays.size()).arg(result.skippedDays.join(QLatin1Char('\n'))));
            skippedWarning->show();
        } else {
            skippedWarning->hide();
        }

        int duplicateCount = 0;
        for (const auto& candidate : result.candidates)
            if (candidate.existsInDraft) ++duplicateCount;

        if (result.candidates.isEmpty()) {
            summary->setText(result.emptyDayCount > 0
                ? tr("共跳过 %1 个无课程日，未发现可用于构建的作息。").arg(result.emptyDayCount)
                : tr("所选课表范围内没有可用于构建的有效课程时段。"));
            updateModePresentation(false);
            previewContainer->updateGeometry();
            return;
        }

        QString summaryText = tr("共识别 %1 套作息").arg(result.candidates.size());
        if (duplicateCount > 0) summaryText += tr("，其中 %1 套已存在于当前档案").arg(duplicateCount);
        if (result.emptyDayCount > 0) summaryText += tr("（已跳过 %1 个空日）").arg(result.emptyDayCount);
        summary->setText(summaryText);

        const bool replace = mode->currentData().toInt() == 1;
        for (const auto& candidate : result.candidates) {
            auto* card = new ElaScrollPageArea(previewContainer);
            configureCard(card);
            auto* cardLayout = new QVBoxLayout(card);
            cardLayout->setSizeConstraint(QLayout::SetMinimumSize);
            cardLayout->setContentsMargins(12, 10, 12, 10);
            cardLayout->setSpacing(6);

            auto* topRow = new QHBoxLayout;
            topRow->setSpacing(Metrics::ActionSpacing);
            auto* check = new ElaCheckBox(card);
            check->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
            check->setAccessibleName(tr("选择 %1").arg(candidate.suggestedName));
            const bool initialChecked = replace || !candidate.existsInDraft;
            check->setChecked(initialChecked);

            auto* nameEdit = new ElaLineEdit(card);
            nameEdit->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
            nameEdit->setText(candidate.suggestedName);
            nameEdit->setPlaceholderText(tr("时间线名称"));
            nameEdit->setAccessibleName(tr("%1 的名称").arg(candidate.suggestedName));
            nameEdit->setEnabled(initialChecked);
            topRow->addWidget(check, 0, Qt::AlignVCenter);
            topRow->addWidget(nameEdit, 1, Qt::AlignVCenter);
            cardLayout->addLayout(topRow);

            auto* infoLayout = new QVBoxLayout;
            infoLayout->setContentsMargins(0, 0, 0, 0);
            infoLayout->setSpacing(2);
            auto* meta = caption(metaText(candidate, replace), card);
            infoLayout->addWidget(meta);
            auto* source = caption(tr("来源：%1").arg(candidate.sources.join(QStringLiteral("；"))), card);
            infoLayout->addWidget(source);
            cardLayout->addLayout(infoLayout);

            QObject::connect(check, &ElaCheckBox::toggled, nameEdit, &ElaLineEdit::setEnabled);
            previewLayout->addWidget(card);
            rows->append({check, nameEdit, meta, candidate});
        }
        updateModePresentation(false);
        previewContainer->updateGeometry();
    };

    QObject::connect(scope, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog, rebuildPreview);
    QObject::connect(mode, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog,
                     [updateModePresentation] { updateModePresentation(true); });
    rebuildPreview();

    QList<TimeLine> pendingLines;
    bool pendingReplace = false;
    dialog->submit = [this, revision, mode, rows, &pendingLines, &pendingReplace] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        QList<TimeLine> selected;
        for (const auto& row : *rows) {
            if (!row.check || !row.check->isChecked()) continue;
            const QString name = row.name ? row.name->text().trimmed() : QString();
            if (name.isEmpty()) return tr("已勾选的时间线名称不能为空");
            QString pointError;
            if (!ProfileEditSession::validateTimePoints(row.candidate.timePoints, &pointError)) return pointError;
            TimeLine line(name);
            line.timePoints = row.candidate.timePoints;
            selected.append(std::move(line));
        }
        if (selected.isEmpty()) return tr("请至少勾选一条要生成的时间线");
        pendingLines = std::move(selected);
        pendingReplace = mode->currentData().toInt() == 1;
        return QString();
    };

    if (!run(dialog)) return;
    if (pendingReplace && !session_->draft().timeLines.isEmpty()) {
        const QString confirmMessage = tr("确定删除现有的 %1 条时间线，并替换为选中的 %2 条时间线？")
            .arg(session_->draft().timeLines.size()).arg(pendingLines.size());
        if (!confirm(this, tr("确认替换时间线"), confirmMessage)) return;
    }
    if (session_->resetRevision() != revision) {
        error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    const int oldCount = int(session_->draft().timeLines.size());
    if (pendingReplace) {
        undo_->clear();
        canvas_->cancelDrag();
    }
    QString failure;
    if (!session_->applyBuiltTimeLines(pendingLines, pendingReplace, &failure)) {
        error(this, failure);
        return;
    }
    lines_->setCurrentIndex(pendingReplace ? 0 : oldCount);
    const QString resultMessage = pendingReplace
        ? tr("已替换为 %1 条时间线。").arg(pendingLines.size())
        : tr("已新增 %1 条时间线。").arg(pendingLines.size());
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("构建成功"), resultMessage, 3500, window());
}
void TimeLinesTab::removeLine()
{
    using namespace AppUi;
    const int line = currentLine_;
    if (line < 0 || line >= session_->draft().timeLines.size()) return;
    const quint64 revision = session_->resetRevision();
    if (!confirm(this, tr("删除时间线"), tr("确定删除“%1”及其全部时段？").arg(lines_->currentText()))) return;
    if (session_->resetRevision() != revision || currentLine_ != line ||
        line < 0 || line >= session_->draft().timeLines.size()) {
        error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    undo_->clear(); canvas_->cancelDrag();
    session_->edit().timeLines.removeAt(line); currentLine_ = -1; session_->notifyChanged();
}
bool TimeLinesTab::pushChange(const QList<TimeLinePoint>& points, int selection, const QString& title, QString* error)
{
    if (currentLine_ < 0) { if (error) *error = tr("请选择时间线"); return false; }
    if (!ProfileEditSession::validateTimePoints(points, error)) return false;
    if (samePoints(points, displayed_)) return true;
    const auto before = displayed_; const int beforeSelection = canvas_->selectedIndex();
    undo_->push(new PointsCommand(title, [this, before, points, beforeSelection, selection](bool forward) {
        applySnapshot(forward ? points : before, forward ? selection : beforeSelection);
    }));
    return true;
}
void TimeLinesTab::applySnapshot(const QList<TimeLinePoint>& points, int selection)
{
    applying_ = true;
    QString message;
    const bool accepted = session_->replaceTimePoints(currentLine_, points, &message);
    applying_ = false;
    if (!accepted) { AppUi::error(this, message); return; }
    canvas_->setSelectedIndex(selection); syncSelection(); scrollToSelection();
}
void TimeLinesTab::addPoint(QTime requested)
{
    using namespace AppUi;
    if (currentLine_ < 0) return;
    const int line = currentLine_;
    const quint64 revision = session_->resetRevision();
    if (!requested.isValid()) {
        const int selected = canvas_->selectedIndex();
        requested = selected >= 0 ? displayed_[selected].endTime : QTime(8, 0);
        if (selected < 0 && !displayed_.isEmpty()) {
            requested = QTime(0, 0);
            for (const auto& point : displayed_) if (point.endTime > requested) requested = point.endTime;
        }
    }
    const int second = qBound(0, QTime(0, 0).secsTo(requested), 86398);
    auto* dialog = new FormDialog(this, tr("新增时段"));
    auto* from = new TimePicker(QTime(0, 0).addSecs(second));
    auto* to = new TimePicker(QTime(0, 0).addSecs(qMin(second + 45 * 60, 86399)));
    dialog->field(tr("开始时间"), from); dialog->field(tr("结束时间"), to);
    dialog->submit = [this, revision, line, from, to] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        if (currentLine_ != line) return tr("时间线已切换");
        auto points = displayed_; points.append(TimeLinePoint(from->time(), to->time()));
        QString message; pushChange(points, points.size() - 1, tr("新增时段"), &message); return message;
    };
    run(dialog);
}
void TimeLinesTab::duplicatePoint()
{
    const int line = currentLine_;
    const int index = canvas_->selectedIndex();
    if (line < 0 || index < 0 || index >= displayed_.size()) return;
    canvas_->cancelDrag();
    TimeLinePoint copy(QTime(8, 0), QTime(8, 45));
    QString message;
    if (!ProfileEditSession::suggestDuplicatedPoint(displayed_, index, &copy, &message)) {
        AppUi::error(this, message);
        return;
    }
    auto points = displayed_;
    points.append(copy);
    if (!pushChange(points, int(points.size()) - 1, tr("复制时段"), &message))
        AppUi::error(this, message);
}
void TimeLinesTab::removePoint()
{
    const int line = currentLine_;
    const int index = canvas_->selectedIndex();
    if (line < 0 || index < 0 || index >= displayed_.size()) return;
    const quint64 revision = session_->resetRevision();
    if (!AppUi::confirm(this, tr("删除时段"), tr("确定删除所选时段？"))) return;
    if (session_->resetRevision() != revision || currentLine_ != line ||
        index < 0 || index >= displayed_.size()) {
        AppUi::error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    auto points = displayed_; points.removeAt(index);
    QString message;
    if (!pushChange(points, points.isEmpty() ? -1 : qMin(index, int(points.size()) - 1), tr("删除时段"), &message)) AppUi::error(this, message);
}
void TimeLinesTab::changeSelectedTime()
{
    const int index = canvas_->selectedIndex();
    if (index < 0) return;
    auto points = displayed_; points[index] = TimeLinePoint(start_->time(), end_->time());
    QString message;
    if (!pushChange(points, index, tr("编辑时间"), &message)) { syncSelection(); AppUi::error(this, message); }
}
void TimeLinesTab::scrollToSelection(bool initial)
{
    QTimer::singleShot(0, this, [this, initial] {
        const int selected = canvas_->selectedIndex();
        if (!initial && selected >= 0) {
            const auto rect = canvas_->pointRect(selected);
            const int visibleTop = scroll_->verticalScrollBar()->value(), visibleBottom = visibleTop + scroll_->viewport()->height();
            if (rect.top() < visibleTop + 12 || rect.bottom() > visibleBottom - 12)
                scroll_->verticalScrollBar()->setValue(qMax(0, int(rect.top()) - 30));
        } else if (initial) {
            QTime first;
            for (const auto& point : displayed_) if (point.startTime.isValid() && (!first.isValid() || point.startTime < first)) first = point.startTime;
            int second = !first.isValid() ? 7 * 3600 : qMax(0, QTime(0, 0).secsTo(first) - 1800);
            scroll_->verticalScrollBar()->setValue(qMax(0, qRound(canvas_->yForSeconds(second)) - 12));
        }
    });
}
void TimeLinesTab::changeZoom(int zoom)
{
    const int anchor = canvas_->secondsAtY(scroll_->verticalScrollBar()->value() + scroll_->viewport()->height() / 2.0);
    canvas_->setZoom(zoom);
    zoomText_->setText(QStringLiteral("%1%").arg(canvas_->zoom()));
    zoomOut_->setEnabled(canvas_->zoom() > 50); zoomIn_->setEnabled(canvas_->zoom() < 300);
    scroll_->verticalScrollBar()->setValue(qRound(canvas_->yForSeconds(anchor) - scroll_->viewport()->height() / 2.0));
}
void TimeLinesTab::focusItem(int index, int row)
{
    lines_->setCurrentIndex(index); canvas_->setSelectedIndex(row); syncSelection(); scrollToSelection(); canvas_->setFocus();
}
void TimeLinesTab::resizeEvent(QResizeEvent* event)
{
    ElaScrollPage::resizeEvent(event); updateLayout();
}
void TimeLinesTab::updateLayout()
{
    if (!columns_) return;
    const bool narrow = width() < 830;
    const auto desired = narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    const bool directionChanged = columns_->direction() != desired;
    if (directionChanged) columns_->setDirection(desired);
    auto* panel = editor_->parentWidget();
    panel->setMinimumWidth(narrow ? 0 : 238); panel->setMaximumWidth(narrow ? QWIDGETSIZE_MAX : 258);
    scroll_->setFixedHeight(narrow ? 300 : qMax(220, height() - 350));
    if (directionChanged) {
        columns_->invalidate();
        columns_->activate();
        updateGeometry();
    }
}
