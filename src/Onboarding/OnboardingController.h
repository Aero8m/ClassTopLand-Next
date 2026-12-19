#pragma once

#include <QPointer>
#include <QTimer>
#include <functional>
#include <memory>

class OnboardingOverlay;
class ProfileEditWindow;
class SettingsWindow;
class TaskbarTrayMenu;
class QWidget;
class QScreen;
class QScrollBar;

class OnboardingController final : public QObject
{
    Q_OBJECT
public:
    OnboardingController(std::function<TaskbarTrayMenu*()> showTray,
                         std::function<ProfileEditWindow*()> showEditor,
                         std::function<SettingsWindow*()> showSettings);
    ~OnboardingController() override;
    void start(QWidget* bar, ProfileEditWindow* editor);
    void cancel();

signals:
    void finished(bool edit);

private:
    enum Step { Welcome, CourseBar, Tray, EditorButton, Subjects, Schedules, Save,
                Profiles, Appearance, BarSettings, Reminders, AutomationPage, Countdown, Cloud, Finish };
    void go(Step step, int detail = 0);
    void showSettingsDetail(int detail);
    void restoreScroll();
    void end(bool edit);
    void restoreEditor();
    void restoreSettings();
    void releaseTray();
    std::function<TaskbarTrayMenu*()> showTray_;
    std::function<ProfileEditWindow*()> showEditor_;
    std::function<SettingsWindow*()> showSettings_;
    std::unique_ptr<OnboardingOverlay> overlay_;
    QPointer<QWidget> bar_, target_, previousWindow_;
    QPointer<QScreen> home_;
    QPointer<TaskbarTrayMenu> tray_;
    QPointer<ProfileEditWindow> editor_;
    QPointer<SettingsWindow> settings_;
    QPointer<QScrollBar> pageScroll_;
    int scrollPosition_ = 0;
    QString settingsPage_;
    Qt::WindowStates settingsState_;
    bool settingsWasVisible_ = false;
    QString previousPage_;
    Qt::WindowStates previousState_;
    bool editorWasVisible_ = false;
    bool ending_ = false;
    bool editAfter_ = false;
    Step step_ = Welcome;
    int detail_ = 0;
    int detailCount_ = 1;
    QTimer advance_;
    QTimer track_;
};
