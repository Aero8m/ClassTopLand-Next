#pragma once

#include <ElaScrollPage.h>
#include <QList>
#include <QPointer>
#include <QString>

#include "../../Core/ScheduledProfiles/LocalScheduledProfiles.h"

class CloudScheduledProfiles;
class ElaComboBox;
class ElaPushButton;
class ElaTableView;
class ElaText;
class QShowEvent;
class QStandardItemModel;
class QWidget;
class ScheduledProfileCoordinator;

class ScheduledProfilesSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    ScheduledProfilesSettingsTab(LocalScheduledProfiles* local,
                                 CloudScheduledProfiles* cloud,
                                 ScheduledProfileCoordinator* coordinator,
                                 QWidget* parent = nullptr);

    void scheduleRefresh();
    void refresh(const QString& selectedId = {});
    void openCreateForProfile(const QString& profileId);

protected:
    void showEvent(QShowEvent* event) override;

private:
    int selectedLocalIndex() const;
    void updateActions();
    void createEntry(const QString& preselectedProfileId = {});
    void editSelected();
    void duplicateSelected();
    void refreshSelectedSnapshot();
    void cancelSelected();
    void endSelectedNow();
    void deleteSelected();
    void resetCorrupt();
    void showDetails();
    bool matchesFilter(const LocalScheduledProfiles::Entry& entry, const QDateTime& nowUtc) const;
    QString statusText(const LocalScheduledProfiles::Entry& entry, const QDateTime& nowUtc) const;

    QPointer<LocalScheduledProfiles> local_;
    QPointer<CloudScheduledProfiles> cloud_;
    QPointer<ScheduledProfileCoordinator> coordinator_;

    QList<LocalScheduledProfiles::Entry> filteredEntries_;
    bool refreshPending_ = false;

    QWidget* corruptCard_ = nullptr;
    ElaText* corruptMessage_ = nullptr;
    ElaPushButton* resetCorruptButton_ = nullptr;

    ElaText* activeStatus_ = nullptr;
    ElaText* activeDetail_ = nullptr;
    ElaPushButton* endActiveButton_ = nullptr;

    ElaPushButton* createButton_ = nullptr;
    ElaPushButton* editButton_ = nullptr;
    ElaPushButton* refreshSnapButton_ = nullptr;
    ElaPushButton* cancelButton_ = nullptr;
    ElaPushButton* duplicateButton_ = nullptr;
    ElaPushButton* deleteButton_ = nullptr;
    ElaComboBox* filterCombo_ = nullptr;

    ElaTableView* localTable_ = nullptr;
    QStandardItemModel* localModel_ = nullptr;
    ElaText* listStatus_ = nullptr;

    QWidget* cloudSectionWidget_ = nullptr;
    ElaTableView* cloudTable_ = nullptr;
    QStandardItemModel* cloudModel_ = nullptr;
};
