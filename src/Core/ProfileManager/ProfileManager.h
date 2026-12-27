#ifndef CLASSTOPLAND_NEXT_PROFILEMANAGER_H
#define CLASSTOPLAND_NEXT_PROFILEMANAGER_H

#include "../Model/Profile.h"
#include <QDateTime>
#include <QObject>
#include <optional>

class ProfileManager final : public QObject
{
    Q_OBJECT
public:
    static ProfileManager& instance();

    ProfileManager(const ProfileManager&) = delete;
    ProfileManager& operator=(const ProfileManager&) = delete;

    Profile& profile() noexcept { return temporary_ ? temporary_->profile : profile_; }
    const Profile& profile() const noexcept { return temporary_ ? temporary_->profile : profile_; }
    const Profile& baselineProfile() const noexcept { return profile_; }
    const QString& filePath() const noexcept { return filePath_; }
    quint64 revision() const { return revision_; }
    quint64 baselineRevision() const { return baselineRevision_; }

    enum class TemporarySource {
        Cloud,
        Local
    };
    struct TemporaryProfile {
        TemporarySource source = TemporarySource::Cloud;
        QString id;
        QString title;
        QString rulesMode;
        QString sha256;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        Profile profile;
    };
    bool isTemporaryActive() const noexcept { return temporary_.has_value(); }
    bool isCloudTemporaryActive() const noexcept
    {
        return temporary_.has_value() && temporary_->source == TemporarySource::Cloud;
    }
    std::optional<TemporaryProfile> temporaryProfile() const { return temporary_; }
    void setTemporaryProfile(TemporaryProfile entry);
    void clearTemporaryProfile();

    // A missing file means a new, empty profile. A malformed file is an error.
    // The supplied path is retained only when loading succeeds.
    bool load(const QString& filePath, QString* error = nullptr);
    bool save(QString* error = nullptr) const;
    // Write the candidate atomically before publishing it to readers.
    bool commit(const Profile& candidate, QString* error = nullptr, QList<QDate>* canceledDates = nullptr);
    // Atomically write a managed profile without selecting it. When the id is the
    // loaded profile this behaves like commit() and publishes the change; other
    // ids are written in place so a background source can update its own profile.
    bool commitManagedProfile(const QString& id, const Profile& candidate,
                              QString* error = nullptr, QList<QDate>* canceledDates = nullptr);
    // Persist first; a failed write never changes the published selection.
    bool selectWeekSchedule(const QString& id, QString* error = nullptr);
    bool setDateReschedule(const QDate& date, const QString& weekId, int weekday, QString* error = nullptr);
    bool swapDateClasses(const QDate& date, const QString& weekId, int first, int second,
                         QString* error = nullptr);
    bool swapDateClasses(const QDate& firstDate, const QString& firstWeekId, int first,
                         const QDate& secondDate, const QString& secondWeekId, int second,
                         QString* error = nullptr);
    bool substituteDateClass(const QDate& date, const QString& weekId, int classIndex,
                             const QString& subject, QString* error = nullptr);
    bool restoreDate(const QDate& date, QString* error = nullptr);
    // Remove overrides before the supplied date. No write when unchanged.
    bool cleanPastDateOverrides(const QDate& today, QString* error = nullptr,
                                QList<QDate>* canceledDates = nullptr);

    struct Entry {
        QString id; // File stem, independent of the editable display name.
        QString name;
        QString filePath;
        QString error;
        bool current = false;
        bool isValid() const { return error.isEmpty(); }
    };
    QString profilesDirectory() const;
    QList<Entry> listProfiles(QString* error = nullptr) const;
    // These operations never replace the running profile. Missing files are errors.
    bool readProfile(const QString& id, Profile& result, QString* error = nullptr) const;
    bool createProfile(const QString& name, bool copyCurrent, QString& createdId,
                       QString* error = nullptr) const;
    bool createProfile(const Profile& candidate, QString& createdId,
                       QString* error = nullptr) const;
    bool isManagedExportPath(const QString& path) const;
    bool removeProfile(const QString& id, QString* error = nullptr) const;

signals:
    void committed(quint64 revision);
    void baselineCommitted(quint64 revision);
private:
    ProfileManager() = default;
    bool writeProfile(const Profile& candidate, QString* error) const;
    bool prepareCommit(const Profile& candidate, Profile& committed, QList<QDate>* canceledDates,
                       QString* error) const;
    QString managedPath(const QString& id, QString* error) const;

    Profile profile_{};
    std::optional<TemporaryProfile> temporary_;
    QString filePath_;
    quint64 revision_ = 0;
    quint64 baselineRevision_ = 0;
};

#endif // CLASSTOPLAND_NEXT_PROFILEMANAGER_H
