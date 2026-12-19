#pragma once

#include <QObject>
#include <QString>

class QWebSocket;
class QNetworkAccessManager;
class QNetworkReply;

struct SpeechRequest {
    QString text, voice;
    double rate = 0, pitch = 0;
    QString key() const;
};

// One utterance per connection. The caller owns the job and may cancel it at any time.
class EdgeSpeech final : public QObject
{
    Q_OBJECT
public:
    explicit EdgeSpeech(QObject* parent);
    void start(const SpeechRequest& request, int timeoutMs);
    void cancel();
signals:
    void completed(QByteArray audio, QString error);
private:
    void openSocket();
    void recoverClock();
    void discardSocket();
    void decode();
    void finish(const QString& error = {});
    SpeechRequest request_;
    QWebSocket* socket_ = nullptr;
    QNetworkAccessManager* network_ = nullptr;
    QNetworkReply* clockReply_ = nullptr;
    QByteArray audio_;
    QString attemptedToken_;
    bool connected_ = false;
    bool clockRecoveryStarted_ = false;
    bool ended_ = false;
    bool done_ = false;
    bool decoded_ = false;
};
