#ifndef CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H
#define CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H

#include <ElaScrollPage.h>
#include <ElaWidgetToolsDef.h>
#include <QList>
#include <QString>
#include <functional>
#include <optional>

class CloudSyncService;
class ElaProgressBar;
class ElaPushButton;
class ElaSuggestBox;
class ElaText;
class QGridLayout;
class QResizeEvent;
class QShowEvent;
class ScheduledProfileCoordinator;
class UpdateService;
class QVBoxLayout;
class WindowInterceptionService;

namespace HomeSettingsDetail {
class IconBadge;
class QuickEntryCard;
}

class HomeSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    struct Dependencies {
        WindowInterceptionService* interception = nullptr;
        CloudSyncService* cloud = nullptr;
        UpdateService* update = nullptr;
        ScheduledProfileCoordinator* scheduledCoordinator = nullptr;
        bool hasScheduledProfiles = false;
        bool hasAgent = false;
    };

    explicit HomeSettingsTab(const Dependencies& deps, QWidget* parent = nullptr);
    void refresh();

signals:
    void navigateRequested(const QString& pageId);
    void profileEditorRequested();
    void onboardingRequested();

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct EntryItem {
        QString pageId;
        HomeSettingsDetail::QuickEntryCard* card = nullptr;
        std::function<QString()> statusText;
    };

    struct EntryGroup {
        QWidget* container = nullptr;
        QGridLayout* grid = nullptr;
        QList<EntryItem> items;
    };

    struct StepWidgets {
        HomeSettingsDetail::IconBadge* badge = nullptr;
        ElaText* status = nullptr;
        ElaPushButton* primaryAction = nullptr;
        ElaIconType::IconName defaultIcon = ElaIconType::Circle;
    };

    void buildOverview(QVBoxLayout* layout);
    void buildGuide(QVBoxLayout* layout);
    void buildEntries(QVBoxLayout* layout);
    void addEntry(EntryGroup& group, const QString& pageId, const QString& title,
                  ElaIconType::IconName icon, const QStringList& searchItems,
                  std::function<QString()> statusText);
    void bindSignals();
    void refreshOverview();
    void refreshGuide();
    void refreshEntries();
    void updateGuidePlacement(bool scheduleReady, bool expanded);
    void relayoutGrids(int availableWidth);
    void connectCardNavigation(HomeSettingsDetail::QuickEntryCard* card, const QString& pageId);

    Dependencies deps_;
    QVBoxLayout* pageLayout_ = nullptr;
    ElaText* overviewSummary_ = nullptr;
    ElaSuggestBox* searchBox_ = nullptr;

    QWidget* guideCard_ = nullptr;
    QWidget* guideExpandedBody_ = nullptr;
    QWidget* guideCompactBody_ = nullptr;
    ElaText* guideProgressLabel_ = nullptr;
    ElaProgressBar* guideProgressBar_ = nullptr;
    ElaText* guideCompactSummary_ = nullptr;
    StepWidgets subjectStep_;
    StepWidgets scheduleStep_;
    StepWidgets displayStep_;
    StepWidgets reminderStep_;
    ElaPushButton* importScheduleButton_ = nullptr;

    QList<EntryGroup> groups_;
    int currentColumns_ = 0;
    std::optional<bool> manualGuideExpanded_;
    bool guideAtTop_ = true;
    int guideTopIndex_ = 1;
};

#endif // CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H
