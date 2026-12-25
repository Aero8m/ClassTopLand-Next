#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QQueue>
#include <QString>
#include <QTimer>
#include <QVector>

class QLabel;
class QWidget;

class FullscreenReminderOverlay final : public QObject
{
    Q_OBJECT
public:
    explicit FullscreenReminderOverlay(QObject* parent = nullptr);
    ~FullscreenReminderOverlay() override;

    void showReminder(const QString& deliveryId, const QString& title, const QString& message, int durationMs);
    void clearAll();

signals:
    void dismissed(const QString& deliveryId, bool manual);

private:
    struct Item
    {
        QString deliveryId;
        QString title;
        QString message;
        int durationMs = 15000;
    };

    struct ScreenRefs
    {
        QPointer<QWidget> window;
        QPointer<QWidget> progressBar;
        QPointer<QLabel> countdownLabel;
        QPointer<QLabel> clockLabel;
        QPointer<QLabel> queueLabel;
    };

    void showNext();
    void closeCurrent(bool manual);
    void onTick();
    void updateCountdownLabels();
    void updateClockLabels();
    void updateQueueBadges();
    void destroyWindows();

    QQueue<Item> queue_;
    Item current_;
    bool showing_ = false;
    int remainingSeconds_ = 0;
    int lastClockMinute_ = -1;
    QElapsedTimer elapsed_;
    QTimer tickTimer_;
    QVector<ScreenRefs> screens_;
};
