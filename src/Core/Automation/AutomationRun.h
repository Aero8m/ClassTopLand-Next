#pragma once
#include "AutomationService.h"
#include <QPointer>
#include <QPair>

class QProcess;

class AutomationRun final : public QObject
{
public:
    AutomationRun(AutomationService* owner, const ReminderRule& rule, int index);
    void step();
    void runBeforeSleep();
    void cancel();
    const QString id;
    std::function<void(bool)> completed;
    bool successful = false;
    bool actionFailed = false;

private:
    using Decision = std::function<void(bool)>;
    struct Block {
        QJsonArray nodes;
        int index = 0;
        int times = 1;
    };
    QString expand(const QString& text) const;
    void test(QJsonObject node, Decision done);
    void group(QJsonArray tests, int index, bool all, Decision done);
    void plugin(const QJsonObject& node, std::function<void(QJsonValue)> done, bool condition = false);
    void result(bool ok, const QString& value = {}, int code = 0);
    void process(const QString& program, const QStringList& args, const QString& input = {},
                 const QList<QPair<QString, QString>>& envVars = {});
    void request(const QString& url, const QString& headers, const QByteArray& body, bool post);
    void later(int ms = 0);
    AutomationService* owner_;
    QString name_, save_;
    QList<Block> stack_;
    QHash<QString, QString> vars_;
    QList<QPointer<QProcess>> processes_;
    int budget_ = 4096;
    bool canceled_ = false;
    bool beforeSleep_ = false;
    std::function<void()> continuation_;
};
