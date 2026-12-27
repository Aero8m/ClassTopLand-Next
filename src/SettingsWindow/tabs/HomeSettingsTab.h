#ifndef CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H
#define CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H

#include <ElaScrollPage.h>
#include <ElaWidgetToolsDef.h>
#include <QList>
#include <QString>
#include <QStringList>
#include <functional>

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
class HomeListRow;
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
    void setRecentPages(const QStringList& pageIds);
    void refresh();

signals:
    void navigateRequested(const QString& pageId);
    void profileEditorRequested();
    void onboardingRequested();

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    struct PageCatalogEntry {
        QString pageId;
        QString title;
        ElaIconType::IconName icon = ElaIconType::House;
        QStringList searchItems;
        std::function<QString()> statusText;
    };

    struct RecommendedSlot {
        QString pageId;
        HomeSettingsDetail::HomeListRow* row = nullptr;
    };

    void buildCatalog();
    void buildOverview(QVBoxLayout* layout);
    void buildRecommendedCard();
    void buildStartCard();
    void bindSignals();
    void refreshOverview();
    void refreshRecommended();
    void refreshStartCard();
    void relayoutCards(int availableWidth, bool force = false);
    const PageCatalogEntry* findEntry(const QString& pageId) const;
    QStringList resolveRecommendedPageIds() const;

    Dependencies deps_;
    QStringList recentPages_;
    QList<PageCatalogEntry> catalog_;

    ElaText* overviewSummary_ = nullptr;
    ElaSuggestBox* searchBox_ = nullptr;
    QGridLayout* cardsGrid_ = nullptr;
    QWidget* recommendedCard_ = nullptr;
    QWidget* startCard_ = nullptr;

    QList<RecommendedSlot> recommendedSlots_;

    ElaText* startSubtitle_ = nullptr;
    ElaProgressBar* startProgress_ = nullptr;
    HomeSettingsDetail::HomeListRow* editProfileRow_ = nullptr;
    ElaPushButton* editProfileButton_ = nullptr;
    HomeSettingsDetail::HomeListRow* importScheduleRow_ = nullptr;
    HomeSettingsDetail::HomeListRow* reminderRow_ = nullptr;
    HomeSettingsDetail::HomeListRow* onboardingRow_ = nullptr;

    bool twoColumn_ = false;
    bool startFirst_ = false;
    bool layoutInitialized_ = false;
};

#endif // CLASSTOPLAND_NEXT_HOMESETTINGSTAB_H
