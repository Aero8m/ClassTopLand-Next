#pragma once
#include "../../Core/DataMigration/DataMigrationService.h"
#include <ElaScrollPage.h>

class ElaText;
class ElaPushButton;
class ElaProgressBar;
class DataMigrationSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit DataMigrationSettingsTab(QWidget* parent);
    bool busy() const { return busy_; }
signals:
    void profilesChanged();
    void openProfiles();
    void profileSwitchRequested(const QString& id);
    void restoreRequested(std::function<QString()> job);
private:
    template<class Work, class Done> void start(const QString& title, Work work, Done done);
    void importFiles(Migration::Format format);
    void exportFiles(Migration::Format format);
    void backup();
    void restore();
    void imported(const QStringList& ids);
    void previewRestore(const Migration::Backup& data, const QString& password);
    ElaText* status_ = nullptr;
    ElaProgressBar* progress_ = nullptr;
    ElaPushButton* cancel_ = nullptr;
    QList<ElaPushButton*> actions_;
    bool busy_ = false;
    bool canceled_ = false;
};
