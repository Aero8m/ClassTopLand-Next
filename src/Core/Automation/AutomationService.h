#pragma once
#include "../CourseRefreshService/CourseRefreshService.h"
#include "../Model/Automation.h"
#include <QAbstractNativeEventFilter>
#include <QNetworkAccessManager>
#include <functional>

class PluginActionRegistry;
class QWidget;
class AutomationRun;

class AutomationService final : public QObject, public QAbstractNativeEventFilter
{
    Q_OBJECT
public:
    AutomationService(CourseRefreshService* courses, PluginActionRegistry* plugins, QWidget* window);
    ~AutomationService() override;
    void start(bool switched);
    void shutdown(bool switching, std::function<void()> done);
    void manual(const QString& id);
    bool runPublished(const QJsonObject& expected, std::function<void(bool)> done);
    QJsonArray options() const;
    bool nativeEventFilter(const QByteArray&, void*, qintptr*) override;
signals:
    void reminder(const QString& id, const QString& message, int seconds);
    void applicationAction(const QString& type, const QString& arg);
    void status(const QString& message);

private:
    friend class AutomationRun;
    void reload();
    void tick();
    void eventRules(const QString& type);
    void launch(const ReminderRule& rule, int index = -1);
    void cancel();
    void finish(AutomationRun* run);
    void completeExit();
    void monitor();
    void shortcuts(bool install);
    void poll(const ReminderRule& rule);
    void report(const QString& message);
    CourseRefreshService* courses_;
    PluginActionRegistry* plugins_;
    QWidget* window_;
    QNetworkAccessManager network_;
    QTimer timer_;
    QDateTime previous_;
    QList<ReminderRule> rules_;
    QHash<QString, AutomationRun*> runs_;
    QHash<QString, qint64> next_;
    QHash<QString, bool> last_;
    QDate deliveryDate_;
    QSet<QString> delivered_;
    QSet<QString> polling_;
    QHash<int, QString> shortcuts_;
    QObject* epoch_ = nullptr;
    std::function<void()> done_;
    bool exiting_ = false, asleep_ = false;
    qint64 scan_ = 0;
};
