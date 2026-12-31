#pragma once

#include "ScheduledProfileTypes.h"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

class LocalScheduledProfiles final : public QObject
{
    Q_OBJECT
public:
    struct Entry {
        QString id;
        QString sourceProfileId;
        QString sourceProfileName;
        QString title;
        QString note;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        QString timezone;
        ScheduledProfiles::RulesMode rulesMode = ScheduledProfiles::RulesMode::Clear;
        int formatVersion = 1;
        QString sha256;
        bool snapshotAvailable = false;
        ScheduledProfiles::EntryStatus status = ScheduledProfiles::EntryStatus::Active;
        QString reason;
        QDateTime createdAtUtc;
        QDateTime updatedAtUtc;
        QDateTime activatedAtUtc;
        QDateTime revertedAtUtc;
        QDateTime canceledAtUtc;
    };

    struct CreateRequest {
        QString sourceProfileId;
        QString sourceProfileName;
        Profile sourceProfile;
        QString title;
        QString note;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        QString timezone;
        ScheduledProfiles::RulesMode rulesMode = ScheduledProfiles::RulesMode::Clear;
        bool riskConfirmed = false;
    };

    struct UpdateRequest {
        QString sourceProfileId;
        QString sourceProfileName;
        Profile sourceProfile;
        bool refreshSnapshot = false;
        QString title;
        QString note;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        QString timezone;
        ScheduledProfiles::RulesMode rulesMode = ScheduledProfiles::RulesMode::Clear;
        bool riskConfirmed = false;
    };

    explicit LocalScheduledProfiles(const QString& dataDirectory, QObject* parent = nullptr);

    // Loads manifest strictly: missing file yields an empty list (returns true);
    // corrupt file is preserved on disk and blocks further writes until explicit reset.
    bool load(QString* error = nullptr);
    bool isCorrupt() const noexcept { return corruptManifest_; }
    QString loadError() const { return loadError_; }
    QString manifestPath() const;
    QString snapshotDir() const;
    QString snapshotPath(const QString& id) const;

    // Explicit user action only: backs up the corrupt manifest and resets to an empty manifest.
    bool resetCorruptManifest(QString* backupPath = nullptr, QString* error = nullptr);

    QList<Entry> entries() const { return entries_; }
    std::optional<Entry> findEntry(const QString& id) const;

    QList<ScheduledProfiles::WindowOverlap> findLocalOverlaps(
        const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
        const QString& excludeId = {}, const QDateTime& nowUtc = {}) const;

    bool createEntry(const CreateRequest& req,
                     const QList<ScheduledProfiles::ExternalWindow>& externalWindows,
                     QString& createdId, QString* error = nullptr,
                     const QDateTime& nowUtc = {});
    bool updateEntry(const QString& id, const UpdateRequest& req,
                     const QList<ScheduledProfiles::ExternalWindow>& externalWindows,
                     QString* error = nullptr, const QDateTime& nowUtc = {});
    bool refreshSnapshot(const QString& id, const Profile& sourceProfile,
                         const QString& sourceProfileName, bool riskConfirmed,
                         QString* error = nullptr, const QDateTime& nowUtc = {});
    bool cancelEntry(const QString& id, const QString& reason = {},
                     QString* error = nullptr, const QDateTime& nowUtc = {});
    bool endNow(const QString& id, QString* error = nullptr, const QDateTime& nowUtc = {});
    bool removeEntry(const QString& id, QString* error = nullptr, const QDateTime& nowUtc = {});

    // Coordinator-facing state & lifecycle hooks.
    std::optional<ScheduledProfiles::ActiveCandidate> activeCandidate(const QDateTime& nowUtc) const;
    bool loadProfile(const QString& id, Profile& outProfile, QString* error = nullptr) const;
    void markActivated(const QString& id, const QDateTime& nowUtc);
    void markReverted(const QString& id, const QDateTime& nowUtc);
    void markFailed(const QString& id, const QString& reason, const QDateTime& nowUtc);
    void markMissedAndPruneSnapshots(const QDateTime& nowUtc,
                                     const QSet<QString>& overriddenIds = {},
                                     const QString& coveringCloudTitle = {});
    QList<QDateTime> nextBoundaryTimes(const QDateTime& nowUtc) const;

    // Exposed for BackupRestoreService validation.
    static bool validateManifestBytes(const QByteArray& bytes, QList<Entry>& outEntries,
                                      QString* error = nullptr);

signals:
    void changed();

private:
    bool saveManifest(const QList<Entry>& entries, QString* error) const;
    int activeWindowCount(const QDateTime& nowUtc, const QString& excludeId = {}) const;
    int indexOf(const QString& id) const;
    static QByteArray encodeManifest(const QList<Entry>& entries);
    void pruneHistory(QList<Entry>& entries, const QDateTime& nowUtc,
                      QStringList* removedSnapshots = nullptr) const;

    QString directory_;
    QList<Entry> entries_;
    bool corruptManifest_ = false;
    QString loadError_;
};
