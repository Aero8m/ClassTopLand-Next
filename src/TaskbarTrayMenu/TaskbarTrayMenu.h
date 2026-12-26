#ifndef CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H
#define CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H

#include "../Core/Model/TrayMenuConfig.h"
#include <ElaWidget.h>
#include <QJsonArray>
#include <QList>
#include <QPointer>
#include <functional>

class QAbstractButton;
class ElaIconButton;
class ElaLineEdit;
class ElaPushButton;
class QScrollArea;
class QGridLayout;
class QVBoxLayout;
class QCloseEvent;
class QHideEvent;
class QParallelAnimationGroup;
class QPropertyAnimation;
class QResizeEvent;
class QScreen;
class QVariantAnimation;
class ElaText;

namespace TrayMenuInternal {
class ReorderList;
}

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
    void setTrayMenuConfig(const TrayMenuConfig& config);
    void confirmLayoutSaved(const TrayMenuConfig& config);
    void showLayoutSaveError(const QString& message);
    void setPluginButtons(const QJsonArray& buttons);
    void setScheduleChoices(const QList<ScheduleChoice>& choices, const QString& selectedId);
    void setScheduleStatus(const QString& status, bool courseViewsEnabled);
    void showScheduleError(const QString& message);
    QSize sizeHint() const override;
    QSize panelSize(const QRect& available) const;

    void showMenu(const QRect& trayGeometry);
    void showLockedMenu(const QRect& trayGeometry);
    void setUnlockValidator(std::function<QString(const QString&)> validator);
    void clearLock();
    void hideMenu();
    void setOnboardingActive(bool active);
    bool isEditing() const { return editing_; }
    bool isHiding() const { return hiding_; }
    bool isLocked() const { return locked_; }
    bool wasRecentlyDismissedByDeactivate(int windowMs = 200) const;

Q_SIGNALS:
    void unlocked();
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
    void trayMenuConfigSaveRequested(const TrayMenuConfig& config);

protected:
    bool event(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void initUI();
    void buildEditorUI();
    void buildLockUI();
    void rebuildNormalView();
    void rebuildSections();
    void rebuildBuiltinShortcuts();
    void rebuildPluginShortcuts();
    void rebuildTabOrder();
    void enterEditMode();
    void exitEditMode(bool discardDraft);
    void handleUnlockSubmit();
    void resetLockInputs();
    void updateLockedPanelGeometry();
    QSize lockedPanelSize(const QRect& available) const;
    QPoint positionForAnchor(const QRect& trayGeometry, const QSize& size, const QRect& available, QPoint* offset) const;
    void refreshEditorUI();
    void refreshLayoutOptionStyles();
    void refreshEditorLists();
    void ensureDraftPluginEntries();
    void moveSection(int from, int to);
    void toggleSectionVisible(int index);
    void moveShortcut(int from, int to);
    void toggleShortcutVisible(int index);
    void movePluginButton(int fromRuntimeIndex, int toRuntimeIndex);
    void togglePluginButtonVisible(int runtimeIndex);
    void resetDraftToDefault();
    void handleEscape();
    void scheduleDismissal();
    void updateAutomaticCard();
    void requestWeekSchedule(const QString& id);
    void startTransition(const QPoint& position, qreal opacity, int duration);

    TrayMenuConfig trayConfig_;
    TrayMenuConfig draftConfig_;
    bool editing_ = false;

    ElaText* applicationIcon_ = nullptr;
    ElaText* lockApplicationIcon_ = nullptr;
    QWidget* footer_ = nullptr;
    QWidget* normalFooter_ = nullptr;
    QWidget* editFooter_ = nullptr;
    QWidget* lockFooter_ = nullptr;
    QWidget* lockWidget_ = nullptr;
    ElaLineEdit* lockPasswordEdit_ = nullptr;
    ElaText* lockError_ = nullptr;
    ElaPushButton* lockCancelButton_ = nullptr;
    ElaPushButton* lockUnlockButton_ = nullptr;
    std::function<QString(const QString&)> unlockValidator_;
    QRect lastTrayGeometry_;
    bool locked_ = false;
    QWidget* bodyContent_ = nullptr;
    QScrollArea* bodyScroll_ = nullptr;
    QVBoxLayout* sectionsLayout_ = nullptr;

    QWidget* shortcutsGroup_ = nullptr;
    QVBoxLayout* shortcutsLayout_ = nullptr;
    QGridLayout* shortcutsGrid_ = nullptr;

    QWidget* pluginGroup_ = nullptr;
    QVBoxLayout* pluginLayout_ = nullptr;
    QGridLayout* pluginGrid_ = nullptr;
    QJsonArray pluginButtons_;

    QWidget* scheduleGroup_ = nullptr;
    QVBoxLayout* scheduleGroupLayout_ = nullptr;
    QScrollArea* scheduleScroll_ = nullptr;
    QGridLayout* scheduleLayout_ = nullptr;
    QAbstractButton* automaticCard_ = nullptr;
    ElaText* scheduleEmpty_ = nullptr;
    ElaText* scheduleMore_ = nullptr;
    ElaText* scheduleError_ = nullptr;
    QList<QAbstractButton*> scheduleCards_;

    ElaIconButton* editLayoutButton_ = nullptr;
    ElaIconButton* restartButton_ = nullptr;
    ElaIconButton* quitButton_ = nullptr;

    QScrollArea* editorScroll_ = nullptr;
    QWidget* editorContent_ = nullptr;
    QList<ElaPushButton*> columnButtons_;
    QList<ElaPushButton*> densityButtons_;
    TrayMenuInternal::ReorderList* sectionEditorList_ = nullptr;
    TrayMenuInternal::ReorderList* shortcutEditorList_ = nullptr;
    TrayMenuInternal::ReorderList* pluginEditorList_ = nullptr;
    QWidget* pluginEditorCard_ = nullptr;
    ElaText* shortcutsHiddenHint_ = nullptr;
    ElaText* pluginsHiddenHint_ = nullptr;
    ElaText* editorNotice_ = nullptr;
    ElaText* editorError_ = nullptr;
    ElaPushButton* resetLayoutButton_ = nullptr;
    ElaPushButton* cancelLayoutButton_ = nullptr;
    ElaPushButton* saveLayoutButton_ = nullptr;

    QString selectedScheduleId_;
    QString scheduleStatus_;
    bool courseViewsEnabled_ = true;
    QParallelAnimationGroup* visibilityAnimation_ = nullptr;
    QPropertyAnimation* positionAnimation_ = nullptr;
    QPropertyAnimation* opacityAnimation_ = nullptr;
    QVariantAnimation* layerSlideAnimation_ = nullptr;
    Qt::Edges trayEdges_ = Qt::BottomEdge | Qt::RightEdge;
    QPointer<QScreen> trayScreen_;
    qint64 lastDeactivateHideMs_ = 0;
    QPoint animationOffset_{0, 12};
    bool hiding_ = false;
    bool onboardingActive_ = false;
    quint64 presentationRevision_ = 0;
};


#endif //CLASSTOPLAND_NEXT_TASKBARTRAYMENU_H
