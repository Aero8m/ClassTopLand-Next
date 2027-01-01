#include "SchedulesTab.h"
#include "../ProfileEditSession.h"
#include "../../Ui/UiWidgets.h"
#include <ElaComboBox.h>
#include <ElaFlowLayout.h>
#include <ElaLineEdit.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaTableView.h>
#include <ElaText.h>
#include <QHBoxLayout>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QVBoxLayout>
#include <algorithm>

namespace {
QStringList dayNames() { return {QStringLiteral("星期一"), QStringLiteral("星期二"), QStringLiteral("星期三"),
    QStringLiteral("星期四"), QStringLiteral("星期五"), QStringLiteral("星期六"), QStringLiteral("星期日")}; }
QString modeText(WeekScheduleMode mode)
{
    switch (mode) { case WeekScheduleMode::All: return QStringLiteral("全部周");
    case WeekScheduleMode::Odd: return QStringLiteral("单周"); case WeekScheduleMode::Even: return QStringLiteral("双周"); }
    return QStringLiteral("无效模式");
}
}

SchedulesTab::SchedulesTab(ProfileEditSession* session, QWidget* parent) : ElaScrollPage(parent), session_(session)
{
    using namespace AppUi;
    auto* layout = page(this, tr("课表管理"));
    auto* settings = section(layout, tr("周课表"));
    weeks_ = new ElaComboBox; weeks_->setAccessibleName(tr("周课表"));
    weeks_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    weeks_->setMinimumWidth(220);
    weeks_->setMaximumWidth(360);
    weeks_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    weeks_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto* weekRow = new QHBoxLayout;
    weekRow->setSpacing(Metrics::ActionSpacing);
    weekRow->addWidget(weeks_, 1);
    weekRow->addStretch(1);
    settings->addLayout(weekRow);
    auto* weekActions = new QHBoxLayout;
    weekActions->setSpacing(Metrics::ActionSpacing);
    auto* create = button(tr("新增课表"), nullptr, true);
    create->setObjectName(QStringLiteral("addWeekSchedule"));
    editWeek_ = button(tr("编辑课表")); removeWeek_ = button(tr("删除课表")); mode_ = caption({}, this);
    weekActions->addWidget(create); weekActions->addWidget(editWeek_); weekActions->addWidget(removeWeek_);
    weekActions->addStretch(); weekActions->addWidget(mode_); settings->addLayout(weekActions);
    auto* courses = section(layout, tr("日课表与课程"));
    auto* days = new QHBoxLayout;
    days->setSpacing(Metrics::ActionSpacing);
    weekdays_ = new ElaComboBox; weekdays_->addItems(dayNames()); weekdays_->setMinimumWidth(120);
    weekdays_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    weekdays_->setAccessibleName(tr("适用星期"));
    dayName_ = caption({}, this); editDay_ = compactButton(tr("编辑日课表")); removeDay_ = compactButton(tr("移除星期"));
    dayName_->setIsWrapAnywhere(true);
    days->addWidget(weekdays_); days->addWidget(dayName_, 1); courses->addLayout(days);
    auto* courseActions = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    courseActions->setIsAnimation(false);
    add_ = compactButton(tr("新增课程"), nullptr, true); edit_ = compactButton(tr("编辑")); remove_ = compactButton(tr("删除"));
    for (auto* control : {add_, edit_, remove_, editDay_, removeDay_}) courseActions->addWidget(control);
    courses->addLayout(courseActions);
    empty_ = caption(tr("暂无课程"), this); courses->addWidget(empty_);
    table_ = table(courses, {tr("序号"), tr("科目"), tr("开始时间"), tr("结束时间")}, model_);
    auto* timeLines = section(layout, tr("应用时间线"));
    auto* lineActions = new QHBoxLayout;
    lineActions->setSpacing(Metrics::ActionSpacing);
    lines_ = new ElaComboBox; lines_->setAccessibleName(tr("时间线"));
    lines_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    lines_->setMinimumWidth(180);
    lines_->setMaximumWidth(360);
    lines_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    lines_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    apply_ = button(tr("应用到当天")); lineActions->addWidget(lines_, 1); lineActions->addStretch(1); lineActions->addWidget(apply_); timeLines->addLayout(lineActions);
    layout->addStretch();
    connect(create, &ElaPushButton::clicked, this, [this] { editWeek(true); });
    connect(editWeek_, &ElaPushButton::clicked, this, [this] { editWeek(false); });
    connect(removeWeek_, &ElaPushButton::clicked, this, &SchedulesTab::removeWeek);
    connect(editDay_, &ElaPushButton::clicked, this, &SchedulesTab::editDay);
    connect(removeDay_, &ElaPushButton::clicked, this, &SchedulesTab::removeDay);
    connect(weeks_, qOverload<int>(&ElaComboBox::currentIndexChanged), this, &SchedulesTab::refreshCourses);
    connect(weekdays_, qOverload<int>(&ElaComboBox::currentIndexChanged), this, &SchedulesTab::refreshCourses);
    connect(lines_, qOverload<int>(&ElaComboBox::currentIndexChanged), this, [this] {
        apply_->setEnabled(weeks_->currentIndex() >= 0 && lines_->currentIndex() >= 0);
    });
    connect(add_, &ElaPushButton::clicked, this, [this] { editCourse(-1); });
    connect(edit_, &ElaPushButton::clicked, this, [this] { editCourse(AppUi::selected(table_)); });
    connect(remove_, &ElaPushButton::clicked, this, &SchedulesTab::removeCourse);
    connect(apply_, &ElaPushButton::clicked, this, &SchedulesTab::applyLine);
    connect(table_, &ElaTableView::doubleClicked, this, [this] { editCourse(AppUi::selected(table_)); });
    connect(table_->selectionModel(), &QItemSelectionModel::selectionChanged, this, [this] {
        const bool enabled = AppUi::selected(table_) >= 0; edit_->setEnabled(enabled); remove_->setEnabled(enabled);
    });
    connect(session_, &ProfileEditSession::changed, this, &SchedulesTab::refresh);
    refresh();
}

int SchedulesTab::dayIndex() const
{
    const int week = weeks_->currentIndex();
    if (week < 0 || week >= session_->draft().schedules.size()) return -1;
    const auto& days = session_->draft().schedules[week].daySchedules;
    for (int i = 0; i < days.size(); ++i) if (days[i].enableDay == weekdays_->currentIndex() + 1) return i;
    return -1;
}
void SchedulesTab::refresh()
{
    const int week = weeks_->currentIndex(), line = lines_->currentIndex();
    { QSignalBlocker blocker(weeks_); weeks_->clear();
      for (const auto& value : session_->draft().schedules) weeks_->addItem(value.name);
      if (weeks_->count()) weeks_->setCurrentIndex(qBound(0, week, weeks_->count() - 1)); }
    { QSignalBlocker blocker(lines_); lines_->clear();
      for (const auto& value : session_->draft().timeLines) lines_->addItem(value.name);
      if (lines_->count()) lines_->setCurrentIndex(qBound(0, line, lines_->count() - 1)); }
    refreshCourses();
}
void SchedulesTab::refreshCourses()
{
    using namespace AppUi;
    const int selection = selected(table_);
    model_->removeRows(0, model_->rowCount());
    const int week = weeks_->currentIndex(), day = dayIndex();
    const bool validWeek = week >= 0 && week < session_->draft().schedules.size();
    editWeek_->setEnabled(validWeek); removeWeek_->setEnabled(validWeek); weekdays_->setEnabled(validWeek);
    editDay_->setEnabled(validWeek); editDay_->setText(day < 0 ? tr("添加星期") : tr("编辑日课表"));
    removeDay_->setEnabled(day >= 0); add_->setEnabled(day >= 0);
    apply_->setEnabled(validWeek && lines_->currentIndex() >= 0);
    mode_->setText(validWeek ? modeText(session_->draft().schedules[week].mode) : QString());
    dayName_->setText(day >= 0 ? session_->draft().schedules[week].daySchedules[day].name : QString());
    if (day >= 0) {
        const auto& courses = session_->draft().schedules[week].daySchedules[day].classes;
        QList<int> order;
        for (int i = 0; i < courses.size(); ++i) order.append(i);
        std::stable_sort(order.begin(), order.end(), [&courses](int a, int b) { return courses[a].startTime < courses[b].startTime; });
        for (int i = 0; i < order.size(); ++i) {
            const auto& course = courses[order[i]];
            appendRow(model_, {QString::number(i + 1), course.subject.isEmpty() ? tr("未设置") : course.subject,
                course.startTime.toString("HH:mm:ss"), course.endTime.toString("HH:mm:ss")}, order[i]);
        }
    }
    select(table_, selection); emptyState(table_, empty_);
    edit_->setEnabled(selected(table_) >= 0); remove_->setEnabled(selected(table_) >= 0);
}
void SchedulesTab::editWeek(bool create)
{
    using namespace AppUi;
    const int index = weeks_->currentIndex();
    if (!create && (index < 0 || index >= session_->draft().schedules.size())) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = create ? QString() : session_->draft().schedules[index].id;
    auto* dialog = new FormDialog(this, create ? tr("新增周课表") : tr("编辑周课表"));
    auto* name = dialog->line(tr("名称"), create ? QString() : session_->draft().schedules[index].name);
    auto* mode = new ElaComboBox; mode->addItems({tr("全部周"), tr("单周"), tr("双周")});
    mode->setCurrentIndex(create ? 0 : static_cast<int>(session_->draft().schedules[index].mode)); dialog->field(tr("周模式"), mode);
    ElaComboBox* copyFrom = nullptr;
    if (create) {
        copyFrom = new ElaComboBox;
        copyFrom->addItem(tr("不复制"), -1);
        for (int i = 0; i < session_->draft().schedules.size(); ++i)
            copyFrom->addItem(session_->draft().schedules[i].name, i);
        dialog->field(tr("复制自"), copyFrom);
        connect(copyFrom, qOverload<int>(&ElaComboBox::currentIndexChanged), dialog, [this, revision, copyFrom, mode] {
            if (session_->resetRevision() != revision) return;
            const int source = copyFrom->currentData().toInt();
            mode->setCurrentIndex(source < 0 || source >= session_->draft().schedules.size()
                ? 0 : static_cast<int>(session_->draft().schedules[source].mode));
        });
    }
    dialog->submit = [this, revision, create, index, weekId, name, mode, copyFrom] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        if (name->text().trimmed().isEmpty()) return tr("课表名称不能为空");
        const auto selectedMode = static_cast<WeekScheduleMode>(mode->currentIndex());
        if (create) {
            WeekSchedule week(name->text().trimmed(), selectedMode);
            const int source = copyFrom->currentData().toInt();
            if (source >= 0) {
                if (source >= session_->draft().schedules.size())
                    return tr("复制来源已不存在，请关闭并重新打开此窗口");
                week.daySchedules = session_->draft().schedules[source].daySchedules;
            } else {
                const auto names = dayNames();
                for (int day = 1; day <= 7; ++day) week.daySchedules.append(DaySchedule(names[day - 1], day));
            }
            session_->edit().schedules.append(week);
        } else {
            auto& schedules = session_->edit().schedules;
            if (index < 0 || index >= schedules.size() || schedules[index].id != weekId)
                return tr("周课表已变化，请关闭并重新打开此窗口");
            auto& week = schedules[index];
            week.name = name->text().trimmed();
            week.mode = selectedMode;
        }
        session_->notifyChanged(); return QString();
    };
    if (run(dialog)) {
        if (create) weeks_->setCurrentIndex(weeks_->count() - 1);
        const int current = weeks_->currentIndex();
        if (current >= 0 && current < session_->draft().schedules.size() &&
            session_->draft().schedules[current].mode != WeekScheduleMode::All &&
            !session_->draft().semesterStartDate.isValid())
            ElaMessageBar::warning(ElaMessageBarType::TopRight, tr("单双周配置"), tr("请在“基本信息”中设置学期第一天，以启用单双周自动匹配。"), 6000, window());
    }
}
void SchedulesTab::removeWeek()
{
    const int index = weeks_->currentIndex();
    if (index < 0 || index >= session_->draft().schedules.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[index].id;
    if (!AppUi::confirm(this, tr("删除课表"), tr("确定删除“%1”及其全部课程？").arg(weeks_->currentText()))) return;
    if (session_->resetRevision() != revision || index < 0 ||
        index >= session_->draft().schedules.size() || session_->draft().schedules[index].id != weekId) {
        AppUi::error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    session_->edit().schedules.removeAt(index); session_->notifyChanged();
}
void SchedulesTab::editDay()
{
    using namespace AppUi;
    const int week = weeks_->currentIndex(), day = dayIndex(), weekday = weekdays_->currentIndex() + 1;
    if (week < 0 || week >= session_->draft().schedules.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[week].id;
    auto* dialog = new FormDialog(this, day < 0 ? tr("添加星期") : tr("编辑日课表"));
    auto* name = dialog->line(tr("日课表名称"), day < 0 ? dayNames()[weekday - 1] : session_->draft().schedules[week].daySchedules[day].name);
    auto* enabledDay = new ElaComboBox; enabledDay->addItems(dayNames()); enabledDay->setCurrentIndex(weekday - 1);
    dialog->field(tr("适用星期"), enabledDay);
    dialog->submit = [this, revision, week, weekId, day, name, enabledDay] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        if (name->text().trimmed().isEmpty()) return tr("日课表名称不能为空");
        auto& schedules = session_->edit().schedules;
        if (week < 0 || week >= schedules.size() || schedules[week].id != weekId)
            return tr("周课表已变化，请关闭并重新打开此窗口");
        auto& days = schedules[week].daySchedules;
        if (day >= days.size())
            return tr("日课表已变化，请关闭并重新打开此窗口");
        const int weekday = enabledDay->currentIndex() + 1;
        for (int i = 0; i < days.size(); ++i) if (i != day && days[i].enableDay == weekday) return tr("该星期已存在日课表");
        if (day < 0) days.append(DaySchedule(name->text().trimmed(), weekday));
        else { days[day].name = name->text().trimmed(); days[day].enableDay = weekday; }
        session_->notifyChanged(); return QString();
    };
    if (run(dialog)) weekdays_->setCurrentIndex(enabledDay->currentIndex());
}
void SchedulesTab::removeDay()
{
    const int week = weeks_->currentIndex(), day = dayIndex();
    if (week < 0 || week >= session_->draft().schedules.size() ||
        day < 0 || day >= session_->draft().schedules[week].daySchedules.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[week].id;
    if (!AppUi::confirm(this, tr("移除星期"), tr("确定移除%1及其全部课程？").arg(weekdays_->currentText()))) return;
    auto& schedules = session_->edit().schedules;
    if (session_->resetRevision() != revision || week < 0 || week >= schedules.size() ||
        schedules[week].id != weekId || day < 0 || day >= schedules[week].daySchedules.size()) {
        AppUi::error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    schedules[week].daySchedules.removeAt(day); session_->notifyChanged();
}
void SchedulesTab::editCourse(int index)
{
    using namespace AppUi;
    const int week = weeks_->currentIndex(), day = dayIndex();
    if (week < 0 || week >= session_->draft().schedules.size() || day < 0 ||
        day >= session_->draft().schedules[week].daySchedules.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[week].id;
    const auto& courses = session_->draft().schedules[week].daySchedules[day].classes;
    if (index < -1 || index >= courses.size()) return;
    Class value({}, QTime(8, 0), QTime(8, 45));
    if (index >= 0) value = courses[index];
    auto* dialog = new FormDialog(this, index < 0 ? tr("新增课程") : tr("编辑课程"));
    auto* subject = new ElaComboBox; subject->setEditable(false);
    for (const auto& item : session_->draft().subjects) subject->addItem(item.name);
    if (!value.subject.isEmpty() && subject->findText(value.subject) < 0)
        subject->addItem(value.subject);
    subject->setCurrentText(value.subject); dialog->field(tr("科目"), subject);
    auto* from = new TimePicker(value.startTime); auto* to = new TimePicker(value.endTime);
    dialog->field(tr("开始时间"), from); dialog->field(tr("结束时间"), to);
    dialog->submit = [this, revision, week, weekId, day, index, subject, from, to] {
        if (session_->resetRevision() != revision)
            return tr("档案已被外部更新，请关闭并重新打开此窗口");
        if (subject->currentText().trimmed().isEmpty()) return tr("请选择课程科目");
        const QTime start = from->time(), end = to->time();
        if (!start.isValid() || !end.isValid() || start >= end) return tr("开始时间必须早于结束时间");
        auto& schedules = session_->edit().schedules;
        if (week < 0 || week >= schedules.size() || schedules[week].id != weekId ||
            day < 0 || day >= schedules[week].daySchedules.size())
            return tr("课表已变化，请关闭并重新打开此窗口");
        auto& courses = schedules[week].daySchedules[day].classes;
        if (index >= courses.size())
            return tr("课程列表已变化，请关闭并重新打开此窗口");
        for (int i = 0; i < courses.size(); ++i)
            if (i != index && start < courses[i].endTime && courses[i].startTime < end) return tr("当天课程时间重叠");
        Class course(subject->currentText().trimmed(), start, end);
        if (index < 0) courses.append(course); else courses[index] = course;
        session_->notifyChanged(); return QString();
    };
    if (run(dialog) && week < session_->draft().schedules.size() &&
        day < session_->draft().schedules[week].daySchedules.size())
        select(table_, index < 0 ? session_->draft().schedules[week].daySchedules[day].classes.size() - 1 : index);
}
void SchedulesTab::removeCourse()
{
    const int week = weeks_->currentIndex(), day = dayIndex(), index = AppUi::selected(table_);
    if (week < 0 || week >= session_->draft().schedules.size() ||
        day < 0 || day >= session_->draft().schedules[week].daySchedules.size() ||
        index < 0 || index >= session_->draft().schedules[week].daySchedules[day].classes.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[week].id;
    if (!AppUi::confirm(this, tr("删除课程"), tr("确定删除所选课程？"))) return;
    auto& schedules = session_->edit().schedules;
    if (session_->resetRevision() != revision || week < 0 || week >= schedules.size() ||
        schedules[week].id != weekId || day < 0 || day >= schedules[week].daySchedules.size() ||
        index < 0 || index >= schedules[week].daySchedules[day].classes.size()) {
        AppUi::error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    schedules[week].daySchedules[day].classes.removeAt(index); session_->notifyChanged();
}
void SchedulesTab::applyLine()
{
    using namespace AppUi;
    const int week = weeks_->currentIndex(), day = dayIndex(), line = lines_->currentIndex();
    if (week < 0 || week >= session_->draft().schedules.size() ||
        line < 0 || line >= session_->draft().timeLines.size()) return;
    const quint64 revision = session_->resetRevision();
    const QString weekId = session_->draft().schedules[week].id;
    const int weekday = weekdays_->currentIndex() + 1;
    const int oldCount = (day < 0 || day >= session_->draft().schedules[week].daySchedules.size())
        ? 0 : session_->draft().schedules[week].daySchedules[day].classes.size();
    const int newCount = session_->draft().timeLines[line].timePoints.size();
    const auto message = tr("将“%1”应用到%2：\n课程 %3 → %4，保留 %5 个科目，新增 %6 节，删除 %7 节。").arg(lines_->currentText(), weekdays_->currentText())
        .arg(oldCount).arg(newCount).arg(qMin(oldCount, newCount)).arg(qMax(0, newCount - oldCount)).arg(qMax(0, oldCount - newCount));
    if (!confirm(this, tr("应用时间线"), message)) return;
    if (session_->resetRevision() != revision || week < 0 || week >= session_->draft().schedules.size() ||
        session_->draft().schedules[week].id != weekId ||
        line < 0 || line >= session_->draft().timeLines.size()) {
        error(this, tr("档案已被外部更新，请重试"));
        return;
    }
    QString failure;
    if (!session_->applyTimeLine(week, weekday, line, &failure)) error(this, failure);
}
void SchedulesTab::focusItem(int index, int weekday, int row)
{
    weeks_->setCurrentIndex(index); weekdays_->setCurrentIndex(qBound(0, weekday - 1, 6));
    AppUi::select(table_, row); table_->setFocus();
}
