#pragma once

#include "../ScheduledProfiles/ScheduledProfileCoordinator.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QSet>
#include <QString>

#include <functional>
#include <optional>

class CloudApi;
struct Profile;

// Persists pre-cached scheduled temporary profiles under <data>/cloud/ and
// implements ICloudScheduleSource so ScheduledProfileCoordinator arbitrates
// them alongside local schedules (Cloud > Local).
class CloudScheduledProfiles final : public QObject, public ICloudScheduleSource
{
    Q_OBJECT
public:
    struct Entry
    {
        QString id;
        QString targetId;
        QString title;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        QString timezone;
        QString rulesMode = QStringLiteral("clear");
        int formatVersion = 1;
        QString sha256;
        QString downloadPath;
        bool cached = false;
    };

    explicit CloudScheduledProfiles(const QString& dataDirectory, QObject* parent = nullptr);

    // Synchronously loads local cache manifest before UI creation.
    bool loadManifest(QString* error = nullptr);

    void sync(CloudApi* api, const QString& origin, const QByteArray& bearer,
              const QString& serverManifestVersion, const QDateTime& serverTimeUtc,
              std::function<void()> onUnauthorized, bool allowFollowUp = true);
    void cancelSync();
    void clearAll();

    bool hasPendingEvents() const { return !pendingEvents_.isEmpty(); }
    QString manifestVersion() const { return manifestVersion_; }
    std::optional<int> clockSkewSeconds() const { return clockSkewSeconds_; }
    QJsonObject activeTelemetry() const;
    QList<Entry> entries() const { return entries_; }

    // ICloudScheduleSource implementation
    std::optional<ScheduledProfiles::ActiveCandidate> activeCandidate(const QDateTime& nowUtc) const override;
    QList<ScheduledProfiles::ExternalWindow> knownWindows(const QDateTime& nowUtc) const override;
    bool loadProfile(const QString& id, Profile& outProfile, QString* error = nullptr) const override;
    void markActivated(const QString& id, const QDateTime& nowUtc) override;
    void markReverted(const QString& id, const QDateTime& nowUtc) override;
    void markFailed(const QString& id, const QString& reason, const QDateTime& nowUtc) override;
    void pruneExpired(const QDateTime& nowUtc) override;
    QList<QDateTime> nextBoundaryTimes(const QDateTime& nowUtc) const override;

signals:
    void changed();

private:
    bool saveManifest(QString* error) const;
    QString manifestPath() const;
    QString cacheDir() const;
    QString cachePath(const QString& scheduleId) const;
    void queueEvent(const QString& scheduleId, const QString& status, const QString& reason = {});
    void downloadNext(CloudApi* api, const QString& origin, const QByteArray& bearer,
                      int index, QList<Entry> pendingDownloads, int newlyCached, bool allowFollowUp,
                      std::function<void()> onUnauthorized);
    void flushEventsIfNeeded(CloudApi* api, const QString& origin, const QByteArray& bearer,
                             std::function<void()> onUnauthorized);

    QString cloudDirectory_;
    QString manifestVersion_;
    QList<Entry> entries_;
    QJsonArray pendingEvents_;
    QSet<QString> reportedActivated_;
    QSet<QString> reportedReverted_;
    QSet<QString> failedActivation_;
    QHash<QString, QPair<QString, QDateTime>> failedDownloads_;
    QHash<QString, int> downloadFailures_;
    std::optional<int> clockSkewSeconds_;
    bool syncInFlight_ = false;
    quint64 syncEpoch_ = 0;
};
