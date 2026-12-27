#include "ScheduledProfileTypes.h"

#include "../Model/Automation.h"
#include "../ProfileManager/ProfileExchange.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QUuid>

#include <algorithm>

namespace ScheduledProfiles {
namespace {

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

bool isSafeAction(const QString& type)
{
    static const QSet<QString> safe{
        QStringLiteral("notify"), QStringLiteral("beep"), QStringLiteral("speech"),
        QStringLiteral("set"), QStringLiteral("wait"), QStringLiteral("if"),
        QStringLiteral("loop"), QStringLiteral("stop"), QStringLiteral("barOn"),
        QStringLiteral("barOff"), QStringLiteral("timerOn"), QStringLiteral("timerOff")};
    return safe.contains(type);
}

void scanRisks(const QJsonArray& nodes, bool test, QSet<QString>& found, bool& hasAudio)
{
    for (const auto& item : nodes) {
        if (!item.isObject()) continue;
        const QJsonObject node = item.toObject();
        const QString type = node.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("plugin")) {
            found.insert(type);
        } else if (!test && !isSafeAction(type)) {
            found.insert(type);
            if (type == QStringLiteral("audio")) hasAudio = true;
        }
        if (type == QStringLiteral("if") || type == QStringLiteral("all") ||
            type == QStringLiteral("any") || type == QStringLiteral("not")) {
            scanRisks(node.value(QStringLiteral("tests")).toArray(), true, found, hasAudio);
        }
        if (type == QStringLiteral("if") || type == QStringLiteral("loop")) {
            scanRisks(node.value(QStringLiteral("steps")).toArray(), false, found, hasAudio);
        }
        if (type == QStringLiteral("if")) {
            scanRisks(node.value(QStringLiteral("else")).toArray(), false, found, hasAudio);
        }
    }
}

} // namespace

bool validScheduleId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    return pattern.match(id).hasMatch();
}

QString newScheduleId()
{
    return QUuid::createUuid().toString(QUuid::Id128).toLower();
}

QString sha256Hex(const QByteArray& bytes)
{
    return QString::fromLatin1(
        QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex());
}

QDateTime parseUtc(const QString& text)
{
    if (text.isEmpty()) return {};
    const QDateTime parsed = QDateTime::fromString(text, Qt::ISODate);
    return parsed.isValid() ? parsed.toUTC() : QDateTime{};
}

QString formatUtc(const QDateTime& value)
{
    return value.isValid() ? value.toUTC().toString(Qt::ISODate) : QString();
}

bool atomicWriteFile(const QString& path, const QByteArray& contents, QString* error)
{
    if (!QDir().mkpath(QFileInfo(path).absolutePath()))
        return fail(error, QStringLiteral("无法创建定时档案目录"));
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return fail(error, file.errorString());
    if (file.write(contents) != contents.size())
        return fail(error, file.errorString());
    if (!file.commit())
        return fail(error, file.errorString());
    return true;
}

QString rulesModeToString(RulesMode mode)
{
    switch (mode) {
    case RulesMode::Clear: return QStringLiteral("clear");
    case RulesMode::Replace: return QStringLiteral("replace");
    case RulesMode::Preserve: return QStringLiteral("preserve");
    }
    return QStringLiteral("clear");
}

RulesMode rulesModeFromString(const QString& text, bool* ok)
{
    if (ok) *ok = true;
    if (text == QStringLiteral("clear")) return RulesMode::Clear;
    if (text == QStringLiteral("replace")) return RulesMode::Replace;
    if (text == QStringLiteral("preserve")) return RulesMode::Preserve;
    if (ok) *ok = false;
    return RulesMode::Clear;
}

QString rulesModeDisplayName(RulesMode mode)
{
    switch (mode) {
    case RulesMode::Clear: return QStringLiteral("清空规则");
    case RulesMode::Replace: return QStringLiteral("使用档案规则");
    case RulesMode::Preserve: return QStringLiteral("保留日常规则");
    }
    return QStringLiteral("清空规则");
}

QString statusToString(EntryStatus status)
{
    switch (status) {
    case EntryStatus::Active: return QStringLiteral("active");
    case EntryStatus::Canceled: return QStringLiteral("canceled");
    case EntryStatus::Missed: return QStringLiteral("missed");
    case EntryStatus::Failed: return QStringLiteral("failed");
    }
    return QStringLiteral("active");
}

EntryStatus statusFromString(const QString& text, bool* ok)
{
    if (ok) *ok = true;
    if (text == QStringLiteral("active")) return EntryStatus::Active;
    if (text == QStringLiteral("canceled")) return EntryStatus::Canceled;
    if (text == QStringLiteral("missed")) return EntryStatus::Missed;
    if (text == QStringLiteral("failed")) return EntryStatus::Failed;
    if (ok) *ok = false;
    return EntryStatus::Active;
}

Phase phaseForWindow(EntryStatus status, const QDateTime& startsAtUtc,
                     const QDateTime& endsAtUtc, const QDateTime& nowUtc)
{
    if (status == EntryStatus::Canceled) return Phase::Canceled;
    if (status == EntryStatus::Missed || status == EntryStatus::Failed) return Phase::Ended;
    if (!startsAtUtc.isValid() || !endsAtUtc.isValid() || !nowUtc.isValid()) return Phase::Ended;
    const QDateTime now = nowUtc.toUTC();
    if (now < startsAtUtc.toUTC()) return Phase::Upcoming;
    if (now < endsAtUtc.toUTC()) return Phase::Active;
    return Phase::Ended;
}

bool overlaps(const QDateTime& startsA, const QDateTime& endsA,
              const QDateTime& startsB, const QDateTime& endsB)
{
    if (!startsA.isValid() || !endsA.isValid() || !startsB.isValid() || !endsB.isValid())
        return false;
    return startsA.toUTC() < endsB.toUTC() && endsA.toUTC() > startsB.toUTC();
}

bool validateWindow(const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
                    const QDateTime& nowUtc, QString* error)
{
    if (!startsAtUtc.isValid() || !endsAtUtc.isValid())
        return fail(error, QStringLiteral("请填写有效的开始与结束时间"));
    const QDateTime start = startsAtUtc.toUTC();
    const QDateTime end = endsAtUtc.toUTC();
    if (end <= start)
        return fail(error, QStringLiteral("结束时间必须晚于开始时间"));
    const qint64 duration = start.secsTo(end);
    if (duration < kMinDurationSeconds || duration > kMaxDurationSeconds)
        return fail(error, QStringLiteral("定时生效时长须在 1 分钟至 30 天之间"));
    if (nowUtc.isValid() && end <= nowUtc.toUTC())
        return fail(error, QStringLiteral("结束时间必须晚于当前时间"));
    return true;
}

bool containsFileAudio(const QJsonArray& steps)
{
    for (const auto& item : steps) {
        if (!item.isObject()) continue;
        const QJsonObject node = item.toObject();
        const QString type = node.value(QStringLiteral("type")).toString();
        if (type == QStringLiteral("audio")) return true;
        if ((type == QStringLiteral("if") || type == QStringLiteral("loop")) &&
            containsFileAudio(node.value(QStringLiteral("steps")).toArray()))
            return true;
        if (type == QStringLiteral("if") &&
            containsFileAudio(node.value(QStringLiteral("else")).toArray()))
            return true;
    }
    return false;
}

QString actionDisplayName(const QString& actionType)
{
    if (actionType == QStringLiteral("plugin")) return QStringLiteral("插件动作/触发器");
    return Automation::label(Automation::actions(), actionType);
}

QList<RiskItem> classifyAutomationRisks(const Profile& profile)
{
    QList<RiskItem> result;
    for (const auto& rule : profile.reminderRules) {
        if (!rule.enabled) continue;
        const QJsonObject flow = Automation::flow(rule);
        QSet<QString> found;
        bool hasAudio = false;
        if (flow.value(QStringLiteral("event")).toString() == QStringLiteral("plugin"))
            found.insert(QStringLiteral("plugin"));
        scanRisks(flow.value(QStringLiteral("steps")).toArray(), false, found, hasAudio);
        if (found.isEmpty()) continue;
        QStringList actions = found.values();
        std::sort(actions.begin(), actions.end());
        result.append(RiskItem{rule.name.isEmpty() ? QStringLiteral("未命名规则") : rule.name,
                               std::move(actions), hasAudio});
    }
    return result;
}

QByteArray rulesSignature(const QList<ReminderRule>& rules)
{
    const QJsonArray array = Reminders::toJson(rules);
    return QCryptographicHash::hash(
               QJsonDocument(array).toJson(QJsonDocument::Compact),
               QCryptographicHash::Sha256)
        .toHex();
}

void applyRulesMode(Profile& target, RulesMode mode, const Profile& baseline)
{
    switch (mode) {
    case RulesMode::Clear:
        target.reminderRules.clear();
        break;
    case RulesMode::Preserve:
        target.reminderRules = baseline.reminderRules;
        break;
    case RulesMode::Replace:
        break;
    }
}

bool decodeSnapshot(const QByteArray& raw, int formatVersion, const QString& expectedSha256,
                    bool allowFileAudio, Profile& outProfile, QString* error)
{
    if (sha256Hex(raw) != expectedSha256)
        return fail(error, QStringLiteral("checksum_mismatch"));
    if (formatVersion != 1 && formatVersion != 3)
        return fail(error, QStringLiteral("unsupported_format"));
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(raw, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(error, QStringLiteral("validation_failed"));
    QJsonObject root = doc.object();
    if (root.value(QStringLiteral("version")) != QJsonValue(formatVersion))
        return fail(error, QStringLiteral("validation_failed"));
    root.insert(QStringLiteral("version"), 1);
    const QByteArray nativeBytes = QJsonDocument(root).toJson(QJsonDocument::Compact);
    QStringList warnings;
    Profile decoded;
    if (!ProfileExchange::decode(nativeBytes, ProfileExchange::Format::NativeJson,
                                 decoded, &warnings, error)) {
        return false;
    }
    if (!allowFileAudio) {
        for (const auto& rule : decoded.reminderRules) {
            if (containsFileAudio(rule.automation.value(QStringLiteral("steps")).toArray()))
                return fail(error, QStringLiteral("集控不支持下发自定义音频动作"));
        }
    }
    if (!ProfileExchange::validateTransfer(decoded, error))
        return false;
    outProfile = std::move(decoded);
    return true;
}

bool encodeLocalSnapshot(const Profile& source, RulesMode mode,
                         QByteArray& outBytes, QString& outSha256,
                         int& outFormatVersion, QString* error)
{
    Profile candidate = source;
    if (mode != RulesMode::Replace) {
        candidate.reminderRules.clear();
    } else {
        for (auto& rule : candidate.reminderRules) {
            if (rule.automation.isEmpty())
                rule.automation = Automation::flow(rule);
        }
    }
    if (!candidate.activeWeekScheduleId.isEmpty()) {
        const bool exists = std::any_of(
            candidate.schedules.cbegin(), candidate.schedules.cend(),
            [&](const WeekSchedule& w) { return w.id == candidate.activeWeekScheduleId; });
        if (!exists) candidate.activeWeekScheduleId.clear();
    }
    if (!ProfileExchange::validateTransfer(candidate, error))
        return false;
    QByteArray serialized;
    if (!ProfileExchange::serialize(candidate, ProfileExchange::Format::NativeJson,
                                    serialized, nullptr, error)) {
        return false;
    }
    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(serialized, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject())
        return fail(error, QStringLiteral("快照序列化结果无效"));
    outFormatVersion = doc.object().value(QStringLiteral("version")).toInt(1);
    outBytes = doc.toJson(QJsonDocument::Compact);
    outSha256 = sha256Hex(outBytes);
    return true;
}

} // namespace ScheduledProfiles
