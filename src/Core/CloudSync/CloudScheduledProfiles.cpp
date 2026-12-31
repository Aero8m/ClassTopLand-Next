#include "CloudScheduledProfiles.h"

#include "CloudApi.h"
#include "CloudEndpoint.h"
#include "../ProfileManager/ProfileManager.h"
#include "../ScheduledProfiles/ScheduledProfileTypes.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QPointer>
#include <QUuid>

#include <algorithm>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcScheduled, "ctx.cloud.schedule")

constexpr int kSchemaVersion = 1;
constexpr int kMaxEventsPerSync = 200;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QJsonObject dataObject(const QByteArray& body)
{
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(body, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return {};
    return doc.object().value(QStringLiteral("data")).toObject();
}

QJsonObject entryToJson(const CloudScheduledProfiles::Entry& e)
{
    return {{QStringLiteral("id"), e.id},
            {QStringLiteral("target_id"), e.targetId},
            {QStringLiteral("title"), e.title},
            {QStringLiteral("starts_at"), ScheduledProfiles::formatUtc(e.startsAtUtc)},
            {QStringLiteral("ends_at"), ScheduledProfiles::formatUtc(e.endsAtUtc)},
            {QStringLiteral("timezone"), e.timezone},
            {QStringLiteral("rules_mode"), e.rulesMode},
            {QStringLiteral("format_version"), e.formatVersion},
            {QStringLiteral("sha256"), e.sha256},
            {QStringLiteral("download_url"), e.downloadPath},
            {QStringLiteral("cached"), e.cached}};
}

bool entryFromJson(const QJsonObject& obj, CloudScheduledProfiles::Entry& out)
{
    out.id = obj.value(QStringLiteral("id")).toString();
    out.targetId = obj.value(QStringLiteral("target_id")).toString();
    out.title = obj.value(QStringLiteral("title")).toString();
    out.startsAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("starts_at")).toString());
    out.endsAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("ends_at")).toString());
    out.timezone = obj.value(QStringLiteral("timezone")).toString();
    out.rulesMode = obj.value(QStringLiteral("rules_mode")).toString(QStringLiteral("clear"));
    out.formatVersion = obj.value(QStringLiteral("format_version")).toInt(1);
    out.sha256 = obj.value(QStringLiteral("sha256")).toString();
    out.downloadPath = obj.value(QStringLiteral("download_url")).toString();
    out.cached = obj.value(QStringLiteral("cached")).toBool();
    return ScheduledProfiles::validScheduleId(out.id) &&
           out.startsAtUtc.isValid() && out.endsAtUtc.isValid() &&
           out.endsAtUtc > out.startsAtUtc && !out.sha256.isEmpty();
}

QJsonArray setToJson(const QSet<QString>& set)
{
    QJsonArray arr;
    for (const auto& item : set) arr.append(item);
    return arr;
}

QSet<QString> jsonToSet(const QJsonArray& arr)
{
    QSet<QString> set;
    for (const auto& item : arr)
        if (item.isString()) set.insert(item.toString());
    return set;
}
} // namespace

CloudScheduledProfiles::CloudScheduledProfiles(const QString& dataDirectory, QObject* parent)
    : QObject(parent),
      cloudDirectory_(QDir(dataDirectory).absoluteFilePath(QStringLiteral("cloud")))
{
}

QString CloudScheduledProfiles::manifestPath() const
{
    return QDir(cloudDirectory_).filePath(QStringLiteral("scheduled_profiles.json"));
}

QString CloudScheduledProfiles::cacheDir() const
{
    return QDir(cloudDirectory_).filePath(QStringLiteral("schedules"));
}

QString CloudScheduledProfiles::cachePath(const QString& scheduleId) const
{
    if (!ScheduledProfiles::validScheduleId(scheduleId)) return {};
    return QDir(cacheDir()).filePath(scheduleId + QStringLiteral(".json"));
}

bool CloudScheduledProfiles::loadManifest(QString* error)
{
    const QString path = manifestPath();
    if (!QFileInfo::exists(path)) {
        manifestVersion_.clear();
        entries_.clear();
        pendingEvents_ = {};
        reportedActivated_.clear();
        reportedReverted_.clear();
        failedActivation_.clear();
        return true;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, file.errorString());
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    file.close();
    if (err.error != QJsonParseError::NoError || !doc.isObject() ||
        doc.object().value(QStringLiteral("schema_version")).toInt() != kSchemaVersion) {
        const QString backup = path + QStringLiteral(".corrupt-") +
                               QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmsszzz"));
        QFile::rename(path, backup);
        qCWarning(lcScheduled) << "Corrupt scheduled_profiles manifest preserved at" << backup;
        manifestVersion_.clear();
        entries_.clear();
        pendingEvents_ = {};
        reportedActivated_.clear();
        reportedReverted_.clear();
        failedActivation_.clear();
        return true;
    }
    const QJsonObject root = doc.object();
    manifestVersion_ = root.value(QStringLiteral("manifest_version")).toString();
    pendingEvents_ = root.value(QStringLiteral("pending_events")).toArray();
    reportedActivated_ = jsonToSet(root.value(QStringLiteral("reported_activated")).toArray());
    reportedReverted_ = jsonToSet(root.value(QStringLiteral("reported_reverted")).toArray());
    entries_.clear();
    for (const auto& item : root.value(QStringLiteral("schedules")).toArray()) {
        Entry entry;
        if (entryFromJson(item.toObject(), entry))
            entries_.append(std::move(entry));
    }
    return true;
}

bool CloudScheduledProfiles::saveManifest(QString* error) const
{
    QJsonArray schedules;
    for (const auto& e : entries_) schedules.append(entryToJson(e));
    const QJsonObject root{
        {QStringLiteral("schema_version"), kSchemaVersion},
        {QStringLiteral("manifest_version"), manifestVersion_},
        {QStringLiteral("schedules"), schedules},
        {QStringLiteral("pending_events"), pendingEvents_},
        {QStringLiteral("reported_activated"), setToJson(reportedActivated_)},
        {QStringLiteral("reported_reverted"), setToJson(reportedReverted_)}};
    return ScheduledProfiles::atomicWriteFile(
        manifestPath(), QJsonDocument(root).toJson(QJsonDocument::Compact), error);
}

void CloudScheduledProfiles::queueEvent(const QString& scheduleId, const QString& status, const QString& reason)
{
    if (!ScheduledProfiles::validScheduleId(scheduleId)) return;
    pendingEvents_.append(QJsonObject{
        {QStringLiteral("event_id"), QUuid::createUuid().toString(QUuid::Id128)},
        {QStringLiteral("schedule_id"), scheduleId},
        {QStringLiteral("status"), status},
        {QStringLiteral("reason"), reason.left(1000)},
        {QStringLiteral("occurred_at"), ScheduledProfiles::formatUtc(QDateTime::currentDateTimeUtc())}});
}

std::optional<ScheduledProfiles::ActiveCandidate> CloudScheduledProfiles::activeCandidate(
    const QDateTime& nowUtc) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    const Entry* chosen = nullptr;
    for (const auto& entry : entries_) {
        if (!entry.cached || failedActivation_.contains(entry.id)) continue;
        if (entry.startsAtUtc <= now && now < entry.endsAtUtc) {
            if (!chosen || entry.startsAtUtc < chosen->startsAtUtc ||
                (entry.startsAtUtc == chosen->startsAtUtc && entry.id < chosen->id)) {
                chosen = &entry;
            }
        }
    }
    if (!chosen) return std::nullopt;
    return ScheduledProfiles::ActiveCandidate{
        ScheduledProfiles::Source::Cloud,
        chosen->id,
        chosen->title,
        chosen->sha256,
        chosen->startsAtUtc,
        chosen->endsAtUtc,
        ScheduledProfiles::rulesModeFromString(chosen->rulesMode),
        chosen->formatVersion};
}

QList<ScheduledProfiles::ExternalWindow> CloudScheduledProfiles::knownWindows(const QDateTime& nowUtc) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    QList<ScheduledProfiles::ExternalWindow> result;
    for (const auto& entry : entries_) {
        if (entry.endsAtUtc <= now) continue;
        result.append({ScheduledProfiles::Source::Cloud, entry.id, entry.title,
                       entry.startsAtUtc, entry.endsAtUtc, entry.cached});
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.startsAtUtc != b.startsAtUtc) return a.startsAtUtc < b.startsAtUtc;
        return a.id < b.id;
    });
    return result;
}

bool CloudScheduledProfiles::loadProfile(const QString& id, Profile& outProfile, QString* error) const
{
    const Entry* found = nullptr;
    for (const auto& entry : entries_) {
        if (entry.id == id) { found = &entry; break; }
    }
    if (!found) return fail(error, QStringLiteral("not_found"));
    const QString path = cachePath(id);
    if (path.isEmpty()) return fail(error, QStringLiteral("invalid_id"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, QStringLiteral("cache_missing"));
    const QByteArray raw = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return fail(error, file.errorString());
    return ScheduledProfiles::decodeSnapshot(
        raw, found->formatVersion, found->sha256, /*allowFileAudio=*/false, outProfile, error);
}

void CloudScheduledProfiles::markActivated(const QString& id, const QDateTime&)
{
    if (reportedActivated_.contains(id)) return;
    queueEvent(id, QStringLiteral("active"));
    reportedActivated_.insert(id);
    QString err;
    if (!saveManifest(&err))
        qCWarning(lcScheduled) << "Could not persist cloud scheduled profile activation:" << err;
}

void CloudScheduledProfiles::markReverted(const QString& id, const QDateTime&)
{
    bool dirty = failedActivation_.remove(id);
    const bool stillKnown = std::any_of(entries_.cbegin(), entries_.cend(),
                                        [&](const Entry& e) { return e.id == id; });
    if (stillKnown && !reportedReverted_.contains(id)) {
        queueEvent(id, QStringLiteral("reverted"));
        reportedReverted_.insert(id);
        dirty = true;
    }
    if (dirty) {
        QString err;
        if (!saveManifest(&err))
            qCWarning(lcScheduled) << "Could not persist cloud scheduled profile revert:" << err;
    }
}

void CloudScheduledProfiles::markFailed(const QString& id, const QString& reason, const QDateTime&)
{
    failedActivation_.insert(id);
    queueEvent(id, QStringLiteral("failed"), reason);
    QString err;
    if (!saveManifest(&err))
        qCWarning(lcScheduled) << "Could not persist cloud scheduled profile failure:" << err;
}

void CloudScheduledProfiles::pruneExpired(const QDateTime& nowUtc)
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    QList<Entry> kept;
    bool dirty = false;
    for (const auto& entry : entries_) {
        if (entry.endsAtUtc <= now) {
            const QString path = cachePath(entry.id);
            if (!path.isEmpty()) QFile::remove(path);
            failedActivation_.remove(entry.id);
            dirty = true;
        } else {
            kept.append(entry);
        }
    }
    if (dirty) {
        entries_ = std::move(kept);
        QString saveErr;
        if (!saveManifest(&saveErr))
            qCWarning(lcScheduled) << "Could not persist scheduled profiles manifest:" << saveErr;
    }
}

QList<QDateTime> CloudScheduledProfiles::nextBoundaryTimes(const QDateTime& nowUtc) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    QList<QDateTime> boundaries;
    for (const auto& entry : entries_) {
        if (entry.startsAtUtc > now) boundaries.append(entry.startsAtUtc);
        if (entry.endsAtUtc > now) boundaries.append(entry.endsAtUtc);
    }
    return boundaries;
}

QJsonObject CloudScheduledProfiles::activeTelemetry() const
{
    const auto active = ProfileManager::instance().temporaryProfile();
    if (!active || active->source != ProfileManager::TemporarySource::Cloud) return {};
    return {{QStringLiteral("id"), active->id},
            {QStringLiteral("title"), active->title.left(100)},
            {QStringLiteral("starts_at"), ScheduledProfiles::formatUtc(active->startsAtUtc)},
            {QStringLiteral("ends_at"), ScheduledProfiles::formatUtc(active->endsAtUtc)},
            {QStringLiteral("sha256"), active->sha256}};
}

void CloudScheduledProfiles::cancelSync()
{
    ++syncEpoch_;
    syncInFlight_ = false;
}

void CloudScheduledProfiles::clearAll()
{
    ++syncEpoch_;
    syncInFlight_ = false;
    manifestVersion_.clear();
    entries_.clear();
    pendingEvents_ = {};
    reportedActivated_.clear();
    reportedReverted_.clear();
    failedActivation_.clear();
    failedDownloads_.clear();
    downloadFailures_.clear();
    clockSkewSeconds_.reset();
    QDir(cacheDir()).removeRecursively();
    QFile::remove(manifestPath());
    emit changed();
}

void CloudScheduledProfiles::sync(CloudApi* api, const QString& origin, const QByteArray& bearer,
                                  const QString& serverManifestVersion, const QDateTime& serverTimeUtc,
                                  std::function<void()> onUnauthorized, bool allowFollowUp)
{
    if (serverTimeUtc.isValid()) {
        clockSkewSeconds_ = static_cast<int>(
            qBound<qint64>(-86400LL * 365, serverTimeUtc.secsTo(QDateTime::currentDateTimeUtc()), 86400LL * 365));
    }
    if (!api || bearer.isEmpty() || syncInFlight_) return;
    if (!serverManifestVersion.isEmpty() && serverManifestVersion == manifestVersion_ && pendingEvents_.isEmpty())
        return;
    syncInFlight_ = true;
    const quint64 epoch = syncEpoch_;
    QJsonArray batch;
    for (qsizetype i = 0; i < pendingEvents_.size() && i < kMaxEventsPerSync; ++i)
        batch.append(pendingEvents_.at(i));
    const QJsonObject body{{QStringLiteral("known_manifest_version"), manifestVersion_},
                           {QStringLiteral("events"), batch}};
    QPointer<CloudScheduledProfiles> guard(this);
    QPointer<CloudApi> apiGuard(api);
    api->postJson(Cloud::apiUrl(origin, QStringLiteral("/device/scheduled-profiles/sync")), bearer, body,
                  [guard, apiGuard, origin, bearer, epoch, allowFollowUp,
                   onUnauthorized = std::move(onUnauthorized)](
                      const CloudApi::Reply& reply) mutable {
                      if (!guard || guard->syncEpoch_ != epoch || !apiGuard) return;
                      if (reply.status == 401) {
                          guard->syncInFlight_ = false;
                          if (onUnauthorized) onUnauthorized();
                          return;
                      }
                      if (!reply.ok()) {
                          guard->syncInFlight_ = false;
                          qCWarning(lcScheduled) << "Scheduled profile sync failed, HTTP" << reply.status;
                          return;
                      }
                      const QJsonObject data = dataObject(reply.body);
                      QSet<QString> accepted;
                      for (const auto& item : data.value(QStringLiteral("accepted_event_ids")).toArray())
                          accepted.insert(item.toString());
                      QJsonArray remainingEvents;
                      for (const auto& ev : guard->pendingEvents_) {
                          if (!accepted.contains(ev.toObject().value(QStringLiteral("event_id")).toString()))
                              remainingEvents.append(ev);
                      }
                      guard->pendingEvents_ = remainingEvents;

                      QList<Entry> remoteEntries;
                      QSet<QString> remoteIds;
                      for (const auto& item : data.value(QStringLiteral("schedules")).toArray()) {
                          Entry parsed;
                          if (entryFromJson(item.toObject(), parsed)) {
                              remoteIds.insert(parsed.id);
                              remoteEntries.append(std::move(parsed));
                          }
                      }
                      // If the currently active cloud schedule was canceled remotely, queue the event
                      // and let ScheduledProfileCoordinator revert (or fall back to an active local schedule).
                      const auto currentTemp = ProfileManager::instance().temporaryProfile();
                      if (currentTemp && currentTemp->source == ProfileManager::TemporarySource::Cloud &&
                          !remoteIds.contains(currentTemp->id)) {
                          const QString canceledId = currentTemp->id;
                          guard->failedActivation_.remove(canceledId);
                          guard->queueEvent(canceledId, QStringLiteral("canceled"),
                                            tr("服务端已取消该定时档案"));
                      }
                      QHash<QString, Entry> oldMap;
                      for (const auto& old : guard->entries_) {
                          if (!remoteIds.contains(old.id)) {
                              const QString p = guard->cachePath(old.id);
                              if (!p.isEmpty()) QFile::remove(p);
                          } else {
                              oldMap.insert(old.id, old);
                          }
                      }
                      const QDateTime nowUtc = QDateTime::currentDateTimeUtc();
                      for (auto it = guard->failedDownloads_.begin(); it != guard->failedDownloads_.end();) {
                          if (!remoteIds.contains(it.key())) {
                              guard->downloadFailures_.remove(it.key());
                              it = guard->failedDownloads_.erase(it);
                          } else {
                              ++it;
                          }
                      }
                      QList<Entry> merged;
                      QList<Entry> toDownload;
                      for (auto item : remoteEntries) {
                          if (guard->reportedReverted_.contains(item.id)) continue;
                          const QString path = guard->cachePath(item.id);
                          const bool hasOld = oldMap.contains(item.id) &&
                                              oldMap.value(item.id).cached &&
                                              oldMap.value(item.id).sha256 == item.sha256 &&
                                              QFileInfo::exists(path);
                          if (hasOld) {
                              item.cached = true;
                              guard->failedDownloads_.remove(item.id);
                              guard->downloadFailures_.remove(item.id);
                              merged.append(item);
                          } else {
                              item.cached = false;
                              merged.append(item);
                              const auto failIt = guard->failedDownloads_.constFind(item.id);
                              if (failIt != guard->failedDownloads_.cend() &&
                                  failIt->first == item.sha256 && failIt->second > nowUtc) {
                                  continue;
                              }
                              if (failIt != guard->failedDownloads_.cend() && failIt->first != item.sha256) {
                                  guard->failedDownloads_.remove(item.id);
                                  guard->downloadFailures_.remove(item.id);
                              }
                              toDownload.append(item);
                          }
                      }
                      std::sort(merged.begin(), merged.end(), [](const Entry& a, const Entry& b) {
                          if (a.startsAtUtc != b.startsAtUtc) return a.startsAtUtc < b.startsAtUtc;
                          return a.id < b.id;
                      });
                      guard->entries_ = std::move(merged);
                      guard->manifestVersion_ = data.value(QStringLiteral("manifest_version")).toString();
                      QString err;
                      guard->saveManifest(&err);
                      if (toDownload.isEmpty()) {
                          guard->syncInFlight_ = false;
                          emit guard->changed();
                      } else {
                          guard->downloadNext(apiGuard, origin, bearer, 0, std::move(toDownload), 0,
                                              allowFollowUp, std::move(onUnauthorized));
                      }
                  });
}

void CloudScheduledProfiles::downloadNext(CloudApi* api, const QString& origin, const QByteArray& bearer,
                                          int index, QList<Entry> pendingDownloads, int newlyCached,
                                          bool allowFollowUp, std::function<void()> onUnauthorized)
{
    if (index >= pendingDownloads.size()) {
        syncInFlight_ = false;
        QString err;
        saveManifest(&err);
        emit changed();
        if (allowFollowUp && newlyCached > 0)
            flushEventsIfNeeded(api, origin, bearer, std::move(onUnauthorized));
        return;
    }
    const Entry entry = pendingDownloads.at(index);
    const auto recordFailure = [this, &entry](const QString& reason) {
        const int count = downloadFailures_.value(entry.id, 0) + 1;
        downloadFailures_.insert(entry.id, count);
        const int delaySecs = qMin(600, 30 * (1 << qMin(count - 1, 5)));
        failedDownloads_.insert(entry.id, {entry.sha256, QDateTime::currentDateTimeUtc().addSecs(delaySecs)});
        queueEvent(entry.id, QStringLiteral("failed"), reason);
    };
    QUrl url;
    QString urlErr;
    if (!Cloud::resolveApiPath(origin, entry.downloadPath, url, &urlErr)) {
        recordFailure(urlErr);
        downloadNext(api, origin, bearer, index + 1, std::move(pendingDownloads), newlyCached,
                     allowFollowUp, std::move(onUnauthorized));
        return;
    }
    const quint64 epoch = syncEpoch_;
    QPointer<CloudScheduledProfiles> guard(this);
    QPointer<CloudApi> apiGuard(api);
    api->get(url, bearer,
             [guard, apiGuard, origin, bearer, epoch, index, entry, newlyCached, allowFollowUp,
              pendingDownloads = std::move(pendingDownloads),
              onUnauthorized = std::move(onUnauthorized)](const CloudApi::Reply& reply) mutable {
                 if (!guard || guard->syncEpoch_ != epoch || !apiGuard) return;
                 if (reply.status == 401) {
                     guard->syncInFlight_ = false;
                     if (onUnauthorized) onUnauthorized();
                     return;
                 }
                 const auto failEntry = [&guard, &entry](const QString& reason) {
                     const int count = guard->downloadFailures_.value(entry.id, 0) + 1;
                     guard->downloadFailures_.insert(entry.id, count);
                     const int delaySecs = qMin(600, 30 * (1 << qMin(count - 1, 5)));
                     guard->failedDownloads_.insert(
                         entry.id, {entry.sha256, QDateTime::currentDateTimeUtc().addSecs(delaySecs)});
                     guard->queueEvent(entry.id, QStringLiteral("failed"), reason);
                 };
                 if (!reply.ok()) {
                     qCWarning(lcScheduled) << "Download failed for scheduled profile" << entry.id << reply.status;
                     failEntry(QStringLiteral("download_failed"));
                 } else {
                     Profile decoded;
                     QString err;
                     if (!ScheduledProfiles::decodeSnapshot(reply.body, entry.formatVersion, entry.sha256,
                                                            /*allowFileAudio=*/false, decoded, &err)) {
                         failEntry(err);
                     } else if (!ScheduledProfiles::atomicWriteFile(guard->cachePath(entry.id), reply.body, &err)) {
                         failEntry(QStringLiteral("save_failed: ") + err);
                     } else {
                         guard->failedDownloads_.remove(entry.id);
                         guard->downloadFailures_.remove(entry.id);
                         for (auto& current : guard->entries_) {
                             if (current.id == entry.id) current.cached = true;
                         }
                         guard->failedActivation_.remove(entry.id);
                         guard->queueEvent(entry.id, QStringLiteral("cached"));
                         ++newlyCached;
                     }
                 }
                 guard->downloadNext(apiGuard, origin, bearer, index + 1, std::move(pendingDownloads),
                                     newlyCached, allowFollowUp, std::move(onUnauthorized));
             });
}

void CloudScheduledProfiles::flushEventsIfNeeded(CloudApi* api, const QString& origin, const QByteArray& bearer,
                                                 std::function<void()> onUnauthorized)
{
    if (!pendingEvents_.isEmpty() && !syncInFlight_)
        sync(api, origin, bearer, manifestVersion_, {}, std::move(onUnauthorized), /*allowFollowUp=*/false);
}
