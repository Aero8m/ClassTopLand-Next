#pragma once

#include "../Model/ReminderConfig.h"
#include <QObject>
#include <QVoice>
#include <functional>

class SpeechCache;
class CourseRefreshService;
class QMediaPlayer;
class QTextToSpeech;

class AudioService final : public QObject
{
    Q_OBJECT
public:
    explicit AudioService(QObject* parent = nullptr);
    void initializeCache(const QString& directory, CourseRefreshService* courses);
    SpeechCache* cache() const { return cache_; }
    struct Clip {
        QString file;
        QByteArray data;
        QString text, voice, locale;
        QString strategy;
        int volume = 80;
        double rate = 0, pitch = 0;
    };
    using Completion = std::function<void(const QString& error, bool canceled)>;
    static QString builtin(const QString& name);
    static QList<QVoice> voices();
    void reminder(const QString& key, const ReminderAudio& settings, int index, const QString& text);
    void invalidate(const QStringList& keys);
    void playPlugin(const QString& owner, Clip clip, Completion done);
    void stopPlugin(const QString& owner);
    QString state(const QString& owner) const;
    void stopPreview();

signals:
    void previewFailed(const QString& message);

private:
    struct Job {
        QString owner, key; // Empty owner denotes a reminder. Empty key denotes a preview.
        Clip clip;
        Completion done;
    };
    void pump();
    void finish(const QString& error = {}, bool canceled = false);
    void cancel(const std::function<bool(const Job&)>& matches);
    SpeechCache* cache_ = nullptr;
    QList<Job> queue_;
    QMediaPlayer* player_ = nullptr;
    QTextToSpeech* speech_ = nullptr;
    quint64 serial_ = 0;
    bool active_ = false;
};
