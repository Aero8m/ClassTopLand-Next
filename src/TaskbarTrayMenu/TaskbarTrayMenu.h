#ifndef CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H
#define CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H

#include <ElaWidget.h>
#include <QJsonArray>

class QAbstractButton;
class ElaIconButton;
class QScrollArea;
class QGridLayout;
class QCloseEvent;
class QHideEvent;
class QParallelAnimationGroup;
class QPropertyAnimation;
class QResizeEvent;
class ElaText;

class TaskbarTrayMenu : public ElaWidget
{
    Q_OBJECT
public:
    // Handled by main after AppComposer has saved data and destroyed its windows.
    static constexpr int RestartExitCode = 1000;
    static constexpr int UpdateExitCode = 1001;
    static constexpr int UpdateOnQuitExitCode = 1002;
    static constexpr bool isUpdateExitCode(int code)
    {
        return code == UpdateExitCode || code == UpdateOnQuitExitCode;
    }
    void setUpdateOnQuit(bool ready);

    explicit TaskbarTrayMenu(QWidget* parent = nullptr);
    struct ScheduleChoice {
        QString id;
        QString name;
        QString detail;
    };
    void setPluginButtons(const QJsonArray& buttons);
    void setScheduleChoices(const QList<ScheduleChoice>& choices, const QString& selectedId);
    void setScheduleStatus(const QString& status, bool courseViewsEnabled);
    void showScheduleError(const QString& message);
    QSize sizeHint() const override;
    QSize panelSize(const QRect& available) const;

    void showMenu(const QRect& trayGeometry);
    void hideMenu();
    void setOnboardingActive(bool active);

Q_SIGNALS:
    void restartRequested();
    void quitRequested();
    // The user asked for one of the AppComposer-owned windows. The panel never creates
    // or owns them, so it stays a pure presentation layer.
    void pluginButtonRequested(const QString& plugin, const QString& id, quint64 generation, bool keepOpen);
    void settingsRequested();
    void agentRequested();
    void pluginsRequested();
    void profileEditorRequested();
    void weekScheduleRequested(const QString& id);
    void swapWindowRequested();
    void rescheduleWindowRequested();

protected:
    bool event(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void initUI();
    void scheduleDismissal();
    void updateAutomaticCard();
    void requestWeekSchedule(const QString& id);
    void startTransition(const QPoint& position, qreal opacity, int duration);
    ElaText* applicationIcon_ = nullptr;
    QWidget* footer_ = nullptr;
    QWidget* bodyContent_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QScrollArea* scheduleScroll_ = nullptr;
    QWidget* pluginGroup_ = nullptr;
    QGridLayout* pluginGrid_ = nullptr;
    QJsonArray pluginButtons_;
    QGridLayout* scheduleLayout_ = nullptr;
    QAbstractButton* automaticCard_ = nullptr;
    ElaText* scheduleEmpty_ = nullptr;
    ElaText* scheduleMore_ = nullptr;
    ElaText* scheduleError_ = nullptr;
    ElaIconButton* quitButton_ = nullptr;
    QList<QAbstractButton*> scheduleCards_;
    QString selectedScheduleId_;
    QString scheduleStatus_;
    bool courseViewsEnabled_ = true;
    QParallelAnimationGroup* visibilityAnimation_ = nullptr;
    QPropertyAnimation* positionAnimation_ = nullptr;
    QPropertyAnimation* opacityAnimation_ = nullptr;
    QPoint animationOffset_{0, 12};
    bool hiding_ = false;
    bool onboardingActive_ = false;
    quint64 presentationRevision_ = 0;
};


#endif //CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H
