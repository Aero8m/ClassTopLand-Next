#include "OnboardingController.h"
#include "OnboardingOverlay.h"
#include "../ProfileEditWindow/ProfileEditWindow.h"
#include "../SettingsWindow/SettingsWindow.h"
#include "../TaskbarTrayMenu/TaskbarTrayMenu.h"

#include <QApplication>
#include <QScrollArea>
#include <QScrollBar>
#include <QScreen>
#include <iterator>
#include <utility>

namespace {
// The overlay animates the spotlight. Keep Ela's page switch synchronous so
// the highlighted control and its final geometry are available together.
template<class Window>
void showPage(Window* editor, const QString& page)
{
    if (page.isEmpty() || editor->currentPage() == page) return;
    const auto mode = editor->getStackSwitchMode();
    editor->setStackSwitchMode(ElaWindowType::StackSwitchMode::None);
    editor->restorePage(page);
    editor->setStackSwitchMode(mode);
}
}

OnboardingController::OnboardingController(std::function<TaskbarTrayMenu*()> showTray,
                                           std::function<ProfileEditWindow*()> showEditor,
                                           std::function<SettingsWindow*()> showSettings)
    : showTray_(std::move(showTray)), showEditor_(std::move(showEditor)), showSettings_(std::move(showSettings)),
      overlay_(std::make_unique<OnboardingOverlay>())
{
    connect(overlay_.get(), &OnboardingOverlay::next, this, [this] {
        if (step_ == Finish) end(true);
        else if (detail_ + 1 < detailCount_) go(step_, detail_ + 1);
        else go(Step(step_ + 1));
    });
    connect(overlay_.get(), &OnboardingOverlay::back, this, [this] {
        if (step_ == Subjects) go(Tray);
        else if (detail_ > 0) go(step_, detail_ - 1);
        else if (step_ != Welcome) go(Step(step_ - 1), -1);
    });
    connect(overlay_.get(), &OnboardingOverlay::skipPage, this, [this] {
        if (step_ >= Profiles && step_ <= Cloud) go(Step(step_ + 1));
    });
    connect(overlay_.get(), &OnboardingOverlay::skip, this, [this] { end(false); });
    connect(overlay_.get(), &OnboardingOverlay::faded, this, &OnboardingController::cancel);
    advance_.setSingleShot(true);
    connect(&advance_, &QTimer::timeout, this, [this] { go(Subjects); });
    // Track tray motion, lazy page layout and moving/resizing the course bar.
    track_.setInterval(60);
    connect(&track_, &QTimer::timeout, this, [this] {
        if (QApplication::activeModalWidget()) cancel();
        else overlay_->reposition(target_, home_);
    });
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive || !overlay_->isVisible()) return;
        // Switching between our own tool windows can briefly deactivate the app.
        QTimer::singleShot(150, this, [this] {
            if (qApp->applicationState() != Qt::ApplicationActive) cancel();
        });
    });
}

OnboardingController::~OnboardingController() = default;

void OnboardingController::start(QWidget* bar, ProfileEditWindow* editor)
{
    if (overlay_->isVisible()) {
        overlay_->raise();
        overlay_->activateWindow();
        return;
    }
    bar_ = bar;
    previousWindow_ = QApplication::activeWindow();
    home_ = previousWindow_ ? previousWindow_->screen() : bar ? bar->screen() : qApp->primaryScreen();
    editorWasVisible_ = editor && editor->isVisible();
    previousState_ = editor ? editor->windowState() : Qt::WindowNoState;
    previousPage_ = editor ? editor->currentPage() : QString();
    ending_ = editAfter_ = false;
    go(Welcome);
    track_.start();
}

void OnboardingController::go(Step step, int detail)
{
    if (ending_) return;
    advance_.stop();
    if (step_ != step) restoreScroll();
    step_ = step;
    detail_ = 0;
    detailCount_ = 1;
    target_ = nullptr;
    if (step != Tray && step != EditorButton) releaseTray();
    if (step < Subjects || step > Save) restoreEditor();
    if (step < Profiles || step > Cloud) restoreSettings();

    switch (step) {
    case Welcome:
        overlay_->present(1, tr("欢迎使用 ClassTopLand Next"),
                          tr("让每一节课，都一目了然。\n花一点时间，了解如何使用你的桌面课表。"), nullptr, home_);
        break;
    case CourseBar:
        target_ = bar_;
        overlay_->present(2, tr("你的课程，抬头可见"),
                          bar_ && bar_->isVisible()
                              ? tr("课程条会根据课表自动更新，显示当前课程、下一节课及剩余时间。")
                              : tr("在「设置 → 课程条」开启显示，就能查看当前课程、下一节课及剩余时间。"),
                          target_, home_);
        break;
    case Tray:
    case EditorButton:
        if (!tray_) {
            tray_ = showTray_();
            if (tray_) tray_->setOnboardingActive(true);
        }
        target_ = tray_.data();
        if (step == Tray) {
            overlay_->present(3, tr("常用功能，都在这里"),
                              tr("点击系统托盘中的应用图标，即可打开快捷面板。你可以在这里编辑档案、临时换课或调整应用设置。"),
                              target_, home_);
        } else {
            if (tray_) target_ = tray_->findChild<QWidget*>(QStringLiteral("courseEditorButton"));
            overlay_->present(4, tr("创建属于你的课表"), tr("从快捷面板打开「档案编辑」。"), target_, home_);
            advance_.start(1100);
        }
        break;
    case Subjects:
    case Schedules:
    case Save: {
        if (!editor_) {
            editor_ = showEditor_();
            if (editor_ && previousPage_.isEmpty()) previousPage_ = editor_->currentPage();
        }
        if (editor_) {
            showPage(editor_.data(), step == Subjects ? QStringLiteral("subjects") : QStringLiteral("schedules"));
            const auto name = step == Subjects ? QStringLiteral("addSubject")
                            : step == Schedules ? QStringLiteral("addWeekSchedule") : QStringLiteral("saveProfile");
            target_ = editor_->findChild<QWidget*>(name);
        }
        if (step == Subjects)
            overlay_->present(4, tr("先添加科目"), tr("在「科目管理」中点击「新增科目」，填写科目名称，还可以添加简称和任课教师。"), target_, home_);
        else if (step == Schedules)
            overlay_->present(5, tr("排好每一天的课"), tr("在「课表管理」中新建周课表，添加适用的星期，再填写每天的课程与上课时间。"), target_, home_);
        else
            overlay_->present(6, tr("保存后，课程条自动刷新"), tr("点击「保存」或按 Ctrl+S 应用更改。引导期间不会修改或保存你的课表。"), target_, home_);
        break;
    }
    case Profiles:
    case Appearance:
    case BarSettings:
    case Reminders:
    case AutomationPage:
    case Countdown:
    case Cloud:
        showSettingsDetail(detail);
        break;
    case Finish:
        overlay_->present(OnboardingOverlay::StepCount, tr("准备就绪！"),
                          tr("现在，开始创建你的第一张课表吧。\n你也可以随时在「设置 → 新手引导」中重新体验。"), nullptr, home_);
        break;
    }
}

void OnboardingController::showSettingsDetail(int detail)
{
    struct Tip { QString control, title, body; };
    struct Group { QString page, title; QList<Tip> tips; };
    static const Group groups[] = {
        {QStringLiteral("profiles"), tr("档案管理"), {
            {QStringLiteral("addProfile"), tr("给新学期建一份档案"),
             tr("从托盘打开「设置 → 档案管理」，点击「添加档案」。可以从空白开始，也可以复制当前已保存的课表，再修改新学期的安排。")},
            {QStringLiteral("switchProfile"), tr("切换正在显示的课表"),
             tr("新建档案不会自动切换。先在列表选中目标档案，再点「切换并重启」。重启后，点「编辑当前档案」就能修改这份课表。")},
            {QStringLiteral("importProfile"), tr("把已有课表导进来"),
             tr("点击「导入档案」选择文件。支持旧版 ClassTopLand、ClassIsland、Class Widgets 和 CSES 等格式。导入结果会保存在新档案中。")},
            {QStringLiteral("exportProfile"), tr("把课表分享给其他班级"),
             tr("先在档案编辑里保存最新改动，再回来选中档案并点击「导出档案」。要在另一台电脑继续使用，可选 ClassTopLand Next 档案；与其他课表软件交换时可选旧版 ClassTopLand、ClassIsland、Class Widgets 1/2 或 CSES。")}
        }},
        {QStringLiteral("appearance"), tr("外观"), {
            {QStringLiteral("themeColorButton"), tr("选一个醒目的主题色"),
             tr("点击色块挑选颜色，按钮和选中标记会使用这个颜色。想与 Windows 保持一致，点「使用系统主题色」即可应用当前系统强调色。")},
            {QStringLiteral("themeModeCombo"), tr("让界面适应教室光线"),
             tr("在「深浅模式」选择浅色或深色。选择「跟随系统」后，应用会随系统的明暗模式切换。")},
            {QStringLiteral("windowEffectCombo"), tr("调整窗口背景"),
             tr("喜欢简洁背景可以选 Normal。ElaMica 会用桌面壁纸生成模糊背景。其他效果取决于系统支持情况，灰色选项表示当前不可用。")}
        }},
        {QStringLiteral("courseBar"), tr("课程条"), {
            {QStringLiteral("courseBarEnableSwitch"), tr("显示或隐藏课程条"),
             tr("打开开关，让课程条显示在桌面上。关闭后课程安排仍然保留，但课程条上的文字提醒也会暂停显示。")},
            {QStringLiteral("courseBarUiAccessSwitch"), tr("课程条被其他窗口挡住时"),
             tr("可以尝试「增强置顶」。开启需要管理员授权，切换这项设置会重启应用。平时能正常看到课程条，就保持原来的设置。")},
            {QStringLiteral("courseBarHeightSpin"), tr("调到后排也能看清的大小"),
             tr("先增大「课程条高度」，再用下方的「控件间距」调整信息之间的距离。间距会随高度缩放，设为 0 可以让组件紧挨在一起。")},
            {QStringLiteral("courseBarPreview"), tr("拖动预览，调整信息顺序"),
             tr("在「外观与布局」预览中直接拖动组件，比如把课程移到日期前面。点击预览里的组件可以定位到它的设置。这里只展示已启用的组件。")},
            {QStringLiteral("courseBarComponentType"), tr("添加或暂时隐藏组件"),
             tr("选择「文本提示」并点「添加」，就可以写一句班级通知。也可以添加日期、课程查看或倒计时。暂时不用时，关闭对应组件的开关即可。")}
        }},
        {QStringLiteral("reminders"), tr("提醒"), {
            {QStringLiteral("reminderEnable"), tr("先打开提醒总开关"),
             tr("提醒通过课程条展示。课程条收起时会自动展开，关闭时则不会显示。设置好以后，可以放心关闭设置窗口。")},
            {QStringLiteral("reminderText0"), tr("让上课提示带上科目"),
             tr("打开「上课提醒」，输入「第{节次}节，准备上{科目}课」。系统会替换花括号里的内容，点击「测试提醒」可以先看效果。")},
            {QStringLiteral("reminderText1"), tr("单独设置下课提示"),
             tr("下课提醒有自己的开关和文案。可以写「下课了，记得远眺放松」，结束编辑后自动保存。想换回原来的内容，点「恢复默认文本」。")},
            {QStringLiteral("reminderAdvanceMinutes"), tr("提前几分钟准备下一节课"),
             tr("开启「课前提醒」，把提前时间设为 5 分钟。比如下一节课 10:00 开始，课程条就会在 9:55 提示大家准备。")}
        }},
        {QStringLiteral("automation"), tr("自动化"), {
            {QStringLiteral("addAutomationRule"), tr("只在体育课前提醒带水"),
             tr("点击「新增规则」，选择「指定科目」和体育，设为「相对上课」提前 5 分钟，在「发送提醒」填写带水提示。规则随当前档案保存。")}
        }},
        {QStringLiteral("countdown"), tr("桌面倒计时"), {
            {QStringLiteral("desktopCountdownEnable"), tr("在桌面上单独显示倒计时"),
             tr("打开后，桌面会出现一个独立的倒计时。把中文事件名称改成「期末考试」，还可以在下一行填写英文名称。它和课程条里的倒计时分开设置。")},
            {QStringLiteral("desktopCountdownDate"), tr("把终点设为考试开场时间"),
             tr("先选择考试日期，再在「目标时间」填入开考时间，例如上午 9:00。下方的「显示精度」可以选择秒或毫秒。")},
            {QStringLiteral("desktopCountdownScreen"), tr("把倒计时放在教室大屏上"),
             tr("连接投影仪或第二块屏幕后，在「显示屏」中选择学生能看到的屏幕。指定屏幕断开时，倒计时会暂时回到主屏。")},
            {QStringLiteral("desktopCountdownPlacement"), tr("避开任务栏和桌面图标"),
             tr("默认在右下角显示。选择「自定义可见边距」后，增大右侧边距可以向左移，增大底部边距可以向上移。用「整体缩放」调整大小。")}
        }},
        {QStringLiteral("cloud"), tr("集控"), {
            {QStringLiteral("cloudOriginBox"), tr("学校统一管理时再设置"),
             tr("个人使用可以直接跳过本页。学校使用集控时，请向管理员确认服务器地址。如果需要修改，输入地址后点击旁边的「保存」。")},
            {QStringLiteral("cloudPairBox"), tr("用配对码连接学校"),
             tr("输入管理员生成的 12 位配对码，再点击「配对」。配对码有效期为 10 分钟。首次配对后需要重启一次，才能切换到云端档案。")},
            {QStringLiteral("cloudSyncNow"), tr("检查课表有没有更新"),
             tr("在「同步状态」查看设备和档案信息。配对后可点「立即同步」，也可在上方开启自动同步。学校下发的显示设置会替换本机课程条布局。")},
            {QStringLiteral("cloudPluginInstall"), tr("决定是否允许静默安装"),
             tr("打开此项后，当前配对服务的管理员可以在这台设备上安装市场插件。只在信任该服务并需要统一部署时开启。离开学校管理时可在下方解除绑定。")}
        }}
    };
    static_assert(std::size(groups) == Cloud - Profiles + 1);
    const auto& group = groups[step_ - Profiles];
    detailCount_ = int(group.tips.size());
    // Back from the next page returns to the preceding page's final control.
    detail_ = detail < 0 ? detailCount_ - 1 : detail;
    const auto& tip = group.tips.at(detail_);

    if (!settings_) {
        settings_ = showSettings_();
        if (settings_) {
            settingsWasVisible_ = settings_->isVisible();
            settingsState_ = settings_->windowState();
            settingsPage_ = settings_->currentPage();
            if (settings_->isMinimized()) settings_->showNormal();
            settings_->show();
            settings_->raise();
        }
    }
    if (settings_) {
        showPage(settings_.data(), group.page);
        if (settings_->currentPage() == group.page)
            target_ = settings_->findChild<QWidget*>(tip.control);
        for (auto* parent = target_.data(); parent; parent = parent->parentWidget()) {
            if (auto* area = qobject_cast<QScrollArea*>(parent)) {
                if (pageScroll_ != area->verticalScrollBar()) {
                    restoreScroll();
                    pageScroll_ = area->verticalScrollBar();
                    scrollPosition_ = pageScroll_->value();
                }
                area->ensureWidgetVisible(target_, 12, 64);
                break;
            }
        }
    }
    const auto section = tr("%1  %2/%3").arg(group.title).arg(detail_ + 1).arg(detailCount_);
    overlay_->present(7 + step_ - Profiles, tip.title, tip.body, target_, home_, section);
}

void OnboardingController::restoreScroll()
{
    if (!pageScroll_) return;
    pageScroll_->setValue(scrollPosition_);
    pageScroll_ = nullptr;
}

void OnboardingController::restoreSettings()
{
    if (!settings_) return;
    restoreScroll();
    if (!settingsWasVisible_) settings_->hide();
    showPage(settings_.data(), settingsPage_);
    settings_->setWindowState(settingsState_);
    settings_ = nullptr;
}

void OnboardingController::restoreEditor()
{
    if (!editor_) return;
    if (!editorWasVisible_) editor_->hide();
    showPage(editor_.data(), previousPage_);
    editor_->setWindowState(previousState_);
    editor_ = nullptr;
}

void OnboardingController::releaseTray()
{
    if (!tray_) return;
    tray_->setOnboardingActive(false);
    tray_->hideMenu();
    tray_ = nullptr;
}

void OnboardingController::end(bool edit)
{
    if (ending_) return;
    ending_ = true;
    editAfter_ = edit;
    advance_.stop();
    track_.stop();
    overlay_->fadeOut();
}

void OnboardingController::cancel()
{
    if (!overlay_->isVisible()) return;
    advance_.stop();
    track_.stop();
    overlay_->dismiss();
    releaseTray();
    restoreEditor();
    restoreSettings();
    if (!editAfter_ && previousWindow_ && previousWindow_->isVisible() &&
        qApp->applicationState() == Qt::ApplicationActive && !QApplication::activeModalWidget()) {
        previousWindow_->raise();
        previousWindow_->activateWindow();
    }
    emit finished(editAfter_);
}
