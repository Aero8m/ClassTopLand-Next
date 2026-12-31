#pragma once

#include "CloudApi.h"

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QSet>
#include <QString>
#include <QTimer>
#include <functional>

struct RemoteReminderPayload
{
    QString deliveryId;
    QString reminderId;
    QString title;
    QString message;
    QString ttsText;
    QString displayMode;
    int durationSeconds = 8;
    bool soundEnabled = false;
    QString sound = QStringLiteral("bell");
    int soundVolume = 80;
    bool ttsEnabled = false;
    int ttsVolume = 80;
    bool edgeEnabled = true;
    QString edgeVoice = QStringLiteral("zh-CN-XiaoxiaoNeural");
    QString voice;
    double rate = 0.0;
    double pitch = 0.0;
    QDateTime expiresAtUtc;
};

class CloudRemoteReminder final : public QObject
{
    Q_OBJECT
public:
    explicit CloudRemoteReminder(QObject* parent = nullptr);
    ~CloudRemoteReminder() override;

    void configure(const QString& origin, const QByteArray& bearer);
    void stop(bool clearPending = false);
    void reportResult(const QString& deliveryId, const QString& status, const QString& reason = {});

signals:
    void reminderReceived(const RemoteReminderPayload& payload);
    void unauthorized();

private:
    struct ReceiptItem
    {
        quint64 seq = 0;
        QString deliveryId;
        QString status;
        QString reason;
    };

    void schedulePoll(int delayMs);
    void tick();
    void flushNextReceipt(std::function<void()> done);
    void doPoll();
    bool rememberSeen(const QString& deliveryId);

    CloudApi api_;
    QTimer timer_;
    QString origin_;
    QByteArray bearer_;
    bool active_ = false;
    bool polling_ = false;
    int backoffMs_ = 5000;
    int nextPollMs_ = 7000;
    quint64 epoch_ = 0;
    QList<QString> seenOrder_;
    QSet<QString> seenIds_;
    QList<ReceiptItem> pendingReceipts_;
    quint64 nextReceiptSeq_ = 1;
};
