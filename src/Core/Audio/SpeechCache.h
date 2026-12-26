#pragma once

#include "EdgeSpeech.h"
#include <QHash>
#include <QSet>
#include <QTimer>
#include <functional>

class CourseRefreshService;

class SpeechCache final : public QObject
{
    Q_OBJECT
public:
    explicit SpeechCache(const QString& dataDirectory, CourseRefreshService* courses, QObject* parent);
    using Completion = std::function<void(QByteArray, QString, bool)>;
    QByteArray lookup(const SpeechRequest& request, bool ignoreLocalSetting = false);
    void fetch(const QString& owner, const SpeechRequest& request, Completion done,
               int timeoutMs = 3000, bool ignoreLocalSetting = false);
    void cancel(const QString& owner);
    bool pending(const QString& owner) const { return active_.contains(owner); }
    QString status() const;
    void refill();
    void clear();

signals:
    void changed();

private:
    struct Job { EdgeSpeech* client = nullptr; Completion done; bool ignoreLocalSetting = false; };
    void refresh();
    void next();
    void retry();
    void stopAll(bool includeRemote = false);
    QByteArray read(const QString& path, const QString& key) const;
    bool save(const QString& key, const QByteArray& data, bool course);
    QString path(const QString& key, bool course) const;
    void updateUsage();

    QString directory_;
    CourseRefreshService* courses_;
    QTimer debounce_, pump_;
    QHash<QString, Job> active_;
    QHash<QString, SpeechRequest> wanted_;
    QStringList order_;
    QSet<QString> ready_;
    qsizetype scan_ = 0;
    QString error_;
    qint64 bytes_ = 0;
    int backoff_ = 15000;
    bool paused_ = false;
    QString voice_;
};
