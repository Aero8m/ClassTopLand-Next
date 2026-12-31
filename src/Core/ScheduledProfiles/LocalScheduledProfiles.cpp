#include "LocalScheduledProfiles.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QTimeZone>

#include <algorithm>
#include <utility>

namespace {
Q_LOGGING_CATEGORY(lcLocalScheduled, "ctx.local.schedule")

constexpr int kSchemaVersion = 1;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QJsonObject entryToJson(const LocalScheduledProfiles::Entry& e)
{
    return {
        {QStringLiteral("id"), e.id},
        {QStringLiteral("source_profile_id"), e.sourceProfileId},
        {QStringLiteral("source_profile_name"), e.sourceProfileName},
        {QStringLiteral("title"), e.title},
        {QStringLiteral("note"), e.note},
        {QStringLiteral("starts_at"), ScheduledProfiles::formatUtc(e.startsAtUtc)},
        {QStringLiteral("ends_at"), ScheduledProfiles::formatUtc(e.endsAtUtc)},
        {QStringLiteral("timezone"), e.timezone},
        {QStringLiteral("rules_mode"), ScheduledProfiles::rulesModeToString(e.rulesMode)},
        {QStringLiteral("format_version"), e.formatVersion},
        {QStringLiteral("sha256"), e.sha256},
        {QStringLiteral("snapshot_available"), e.snapshotAvailable},
        {QStringLiteral("status"), ScheduledProfiles::statusToString(e.status)},
        {QStringLiteral("reason"), e.reason},
        {QStringLiteral("created_at"), ScheduledProfiles::formatUtc(e.createdAtUtc)},
        {QStringLiteral("updated_at"), ScheduledProfiles::formatUtc(e.updatedAtUtc)},
        {QStringLiteral("activated_at"), ScheduledProfiles::formatUtc(e.activatedAtUtc)},
        {QStringLiteral("reverted_at"), ScheduledProfiles::formatUtc(e.revertedAtUtc)},
        {QStringLiteral("canceled_at"), ScheduledProfiles::formatUtc(e.canceledAtUtc)}};
}

bool entryFromJson(const QJsonObject& obj, LocalScheduledProfiles::Entry& out, QString* error)
{
    out.id = obj.value(QStringLiteral("id")).toString();
    out.sourceProfileId = obj.value(QStringLiteral("source_profile_id")).toString();
    out.sourceProfileName = obj.value(QStringLiteral("source_profile_name")).toString();
    out.title = obj.value(QStringLiteral("title")).toString();
    out.note = obj.value(QStringLiteral("note")).toString();
    out.startsAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("starts_at")).toString());
    out.endsAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("ends_at")).toString());
    out.timezone = obj.value(QStringLiteral("timezone")).toString();
    bool modeOk = false;
    out.rulesMode = ScheduledProfiles::rulesModeFromString(
        obj.value(QStringLiteral("rules_mode")).toString(QStringLiteral("clear")), &modeOk);
    out.formatVersion = obj.value(QStringLiteral("format_version")).toInt(1);
    out.sha256 = obj.value(QStringLiteral("sha256")).toString();
    out.snapshotAvailable = obj.value(QStringLiteral("snapshot_available")).toBool();
    bool statusOk = false;
    out.status = ScheduledProfiles::statusFromString(
        obj.value(QStringLiteral("status")).toString(QStringLiteral("active")), &statusOk);
    out.reason = obj.value(QStringLiteral("reason")).toString();
    out.createdAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("created_at")).toString());
    out.updatedAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("updated_at")).toString());
    out.activatedAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("activated_at")).toString());
    out.revertedAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("reverted_at")).toString());
    out.canceledAtUtc = ScheduledProfiles::parseUtc(obj.value(QStringLiteral("canceled_at")).toString());

    if (!ScheduledProfiles::validScheduleId(out.id))
        return fail(error, QStringLiteral("定时档案 ID 格式无效"));
    if (out.title.trimmed().isEmpty() || out.title.size() > ScheduledProfiles::kMaxTitleLength)
        return fail(error, QStringLiteral("定时档案标题无效"));
    if (out.note.size() > ScheduledProfiles::kMaxNoteLength)
        return fail(error, QStringLiteral("定时档案备注长度超出上限"));
    if (!out.startsAtUtc.isValid() || !out.endsAtUtc.isValid() || out.endsAtUtc <= out.startsAtUtc)
        return fail(error, QStringLiteral("定时档案时间窗口无效"));
    if (!modeOk)
        return fail(error, QStringLiteral("定时档案规则策略无效"));
    if (!statusOk)
        return fail(error, QStringLiteral("定时档案状态无效"));
    if (out.sha256.isEmpty() || (out.formatVersion != 1 && out.formatVersion != 3))
        return fail(error, QStringLiteral("定时档案快照元数据无效"));
    return true;
}

bool readFileBytes(const QString& path, QByteArray& bytes, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, file.errorString());
    bytes = file.readAll();
    if (file.error() != QFileDevice::NoError)
        return fail(error, file.errorString());
    return true;
}

bool validateTitleAndNote(const QString& title, const QString& note, QString* error)
{
    const QString trimmed = title.trimmed();
    if (trimmed.isEmpty())
        return fail(error, QStringLiteral("请填写计划标题"));
    if (trimmed.size() > ScheduledProfiles::kMaxTitleLength)
        return fail(error, QStringLiteral("计划标题不能超过 %1 个字符").arg(ScheduledProfiles::kMaxTitleLength));
    if (note.size() > ScheduledProfiles::kMaxNoteLength)
        return fail(error, QStringLiteral("备注不能超过 %1 个字符").arg(ScheduledProfiles::kMaxNoteLength));
    return true;
}

QString formatConflictMessage(const ScheduledProfiles::WindowOverlap& overlap)
{
    const QString sourceLabel = overlap.source == ScheduledProfiles::Source::Cloud
        ? QStringLiteral("集控定时档案")
        : QStringLiteral("本地定时档案");
    const QString windowText = QStringLiteral("%1 — %2")
        .arg(overlap.startsAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
             overlap.endsAtUtc.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")));
    if (overlap.source == ScheduledProfiles::Source::Cloud) {
        return QStringLiteral("与%1「%2」（%3）时间段重叠。集控计划优先，请调整时间或联系管理员取消。")
            .arg(sourceLabel, overlap.title, windowText);
    }
    return QStringLiteral("与%1「%2」（%3）时间段重叠，请调整时间。")
        .arg(sourceLabel, overlap.title, windowText);
}

QString defaultTimezone()
{
    const QByteArray id = QTimeZone::systemTimeZoneId();
    return id.isEmpty() ? QStringLiteral("UTC") : QString::fromUtf8(id);
}

} // namespace

LocalScheduledProfiles::LocalScheduledProfiles(const QString& dataDirectory, QObject* parent)
    : QObject(parent),
      directory_(QDir(dataDirectory).absoluteFilePath(QStringLiteral("scheduled-profiles")))
{
}

QString LocalScheduledProfiles::manifestPath() const
{
    return QDir(directory_).filePath(QStringLiteral("manifest.json"));
}

QString LocalScheduledProfiles::snapshotDir() const
{
    return QDir(directory_).filePath(QStringLiteral("snapshots"));
}

QString LocalScheduledProfiles::snapshotPath(const QString& id) const
{
    if (!ScheduledProfiles::validScheduleId(id)) return {};
    return QDir(snapshotDir()).filePath(id + QStringLiteral(".json"));
}

bool LocalScheduledProfiles::validateManifestBytes(const QByteArray& bytes, QList<Entry>& outEntries,
                                                   QString* error)
{
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(bytes, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(error, QStringLiteral("定时档案清单 JSON 损坏：%1").arg(parseError.errorString()));
    const QJsonObject root = doc.object();
    if (root.value(QStringLiteral("schema_version")).toInt() != kSchemaVersion)
        return fail(error, QStringLiteral("定时档案清单版本不受支持"));
    if (!root.value(QStringLiteral("schedules")).isArray())
        return fail(error, QStringLiteral("定时档案清单缺少 schedules 数组"));
    QList<Entry> parsed;
    QSet<QString> ids;
    for (const auto& item : root.value(QStringLiteral("schedules")).toArray()) {
        if (!item.isObject())
            return fail(error, QStringLiteral("定时档案清单条目格式无效"));
        Entry entry;
        if (!entryFromJson(item.toObject(), entry, error))
            return false;
        if (ids.contains(entry.id))
            return fail(error, QStringLiteral("定时档案清单存在重复 ID：%1").arg(entry.id));
        ids.insert(entry.id);
        parsed.append(std::move(entry));
    }
    outEntries = std::move(parsed);
    return true;
}

QByteArray LocalScheduledProfiles::encodeManifest(const QList<Entry>& entries)
{
    QJsonArray schedules;
    for (const auto& entry : entries) schedules.append(entryToJson(entry));
    const QJsonObject root{
        {QStringLiteral("schema_version"), kSchemaVersion},
        {QStringLiteral("schedules"), schedules}};
    return QJsonDocument(root).toJson(QJsonDocument::Indented);
}

bool LocalScheduledProfiles::saveManifest(const QList<Entry>& entries, QString* error) const
{
    return ScheduledProfiles::atomicWriteFile(manifestPath(), encodeManifest(entries), error);
}

bool LocalScheduledProfiles::load(QString* error)
{
    if (error) error->clear();
    const QString path = manifestPath();
    if (!QFileInfo::exists(path)) {
        entries_.clear();
        corruptManifest_ = false;
        loadError_.clear();
        return true;
    }
    QByteArray bytes;
    if (!readFileBytes(path, bytes, error)) {
        corruptManifest_ = true;
        loadError_ = error ? *error : QStringLiteral("无法读取本地定时档案清单");
        qCWarning(lcLocalScheduled) << "Could not read local scheduled profiles manifest:" << loadError_;
        return false;
    }
    QList<Entry> parsed;
    QString parseErr;
    if (!validateManifestBytes(bytes, parsed, &parseErr)) {
        // Preserve the corrupt file intact; refuse writes until the user explicitly resets.
        corruptManifest_ = true;
        loadError_ = parseErr;
        if (error) *error = parseErr;
        qCWarning(lcLocalScheduled) << "Corrupt local scheduled profiles manifest preserved at" << path << parseErr;
        return false;
    }
    for (auto& entry : parsed) {
        const QString snap = snapshotPath(entry.id);
        entry.snapshotAvailable = entry.snapshotAvailable && !snap.isEmpty() && QFileInfo::exists(snap);
    }
    entries_ = std::move(parsed);
    corruptManifest_ = false;
    loadError_.clear();
    return true;
}

bool LocalScheduledProfiles::resetCorruptManifest(QString* backupPath, QString* error)
{
    if (error) error->clear();
    if (backupPath) backupPath->clear();
    const QString path = manifestPath();
    if (QFileInfo::exists(path)) {
        const QString backup = path + QStringLiteral(".corrupt-") +
            QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyyMMdd-HHmmsszzz"));
        if (!QFile::rename(path, backup))
            return fail(error, QStringLiteral("无法备份损坏的清单文件：%1").arg(path));
        if (backupPath) *backupPath = backup;
    }
    QList<Entry> empty;
    if (!saveManifest(empty, error))
        return false;
    entries_.clear();
    corruptManifest_ = false;
    loadError_.clear();
    emit changed();
    return true;
}

std::optional<LocalScheduledProfiles::Entry> LocalScheduledProfiles::findEntry(const QString& id) const
{
    const int idx = indexOf(id);
    if (idx < 0) return std::nullopt;
    return entries_.at(idx);
}

int LocalScheduledProfiles::indexOf(const QString& id) const
{
    for (int i = 0; i < entries_.size(); ++i) {
        if (entries_.at(i).id == id) return i;
    }
    return -1;
}

int LocalScheduledProfiles::activeWindowCount(const QDateTime& nowUtc, const QString& excludeId) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    int count = 0;
    for (const auto& entry : entries_) {
        if (!excludeId.isEmpty() && entry.id == excludeId) continue;
        if (entry.status == ScheduledProfiles::EntryStatus::Active && entry.endsAtUtc > now)
            ++count;
    }
    return count;
}

QList<ScheduledProfiles::WindowOverlap> LocalScheduledProfiles::findLocalOverlaps(
    const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
    const QString& excludeId, const QDateTime& nowUtc) const
{
    QList<ScheduledProfiles::WindowOverlap> result;
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    for (const auto& entry : entries_) {
        if (!excludeId.isEmpty() && entry.id == excludeId) continue;
        if (entry.status != ScheduledProfiles::EntryStatus::Active) continue;
        if (entry.endsAtUtc <= now) continue;
        if (ScheduledProfiles::overlaps(startsAtUtc, endsAtUtc, entry.startsAtUtc, entry.endsAtUtc)) {
            result.append({ScheduledProfiles::Source::Local, entry.id, entry.title,
                           entry.startsAtUtc, entry.endsAtUtc});
        }
    }
    std::sort(result.begin(), result.end(), [](const auto& a, const auto& b) {
        if (a.startsAtUtc != b.startsAtUtc) return a.startsAtUtc < b.startsAtUtc;
        return a.id < b.id;
    });
    return result;
}

bool LocalScheduledProfiles::createEntry(
    const CreateRequest& req,
    const QList<ScheduledProfiles::ExternalWindow>& externalWindows,
    QString& createdId, QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    createdId.clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先在「定时档案」页面备份并重置：%1").arg(loadError_));
    if (!validateTitleAndNote(req.title, req.note, error))
        return false;
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    if (!ScheduledProfiles::validateWindow(req.startsAtUtc, req.endsAtUtc, now, error))
        return false;
    if (activeWindowCount(now) >= ScheduledProfiles::kMaxActiveEntries)
        return fail(error, QStringLiteral("待生效及生效中的本地定时档案已达上限（%1 条）")
                               .arg(ScheduledProfiles::kMaxActiveEntries));
    for (const auto& ext : externalWindows) {
        if (ScheduledProfiles::overlaps(req.startsAtUtc, req.endsAtUtc, ext.startsAtUtc, ext.endsAtUtc))
            return fail(error, formatConflictMessage({ext.source, ext.id, ext.title,
                                                      ext.startsAtUtc, ext.endsAtUtc}));
    }
    const auto localOverlaps = findLocalOverlaps(req.startsAtUtc, req.endsAtUtc, {}, now);
    if (!localOverlaps.isEmpty())
        return fail(error, formatConflictMessage(localOverlaps.first()));

    if (req.rulesMode == ScheduledProfiles::RulesMode::Replace) {
        const auto risks = ScheduledProfiles::classifyAutomationRisks(req.sourceProfile);
        if (!risks.isEmpty() && !req.riskConfirmed)
            return fail(error, QStringLiteral("所选档案包含高风险自动化或自定义音频动作，请确认后再创建"));
    }

    QByteArray snapshotBytes;
    QString sha256;
    int formatVersion = 1;
    if (!ScheduledProfiles::encodeLocalSnapshot(req.sourceProfile, req.rulesMode,
                                                snapshotBytes, sha256, formatVersion, error)) {
        return false;
    }

    const QString id = ScheduledProfiles::newScheduleId();
    const QString snapPath = snapshotPath(id);
    if (!ScheduledProfiles::atomicWriteFile(snapPath, snapshotBytes, error))
        return false;

    Entry entry;
    entry.id = id;
    entry.sourceProfileId = req.sourceProfileId;
    entry.sourceProfileName = req.sourceProfileName.trimmed().isEmpty()
        ? req.sourceProfile.name : req.sourceProfileName.trimmed();
    entry.title = req.title.trimmed();
    entry.note = req.note;
    entry.startsAtUtc = req.startsAtUtc.toUTC();
    entry.endsAtUtc = req.endsAtUtc.toUTC();
    entry.timezone = req.timezone.trimmed().isEmpty() ? defaultTimezone() : req.timezone.trimmed();
    entry.rulesMode = req.rulesMode;
    entry.formatVersion = formatVersion;
    entry.sha256 = sha256;
    entry.snapshotAvailable = true;
    entry.status = ScheduledProfiles::EntryStatus::Active;
    entry.createdAtUtc = now;
    entry.updatedAtUtc = now;

    QList<Entry> next = entries_;
    next.append(entry);
    if (!saveManifest(next, error)) {
        QFile::remove(snapPath);
        return false;
    }
    entries_ = std::move(next);
    createdId = id;
    emit changed();
    return true;
}

bool LocalScheduledProfiles::updateEntry(
    const QString& id, const UpdateRequest& req,
    const QList<ScheduledProfiles::ExternalWindow>& externalWindows,
    QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先备份并重置：%1").arg(loadError_));
    const int idx = indexOf(id);
    if (idx < 0)
        return fail(error, QStringLiteral("未找到要编辑的定时档案"));
    const Entry existing = entries_.at(idx);
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    if (ScheduledProfiles::phaseForWindow(existing.status, existing.startsAtUtc, existing.endsAtUtc, now)
        != ScheduledProfiles::Phase::Upcoming) {
        return fail(error, QStringLiteral("仅待生效的定时档案支持编辑"));
    }
    if (!validateTitleAndNote(req.title, req.note, error))
        return false;
    if (!ScheduledProfiles::validateWindow(req.startsAtUtc, req.endsAtUtc, now, error))
        return false;
    for (const auto& ext : externalWindows) {
        if (ScheduledProfiles::overlaps(req.startsAtUtc, req.endsAtUtc, ext.startsAtUtc, ext.endsAtUtc))
            return fail(error, formatConflictMessage({ext.source, ext.id, ext.title,
                                                      ext.startsAtUtc, ext.endsAtUtc}));
    }
    const auto localOverlaps = findLocalOverlaps(req.startsAtUtc, req.endsAtUtc, id, now);
    if (!localOverlaps.isEmpty())
        return fail(error, formatConflictMessage(localOverlaps.first()));

    if (!req.refreshSnapshot &&
        existing.rulesMode != ScheduledProfiles::RulesMode::Replace &&
        req.rulesMode == ScheduledProfiles::RulesMode::Replace) {
        return fail(error, QStringLiteral("原快照未包含自动化规则，切换到“使用档案规则”需勾选重新抓取源档案快照"));
    }

    Entry updated = existing;
    updated.title = req.title.trimmed();
    updated.note = req.note;
    updated.startsAtUtc = req.startsAtUtc.toUTC();
    updated.endsAtUtc = req.endsAtUtc.toUTC();
    updated.timezone = req.timezone.trimmed().isEmpty() ? defaultTimezone() : req.timezone.trimmed();
    updated.rulesMode = req.rulesMode;
    updated.updatedAtUtc = now;

    const QString snapPath = snapshotPath(id);
    QByteArray oldSnapshot;
    bool replacedSnapshot = false;
    if (req.refreshSnapshot) {
        if (req.rulesMode == ScheduledProfiles::RulesMode::Replace) {
            const auto risks = ScheduledProfiles::classifyAutomationRisks(req.sourceProfile);
            if (!risks.isEmpty() && !req.riskConfirmed)
                return fail(error, QStringLiteral("所选档案包含高风险自动化或自定义音频动作，请确认后再保存"));
        }
        QByteArray newBytes;
        QString newSha;
        int newFormat = 1;
        if (!ScheduledProfiles::encodeLocalSnapshot(req.sourceProfile, req.rulesMode,
                                                    newBytes, newSha, newFormat, error)) {
            return false;
        }
        if (QFileInfo::exists(snapPath) && !readFileBytes(snapPath, oldSnapshot, error))
            return false;
        if (!ScheduledProfiles::atomicWriteFile(snapPath, newBytes, error))
            return false;
        replacedSnapshot = true;
        updated.sourceProfileId = req.sourceProfileId;
        updated.sourceProfileName = req.sourceProfileName.trimmed().isEmpty()
            ? req.sourceProfile.name : req.sourceProfileName.trimmed();
        updated.sha256 = newSha;
        updated.formatVersion = newFormat;
        updated.snapshotAvailable = true;
    }

    QList<Entry> next = entries_;
    next[idx] = updated;
    if (!saveManifest(next, error)) {
        if (replacedSnapshot && !oldSnapshot.isEmpty())
            ScheduledProfiles::atomicWriteFile(snapPath, oldSnapshot, nullptr);
        return false;
    }
    entries_ = std::move(next);
    emit changed();
    return true;
}

bool LocalScheduledProfiles::refreshSnapshot(const QString& id, const Profile& sourceProfile,
                                             const QString& sourceProfileName, bool riskConfirmed,
                                             QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先备份并重置：%1").arg(loadError_));
    const int idx = indexOf(id);
    if (idx < 0)
        return fail(error, QStringLiteral("未找到指定的定时档案"));
    const Entry existing = entries_.at(idx);
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    if (ScheduledProfiles::phaseForWindow(existing.status, existing.startsAtUtc, existing.endsAtUtc, now)
        != ScheduledProfiles::Phase::Upcoming) {
        return fail(error, QStringLiteral("仅待生效的定时档案支持更新快照"));
    }
    if (existing.rulesMode == ScheduledProfiles::RulesMode::Replace) {
        const auto risks = ScheduledProfiles::classifyAutomationRisks(sourceProfile);
        if (!risks.isEmpty() && !riskConfirmed)
            return fail(error, QStringLiteral("更新后的档案包含高风险自动化或自定义音频动作，请确认后再更新"));
    }
    QByteArray newBytes;
    QString newSha;
    int newFormat = 1;
    if (!ScheduledProfiles::encodeLocalSnapshot(sourceProfile, existing.rulesMode,
                                                newBytes, newSha, newFormat, error)) {
        return false;
    }
    const QString snapPath = snapshotPath(id);
    QByteArray oldSnapshot;
    if (QFileInfo::exists(snapPath) && !readFileBytes(snapPath, oldSnapshot, error))
        return false;
    if (!ScheduledProfiles::atomicWriteFile(snapPath, newBytes, error))
        return false;

    Entry updated = existing;
    updated.sourceProfileName = sourceProfileName.trimmed().isEmpty()
        ? sourceProfile.name : sourceProfileName.trimmed();
    updated.sha256 = newSha;
    updated.formatVersion = newFormat;
    updated.snapshotAvailable = true;
    updated.updatedAtUtc = now;

    QList<Entry> next = entries_;
    next[idx] = updated;
    if (!saveManifest(next, error)) {
        if (!oldSnapshot.isEmpty())
            ScheduledProfiles::atomicWriteFile(snapPath, oldSnapshot, nullptr);
        return false;
    }
    entries_ = std::move(next);
    emit changed();
    return true;
}

bool LocalScheduledProfiles::cancelEntry(const QString& id, const QString& reason,
                                         QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先备份并重置：%1").arg(loadError_));
    const int idx = indexOf(id);
    if (idx < 0)
        return fail(error, QStringLiteral("未找到指定的定时档案"));
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    Entry updated = entries_.at(idx);
    const auto phase = ScheduledProfiles::phaseForWindow(
        updated.status, updated.startsAtUtc, updated.endsAtUtc, now);
    if (phase != ScheduledProfiles::Phase::Upcoming && phase != ScheduledProfiles::Phase::Active)
        return fail(error, QStringLiteral("该定时档案已结束或已取消"));
    updated.status = ScheduledProfiles::EntryStatus::Canceled;
    updated.canceledAtUtc = now;
    updated.updatedAtUtc = now;
    updated.reason = reason.trimmed().isEmpty() ? QStringLiteral("已手动取消") : reason.trimmed();
    updated.snapshotAvailable = false;

    QList<Entry> next = entries_;
    next[idx] = updated;
    if (!saveManifest(next, error))
        return false;
    const QString snap = snapshotPath(id);
    if (!snap.isEmpty()) QFile::remove(snap);
    entries_ = std::move(next);
    emit changed();
    return true;
}

bool LocalScheduledProfiles::endNow(const QString& id, QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先备份并重置：%1").arg(loadError_));
    const int idx = indexOf(id);
    if (idx < 0)
        return fail(error, QStringLiteral("未找到指定的定时档案"));
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    Entry updated = entries_.at(idx);
    if (ScheduledProfiles::phaseForWindow(updated.status, updated.startsAtUtc, updated.endsAtUtc, now)
        != ScheduledProfiles::Phase::Active) {
        return fail(error, QStringLiteral("仅生效中的定时档案支持立即结束"));
    }
    if (ScheduledProfiles::formatUtc(now) <= ScheduledProfiles::formatUtc(updated.startsAtUtc)) {
        updated.status = ScheduledProfiles::EntryStatus::Canceled;
        updated.canceledAtUtc = now;
    } else {
        updated.endsAtUtc = now;
    }
    updated.revertedAtUtc = now;
    updated.updatedAtUtc = now;
    updated.reason = QStringLiteral("已提前手动结束");
    updated.snapshotAvailable = false;

    QList<Entry> next = entries_;
    next[idx] = updated;
    if (!saveManifest(next, error))
        return false;
    const QString snap = snapshotPath(id);
    if (!snap.isEmpty()) QFile::remove(snap);
    entries_ = std::move(next);
    emit changed();
    return true;
}

bool LocalScheduledProfiles::removeEntry(const QString& id, QString* error, const QDateTime& nowUtc)
{
    if (error) error->clear();
    if (corruptManifest_)
        return fail(error, QStringLiteral("定时档案清单已损坏，请先备份并重置：%1").arg(loadError_));
    const int idx = indexOf(id);
    if (idx < 0)
        return fail(error, QStringLiteral("未找到指定的定时档案"));
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    const auto phase = ScheduledProfiles::phaseForWindow(
        entries_.at(idx).status, entries_.at(idx).startsAtUtc, entries_.at(idx).endsAtUtc, now);
    if (phase == ScheduledProfiles::Phase::Upcoming || phase == ScheduledProfiles::Phase::Active)
        return fail(error, QStringLiteral("请先取消或结束该定时档案后再删除记录"));

    QList<Entry> next = entries_;
    next.removeAt(idx);
    if (!saveManifest(next, error))
        return false;
    const QString snap = snapshotPath(id);
    if (!snap.isEmpty()) QFile::remove(snap);
    entries_ = std::move(next);
    emit changed();
    return true;
}

std::optional<ScheduledProfiles::ActiveCandidate> LocalScheduledProfiles::activeCandidate(
    const QDateTime& nowUtc) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    const Entry* chosen = nullptr;
    for (const auto& entry : entries_) {
        if (entry.status != ScheduledProfiles::EntryStatus::Active) continue;
        if (!entry.snapshotAvailable) continue;
        if (entry.startsAtUtc <= now && now < entry.endsAtUtc) {
            if (!chosen || entry.startsAtUtc < chosen->startsAtUtc ||
                (entry.startsAtUtc == chosen->startsAtUtc && entry.id < chosen->id)) {
                chosen = &entry;
            }
        }
    }
    if (!chosen) return std::nullopt;
    return ScheduledProfiles::ActiveCandidate{
        ScheduledProfiles::Source::Local,
        chosen->id,
        chosen->title,
        chosen->sha256,
        chosen->startsAtUtc,
        chosen->endsAtUtc,
        chosen->rulesMode,
        chosen->formatVersion};
}

bool LocalScheduledProfiles::loadProfile(const QString& id, Profile& outProfile, QString* error) const
{
    const auto found = findEntry(id);
    if (!found) return fail(error, QStringLiteral("not_found"));
    const QString path = snapshotPath(id);
    if (path.isEmpty()) return fail(error, QStringLiteral("invalid_id"));
    QByteArray raw;
    if (!readFileBytes(path, raw, error))
        return fail(error, QStringLiteral("snapshot_missing"));
    return ScheduledProfiles::decodeSnapshot(
        raw, found->formatVersion, found->sha256, /*allowFileAudio=*/true, outProfile, error);
}

void LocalScheduledProfiles::markActivated(const QString& id, const QDateTime& nowUtc)
{
    if (corruptManifest_) return;
    const int idx = indexOf(id);
    if (idx < 0) return;
    if (entries_.at(idx).activatedAtUtc.isValid()) return;
    QList<Entry> next = entries_;
    next[idx].activatedAtUtc = nowUtc.toUTC();
    next[idx].updatedAtUtc = nowUtc.toUTC();
    QString err;
    if (!saveManifest(next, &err)) {
        qCWarning(lcLocalScheduled) << "Could not persist local schedule activation:" << err;
        return;
    }
    entries_ = std::move(next);
    emit changed();
}

void LocalScheduledProfiles::markReverted(const QString& id, const QDateTime& nowUtc)
{
    if (corruptManifest_) return;
    const int idx = indexOf(id);
    if (idx < 0) return;
    if (entries_.at(idx).revertedAtUtc.isValid()) return;
    QList<Entry> next = entries_;
    next[idx].revertedAtUtc = nowUtc.toUTC();
    next[idx].updatedAtUtc = nowUtc.toUTC();
    QString err;
    if (!saveManifest(next, &err)) {
        qCWarning(lcLocalScheduled) << "Could not persist local schedule revert:" << err;
        return;
    }
    entries_ = std::move(next);
    emit changed();
}

void LocalScheduledProfiles::markFailed(const QString& id, const QString& reason, const QDateTime& nowUtc)
{
    if (corruptManifest_) return;
    const int idx = indexOf(id);
    if (idx < 0) return;
    QList<Entry> next = entries_;
    next[idx].status = ScheduledProfiles::EntryStatus::Failed;
    next[idx].reason = reason.left(1000);
    next[idx].updatedAtUtc = nowUtc.toUTC();
    next[idx].snapshotAvailable = false;
    QString err;
    if (!saveManifest(next, &err)) {
        qCWarning(lcLocalScheduled) << "Could not persist local schedule failure:" << err;
        return;
    }
    const QString snap = snapshotPath(id);
    if (!snap.isEmpty()) QFile::remove(snap);
    entries_ = std::move(next);
    emit changed();
}

void LocalScheduledProfiles::pruneHistory(QList<Entry>& entries, const QDateTime& nowUtc,
                                          QStringList* removedSnapshots) const
{
    QList<int> historyIndices;
    for (int i = 0; i < entries.size(); ++i) {
        const auto phase = ScheduledProfiles::phaseForWindow(
            entries.at(i).status, entries.at(i).startsAtUtc, entries.at(i).endsAtUtc, nowUtc);
        if (phase == ScheduledProfiles::Phase::Ended || phase == ScheduledProfiles::Phase::Canceled)
            historyIndices.append(i);
    }
    if (historyIndices.size() <= ScheduledProfiles::kMaxHistoryEntries) return;
    std::sort(historyIndices.begin(), historyIndices.end(), [&entries](int a, int b) {
        const auto& ea = entries.at(a);
        const auto& eb = entries.at(b);
        if (ea.endsAtUtc != eb.endsAtUtc) return ea.endsAtUtc > eb.endsAtUtc;
        return ea.updatedAtUtc > eb.updatedAtUtc;
    });
    QSet<int> toRemove;
    for (int i = ScheduledProfiles::kMaxHistoryEntries; i < historyIndices.size(); ++i)
        toRemove.insert(historyIndices.at(i));
    QList<Entry> kept;
    kept.reserve(entries.size() - toRemove.size());
    for (int i = 0; i < entries.size(); ++i) {
        if (toRemove.contains(i)) {
            const QString snap = snapshotPath(entries.at(i).id);
            if (!snap.isEmpty()) {
                if (removedSnapshots) removedSnapshots->append(snap);
                else QFile::remove(snap);
            }
        } else {
            kept.append(entries.at(i));
        }
    }
    entries = std::move(kept);
}

void LocalScheduledProfiles::markMissedAndPruneSnapshots(
    const QDateTime& nowUtc, const QSet<QString>& overriddenIds, const QString& coveringCloudTitle)
{
    if (corruptManifest_) return;
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    QList<Entry> next = entries_;
    bool dirty = false;
    QStringList snapshotsToRemove;
    for (auto& entry : next) {
        if (entry.status == ScheduledProfiles::EntryStatus::Active && entry.endsAtUtc <= now) {
            if (!entry.activatedAtUtc.isValid()) {
                entry.status = ScheduledProfiles::EntryStatus::Missed;
                entry.reason = overriddenIds.contains(entry.id)
                    ? (coveringCloudTitle.isEmpty()
                           ? QStringLiteral("该时段被集控定时档案覆盖，未执行")
                           : QStringLiteral("该时段被集控定时档案「%1」覆盖，未执行").arg(coveringCloudTitle))
                    : QStringLiteral("计划时段已过，未在生效期间完成激活");
            } else if (!entry.revertedAtUtc.isValid()) {
                entry.revertedAtUtc = now;
            }
            entry.updatedAtUtc = now;
            if (entry.snapshotAvailable) {
                entry.snapshotAvailable = false;
                snapshotsToRemove.append(snapshotPath(entry.id));
            }
            dirty = true;
        } else if (entry.status != ScheduledProfiles::EntryStatus::Active && entry.snapshotAvailable) {
            entry.snapshotAvailable = false;
            snapshotsToRemove.append(snapshotPath(entry.id));
            dirty = true;
        }
    }
    const qsizetype beforeCount = next.size();
    pruneHistory(next, now, &snapshotsToRemove);
    if (next.size() != beforeCount) dirty = true;
    if (dirty) {
        QString err;
        if (!saveManifest(next, &err)) {
            qCWarning(lcLocalScheduled) << "Could not persist pruned local scheduled profiles:" << err;
            return;
        }
        for (const auto& path : snapshotsToRemove) {
            if (!path.isEmpty()) QFile::remove(path);
        }
        entries_ = std::move(next);
        emit changed();
    }
}

QList<QDateTime> LocalScheduledProfiles::nextBoundaryTimes(const QDateTime& nowUtc) const
{
    const QDateTime now = nowUtc.isValid() ? nowUtc.toUTC() : QDateTime::currentDateTimeUtc();
    QList<QDateTime> boundaries;
    for (const auto& entry : entries_) {
        if (entry.status != ScheduledProfiles::EntryStatus::Active) continue;
        if (entry.startsAtUtc > now) boundaries.append(entry.startsAtUtc);
        if (entry.endsAtUtc > now) boundaries.append(entry.endsAtUtc);
    }
    return boundaries;
}
