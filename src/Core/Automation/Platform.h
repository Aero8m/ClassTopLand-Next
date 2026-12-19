#pragma once
#include <QHash>
#include <QSet>
#include <QString>

namespace Automation
{
struct Processes {
    QSet<QString> running, fullscreen;
    bool valid = false;
};
Processes processes();
bool systemAction(const QString& type, const QString& argument);
} // namespace Automation
