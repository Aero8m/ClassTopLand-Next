#pragma once

#include "../Model/Profile.h"

#include <QByteArray>
#include <QDateTime>
#include <QJsonArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace ScheduledProfiles {

inline constexpr int kMinDurationSeconds = 60;
inline constexpr int kMaxDurationSeconds = 30 * 86400;
inline constexpr int kMaxActiveEntries = 50;
inline constexpr int kMaxHistoryEntries = 50;
inline constexpr int kMaxTitleLength = 100;
inline constexpr int kMaxNoteLength = 500;

enum class Source {
    Local,
    Cloud
};

enum class RulesMode {
    Clear,
    Replace,
    Preserve
};

enum class EntryStatus {
    Active,
    Canceled,
    Missed,
    Failed
};

enum class Phase {
    Upcoming,
    Active,
    Ended,
    Canceled
};

struct ExternalWindow {
    Source source = Source::Cloud;
    QString id;
    QString title;
    QDateTime startsAtUtc;
    QDateTime endsAtUtc;
    bool cached = true;
};

struct WindowOverlap {
    Source source = Source::Local;
    QString id;
    QString title;
    QDateTime startsAtUtc;
    QDateTime endsAtUtc;
};

struct RiskItem {
    QString ruleName;
    QStringList actions;
    bool hasFileAudio = false;
};

struct ActiveCandidate {
    Source source = Source::Local;
    QString id;
    QString title;
    QString sha256;
    QDateTime startsAtUtc;
    QDateTime endsAtUtc;
    RulesMode rulesMode = RulesMode::Clear;
    int formatVersion = 1;
};

bool validScheduleId(const QString& id);
QString newScheduleId();
QString sha256Hex(const QByteArray& bytes);
QDateTime parseUtc(const QString& text);
QString formatUtc(const QDateTime& value);
bool atomicWriteFile(const QString& path, const QByteArray& contents, QString* error = nullptr);

QString rulesModeToString(RulesMode mode);
RulesMode rulesModeFromString(const QString& text, bool* ok = nullptr);
QString rulesModeDisplayName(RulesMode mode);

QString statusToString(EntryStatus status);
EntryStatus statusFromString(const QString& text, bool* ok = nullptr);

Phase phaseForWindow(EntryStatus status, const QDateTime& startsAtUtc,
                     const QDateTime& endsAtUtc, const QDateTime& nowUtc);

bool overlaps(const QDateTime& startsA, const QDateTime& endsA,
              const QDateTime& startsB, const QDateTime& endsB);

bool validateWindow(const QDateTime& startsAtUtc, const QDateTime& endsAtUtc,
                    const QDateTime& nowUtc, QString* error = nullptr);

bool containsFileAudio(const QJsonArray& steps);
QString actionDisplayName(const QString& actionType);
QList<RiskItem> classifyAutomationRisks(const Profile& profile);
QByteArray rulesSignature(const QList<ReminderRule>& rules);

void applyRulesMode(Profile& target, RulesMode mode, const Profile& baseline);

bool decodeSnapshot(const QByteArray& raw, int formatVersion, const QString& expectedSha256,
                    bool allowFileAudio, Profile& outProfile, QString* error = nullptr);

bool encodeLocalSnapshot(const Profile& source, RulesMode mode,
                         QByteArray& outBytes, QString& outSha256,
                         int& outFormatVersion, QString* error = nullptr);

} // namespace ScheduledProfiles
