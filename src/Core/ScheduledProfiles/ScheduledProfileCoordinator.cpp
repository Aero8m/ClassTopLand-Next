#include "ScheduledProfileCoordinator.h"

#include "../ProfileManager/ProfileManager.h"

#include <QLoggingCategory>
#include <QScopedValueRollback>
#include <QSet>

#include <algorithm>

namespace {
Q_LOGGING_CATEGORY(lcScheduledCoord, "ctx.schedule.coordinator")

constexpr qint64 kMaxTimerIntervalMs = 60000;
constexpr qint64 kMinTimerIntervalMs = 500;

ProfileManager::TemporarySource toManagerSource(ScheduledProfiles::Source source)
{
    return source == ScheduledProfiles::Source::Cloud
        ? ProfileManager::TemporarySource::Cloud
        : ProfileManager::TemporarySource::Local;
}
} // namespace

ScheduledProfileCoordinator::ScheduledProfileCoordinator(LocalScheduledProfiles* local,
                                                         ICloudScheduleSource* cloud,
                                                         QObject* parent)
    : QObject(parent), local_(local), cloud_(cloud)
{
    timer_.setObjectName(QStringLiteral("scheduledProfileCoordinatorTimer"));
    timer_.setSingleShot(true);
    timer_.setTimerType(Qt::PreciseTimer);
    connect(&timer_, &QTimer::timeout, this, [this] { evaluate(); });
    if (local_) {
        connect(local_, &LocalScheduledProfiles::changed, this, [this] {
            if (!evaluating_) evaluate();
        });
    }
    connect(&ProfileManager::instance(), &ProfileManager::baselineCommitted,
            this, &ScheduledProfileCoordinator::onBaselineCommitted);
}

void ScheduledProfileCoordinator::setCloudSource(ICloudScheduleSource* cloud)
{
    cloud_ = cloud;
}

void ScheduledProfileCoordinator::onBaselineCommitted()
{
    if (evaluating_ || !hasActive_ || activeRulesMode_ != ScheduledProfiles::RulesMode::Preserve)
        return;
    const QByteArray newSig = ScheduledProfiles::rulesSignature(
        ProfileManager::instance().baselineProfile().reminderRules);
    if (newSig != activeBaselineRulesSig_) {
        evaluate();
    }
}

void ScheduledProfileCoordinator::evaluate(const QDateTime& nowUtc)
{
    if (evaluating_) return;
    QScopedValueRollback<bool> guard(evaluating_, true);

    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    auto& manager = ProfileManager::instance();
    const auto& baseline = manager.baselineProfile();
    const QByteArray baselineSig = ScheduledProfiles::rulesSignature(baseline.reminderRules);

    std::optional<ScheduledProfiles::ActiveCandidate> cloudCandidate;
    std::optional<ScheduledProfiles::ActiveCandidate> localCandidate;
    if (cloud_) cloudCandidate = cloud_->activeCandidate(now);
    if (local_) localCandidate = local_->activeCandidate(now);

    auto isSameAsCurrent = [&](const ScheduledProfiles::ActiveCandidate& candidate) {
        return hasActive_ &&
               manager.isTemporaryActive() &&
               activeSource_ == candidate.source &&
               activeId_ == candidate.id &&
               activeSha256_ == candidate.sha256 &&
               activeRulesMode_ == candidate.rulesMode;
    };

    // Track whether the currently active local candidate is overridden by cloud.
    QString overriddenLocalId;
    QString overriddenLocalTitle;

    std::optional<ScheduledProfiles::ActiveCandidate> chosen;
    Profile loadedProfile;
    bool loadedOk = false;
    bool prevFailed = false;

    auto tryLoad = [&](const ScheduledProfiles::ActiveCandidate& candidate) -> bool {
        Profile decoded;
        QString err;
        const bool ok = candidate.source == ScheduledProfiles::Source::Cloud
            ? (cloud_ && cloud_->loadProfile(candidate.id, decoded, &err))
            : (local_ && local_->loadProfile(candidate.id, decoded, &err));
        if (!ok) {
            qCWarning(lcScheduledCoord)
                << "Failed to activate scheduled profile"
                << (candidate.source == ScheduledProfiles::Source::Cloud ? "cloud" : "local")
                << candidate.id << err;
            if (hasActive_ && candidate.source == activeSource_ && candidate.id == activeId_)
                prevFailed = true;
            if (candidate.source == ScheduledProfiles::Source::Cloud && cloud_)
                cloud_->markFailed(candidate.id, err, now);
            else if (candidate.source == ScheduledProfiles::Source::Local && local_)
                local_->markFailed(candidate.id, err, now);
            return false;
        }
        ScheduledProfiles::applyRulesMode(decoded, candidate.rulesMode, baseline);
        loadedProfile = std::move(decoded);
        return true;
    };

    // Cloud always takes precedence over Local. If cloud fails to load, fall back to local.
    if (cloudCandidate) {
        if (isSameAsCurrent(*cloudCandidate) &&
            (activeRulesMode_ != ScheduledProfiles::RulesMode::Preserve || activeBaselineRulesSig_ == baselineSig)) {
            chosen = cloudCandidate;
        } else if (tryLoad(*cloudCandidate)) {
            chosen = cloudCandidate;
            loadedOk = true;
        } else {
            cloudCandidate.reset();
        }
    }
    if (chosen && chosen->source == ScheduledProfiles::Source::Cloud && localCandidate) {
        overriddenLocalId = localCandidate->id;
        overriddenLocalTitle = localCandidate->title;
        overriddenLocalTitles_.insert(localCandidate->id, chosen->title);
    }
    if (!chosen && localCandidate) {
        if (isSameAsCurrent(*localCandidate) &&
            (activeRulesMode_ != ScheduledProfiles::RulesMode::Preserve || activeBaselineRulesSig_ == baselineSig)) {
            chosen = localCandidate;
        } else if (tryLoad(*localCandidate)) {
            chosen = localCandidate;
            loadedOk = true;
        }
    }

    const bool hadActive = hasActive_;
    const auto prevSource = activeSource_;
    const QString prevId = activeId_;
    const QString prevTitle = activeTitle_;
    const QString prevOverriddenId = activeOverriddenLocalId_;

    bool stateChanged = (prevOverriddenId != overriddenLocalId);
    QString notice;
    ScheduledProfiles::Source noticeSource = ScheduledProfiles::Source::Local;

    const bool switchingOut = hadActive &&
        (!chosen || chosen->source != prevSource || chosen->id != prevId);
    if (switchingOut) {
        const bool preempted = chosen &&
            ((prevSource == ScheduledProfiles::Source::Local &&
              chosen->source == ScheduledProfiles::Source::Cloud) ||
             (prevSource == chosen->source && activeEndsAtUtc_.isValid() && activeEndsAtUtc_ > now));
        if (!preempted && !prevFailed) {
            if (prevSource == ScheduledProfiles::Source::Cloud && cloud_)
                cloud_->markReverted(prevId, now);
            else if (prevSource == ScheduledProfiles::Source::Local && local_)
                local_->markReverted(prevId, now);
        }
        stateChanged = true;
    }

    if (chosen) {
        const bool isNewOverlay = !hadActive ||
            chosen->source != prevSource ||
            chosen->id != prevId ||
            chosen->sha256 != activeSha256_ ||
            chosen->rulesMode != activeRulesMode_;
        if (loadedOk) {
            ProfileManager::TemporaryProfile overlay;
            overlay.source = toManagerSource(chosen->source);
            overlay.id = chosen->id;
            overlay.title = chosen->title;
            overlay.rulesMode = ScheduledProfiles::rulesModeToString(chosen->rulesMode);
            overlay.sha256 = chosen->sha256;
            overlay.startsAtUtc = chosen->startsAtUtc;
            overlay.endsAtUtc = chosen->endsAtUtc;
            overlay.profile = std::move(loadedProfile);
            manager.setTemporaryProfile(std::move(overlay));

            if (isNewOverlay) {
                if (chosen->source == ScheduledProfiles::Source::Cloud && cloud_)
                    cloud_->markActivated(chosen->id, now);
                else if (chosen->source == ScheduledProfiles::Source::Local && local_)
                    local_->markActivated(chosen->id, now);

                const QString endText = chosen->endsAtUtc.toLocalTime().toString(QStringLiteral("MM-dd HH:mm"));
                noticeSource = chosen->source;
                if (chosen->source == ScheduledProfiles::Source::Cloud &&
                    hadActive && prevSource == ScheduledProfiles::Source::Local) {
                    notice = tr("集控定时档案「%1」优先级更高，已覆盖本地定时档案「%2」（将于 %3 自动恢复）")
                                 .arg(chosen->title, prevTitle, endText);
                } else if (chosen->source == ScheduledProfiles::Source::Local &&
                           hadActive && prevSource == ScheduledProfiles::Source::Cloud) {
                    notice = tr("集控临时档案已结束，已切回本地定时档案：%1（将于 %2 自动恢复）")
                                 .arg(chosen->title, endText);
                } else {
                    const QString kind = chosen->source == ScheduledProfiles::Source::Cloud
                        ? tr("集控临时档案")
                        : tr("本地临时档案");
                    notice = tr("已切换为%1：%2，将于 %3 自动恢复")
                                 .arg(kind, chosen->title, endText);
                }
                stateChanged = true;
            }
            activeBaselineRulesSig_ = baselineSig;
        }
        hasActive_ = true;
        activeSource_ = chosen->source;
        activeId_ = chosen->id;
        activeTitle_ = chosen->title;
        activeSha256_ = chosen->sha256;
        activeEndsAtUtc_ = chosen->endsAtUtc;
        activeRulesMode_ = chosen->rulesMode;
        activeOverriddenLocalId_ = overriddenLocalId;
        activeOverriddenLocalTitle_ = overriddenLocalTitle;
    } else {
        if (manager.isTemporaryActive()) {
            manager.clearTemporaryProfile();
            stateChanged = true;
        }
        if (hadActive) {
            noticeSource = prevSource;
            notice = tr("临时档案时段已结束，已恢复日常档案");
            stateChanged = true;
        }
        hasActive_ = false;
        activeId_.clear();
        activeTitle_.clear();
        activeSha256_.clear();
        activeEndsAtUtc_ = {};
        activeBaselineRulesSig_.clear();
        activeOverriddenLocalId_.clear();
        activeOverriddenLocalTitle_.clear();
    }

    if (cloud_) cloud_->pruneExpired(now);
    if (local_) {
        QSet<QString> overriddenSet;
        QString coveringTitle;
        for (auto it = overriddenLocalTitles_.cbegin(); it != overriddenLocalTitles_.cend(); ++it) {
            overriddenSet.insert(it.key());
            if (coveringTitle.isEmpty()) coveringTitle = it.value();
        }
        local_->markMissedAndPruneSnapshots(now, overriddenSet, coveringTitle);
        // Clean map entries that are no longer active.
        const auto currentEntries = local_->entries();
        QSet<QString> liveIds;
        for (const auto& entry : currentEntries) {
            if (entry.status == ScheduledProfiles::EntryStatus::Active && entry.endsAtUtc > now)
                liveIds.insert(entry.id);
        }
        for (auto it = overriddenLocalTitles_.begin(); it != overriddenLocalTitles_.end();) {
            if (!liveIds.contains(it.key())) it = overriddenLocalTitles_.erase(it);
            else ++it;
        }
    }

    armTimer(now);
    if (stateChanged) emit changed();
    if (!notice.isEmpty()) emit transitionOccurred(noticeSource, notice);
}

void ScheduledProfileCoordinator::armTimer(const QDateTime& nowUtc)
{
    qint64 delayMs = kMaxTimerIntervalMs;
    auto consider = [&](const QList<QDateTime>& boundaries) {
        for (const auto& boundary : boundaries) {
            if (boundary.isValid() && boundary > nowUtc)
                delayMs = std::min(delayMs, nowUtc.msecsTo(boundary));
        }
    };
    if (cloud_) consider(cloud_->nextBoundaryTimes(nowUtc));
    if (local_) consider(local_->nextBoundaryTimes(nowUtc));
    timer_.start(static_cast<int>(qBound(kMinTimerIntervalMs, delayMs, kMaxTimerIntervalMs)));
}

QList<ScheduledProfiles::ExternalWindow> ScheduledProfileCoordinator::cloudWindows(
    const QDateTime& nowUtc) const
{
    if (!cloud_) return {};
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    return cloud_->knownWindows(now);
}

QList<ScheduledProfiles::WindowOverlap> ScheduledProfileCoordinator::findConflicts(
    const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
    const QString& excludeLocalId, const QDateTime& nowUtc) const
{
    QList<ScheduledProfiles::WindowOverlap> result;
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    for (const auto& ext : cloudWindows(now)) {
        if (ScheduledProfiles::overlaps(startsAtUtc, endsAtUtc, ext.startsAtUtc, ext.endsAtUtc)) {
            result.append({ext.source, ext.id, ext.title, ext.startsAtUtc, ext.endsAtUtc});
        }
    }
    if (local_) {
        result.append(local_->findLocalOverlaps(startsAtUtc, endsAtUtc, excludeLocalId, now));
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.source != b.source) return a.source == ScheduledProfiles::Source::Cloud;
        if (a.startsAtUtc != b.startsAtUtc) return a.startsAtUtc < b.startsAtUtc;
        return a.id < b.id;
    });
    return result;
}

std::optional<ScheduledProfileCoordinator::ActiveInfo> ScheduledProfileCoordinator::activeInfo() const
{
    if (!hasActive_) return std::nullopt;
    const auto active = ProfileManager::instance().temporaryProfile();
    if (!active) return std::nullopt;
    return ActiveInfo{
        activeSource_,
        active->id,
        active->title,
        activeRulesMode_,
        active->startsAtUtc,
        active->endsAtUtc,
        activeOverriddenLocalId_,
        activeOverriddenLocalTitle_};
}

bool ScheduledProfileCoordinator::isLocalOverridden(const QString& localId) const
{
    return !activeOverriddenLocalId_.isEmpty() && activeOverriddenLocalId_ == localId;
}

QString ScheduledProfileCoordinator::overriddenByTitle(const QString& localId) const
{
    return isLocalOverridden(localId) ? activeTitle_ : QString();
}
