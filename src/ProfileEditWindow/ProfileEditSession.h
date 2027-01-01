#pragma once

#include "../Core/Model/Profile.h"
#include <QObject>
#include "../Core/ProfileValidation/ProfileValidation.h"
#include <QStringList>
#include <QHash>

class ProfileEditSession final : public QObject
{
    Q_OBJECT
public:
    using Page = ProfileValidation::Page;
    using ValidationError = ProfileValidation::ValidationError;

    explicit ProfileEditSession(QObject* parent = nullptr);
    const Profile& draft() const { return draft_; }
    Profile& edit() { return draft_; }
    bool isDirty() const { return dirty_; }
    quint64 resetRevision() const { return resetRevision_; }
    void notifyChanged();
    void reset(const Profile& profile);
    void markSaved();
    void discard();
    // Apply a separately persisted tray selection without resetting draft edits.
    void syncActiveWeekSchedule(const QString& id);
    void syncDateOverrides(const QList<DateScheduleOverride>& records);
    void syncReminderRules(const QList<ReminderRule>& rules);
    struct BuiltTimeLineCandidate
    {
        QString suggestedName;
        QList<TimeLinePoint> timePoints;
        QStringList sources;
        bool existsInDraft = false;
        QString existingName;
    };

    struct TimeLineBuildResult
    {
        QList<BuiltTimeLineCandidate> candidates;
        QStringList skippedDays;
        int emptyDayCount = 0;
    };

    bool updateSubject(int index, const Subject& subject, QString* error = nullptr);
    bool removeSubject(int index, QString* error = nullptr);
    bool replaceTimePoints(int lineIndex, const QList<TimeLinePoint>& points, QString* error = nullptr);
    static bool validateTimePoints(const QList<TimeLinePoint>& points, QString* error = nullptr);
    static bool equivalentTimePoints(const QList<TimeLinePoint>& a, const QList<TimeLinePoint>& b);
    static QString suggestUniqueTimeLineName(const QList<TimeLine>& existing, const QString& baseName);
    static bool suggestDuplicatedPoint(const QList<TimeLinePoint>& points, int sourceIndex,
                                       TimeLinePoint* out, QString* error = nullptr);
    static TimeLineBuildResult previewTimeLinesFromSchedules(const Profile& profile, int weekIndex = -1);
    bool duplicateTimeLine(int sourceIndex, const QString& newName, QString* error = nullptr);
    bool applyBuiltTimeLines(const QList<TimeLine>& lines, bool replaceAll, QString* error = nullptr);
    bool applyTimeLine(int weekIndex, int weekday, int lineIndex, QString* error = nullptr);
    static ValidationError validate(const Profile& profile);
    ValidationError validateForSave() const;
    QList<QDate> mismatchedOverrides() const;
    QStringList warnings() const;

signals:
    void changed();
    void draftReset();

private:
    Profile draft_;
    Profile saved_;
    bool dirty_ = false;
    quint64 resetRevision_ = 0;
    QHash<QString, QString> subjectRenames_;
};
