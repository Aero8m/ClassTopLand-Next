#pragma once

#include "LocalScheduledProfiles.h"

#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <optional>

// Abstract source adapter so classtopland_core can arbitrate between local and
// cloud scheduled profiles without depending on Qt6::Network.
class ICloudScheduleSource {
public:
    virtual ~ICloudScheduleSource() = default;
    virtual std::optional<ScheduledProfiles::ActiveCandidate> activeCandidate(const QDateTime& nowUtc) const = 0;
    virtual QList<ScheduledProfiles::ExternalWindow> knownWindows(const QDateTime& nowUtc) const = 0;
    virtual bool loadProfile(const QString& id, Profile& outProfile, QString* error = nullptr) const = 0;
    virtual void markActivated(const QString& id, const QDateTime& nowUtc) = 0;
    virtual void markReverted(const QString& id, const QDateTime& nowUtc) = 0;
    virtual void markFailed(const QString& id, const QString& reason, const QDateTime& nowUtc) = 0;
    virtual void pruneExpired(const QDateTime& nowUtc) = 0;
    virtual QList<QDateTime> nextBoundaryTimes(const QDateTime& nowUtc) const = 0;
};

// Single writer to ProfileManager's temporary overlay slot.
// Priority policy: Cloud always takes precedence over Local.
class ScheduledProfileCoordinator final : public QObject
{
    Q_OBJECT
public:
    struct ActiveInfo {
        ScheduledProfiles::Source source = ScheduledProfiles::Source::Local;
        QString id;
        QString title;
        ScheduledProfiles::RulesMode rulesMode = ScheduledProfiles::RulesMode::Clear;
        QDateTime startsAtUtc;
        QDateTime endsAtUtc;
        QString overriddenLocalId;
        QString overriddenLocalTitle;
    };

    explicit ScheduledProfileCoordinator(LocalScheduledProfiles* local,
                                         ICloudScheduleSource* cloud = nullptr,
                                         QObject* parent = nullptr);

    void setCloudSource(ICloudScheduleSource* cloud);

    // Evaluates both sources (Cloud > Local), updates ProfileManager's temporary
    // overlay atomically, prunes expired snapshots, and arms the boundary timer.
    void evaluate(const QDateTime& nowUtc = {});

    QList<ScheduledProfiles::ExternalWindow> cloudWindows(const QDateTime& nowUtc = {}) const;
    QList<ScheduledProfiles::WindowOverlap> findConflicts(
        const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
        const QString& excludeLocalId = {}, const QDateTime& nowUtc = {}) const;

    std::optional<ActiveInfo> activeInfo() const;
    bool isLocalOverridden(const QString& localId) const;
    QString overriddenByTitle(const QString& localId) const;

signals:
    void changed();
    void transitionOccurred(ScheduledProfiles::Source source, const QString& message);

private:
    void armTimer(const QDateTime& nowUtc);
    void onBaselineCommitted();

    QPointer<LocalScheduledProfiles> local_;
    ICloudScheduleSource* cloud_ = nullptr;
    QTimer timer_;
    bool evaluating_ = false;
    bool hasActive_ = false;
    ScheduledProfiles::Source activeSource_ = ScheduledProfiles::Source::Local;
    QString activeId_;
    QString activeTitle_;
    QString activeSha256_;
    QDateTime activeEndsAtUtc_;
    ScheduledProfiles::RulesMode activeRulesMode_ = ScheduledProfiles::RulesMode::Clear;
    QByteArray activeBaselineRulesSig_;
    QString activeOverriddenLocalId_;
    QString activeOverriddenLocalTitle_;
    QHash<QString, QString> overriddenLocalTitles_;
};
