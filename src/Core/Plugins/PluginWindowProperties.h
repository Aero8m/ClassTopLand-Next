#pragma once
#include <QJsonObject>
#include <QRect>

namespace PluginWindowProperties
{
QJsonObject catalog();
QString validate(const QJsonObject &properties, const QString &package);
QJsonObject geometry(const QRect &rect);
}
