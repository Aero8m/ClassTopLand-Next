#pragma once
#include "ReminderConfig.h"
#include <QHash>
#include <QStringList>

namespace Automation
{
struct Option {
    QString id, label;
    QStringList fields;
};
const QList<Option>& events();
const QList<Option>& actions();
const QList<Option>& conditions();
QString label(const QList<Option>& options, const QString& id);
QJsonObject flow(const ReminderRule& rule);
bool validate(const QJsonObject& flow, QString* error);
void rename(QJsonObject& flow, const QHash<QString, QString>& names);
} // namespace Automation
