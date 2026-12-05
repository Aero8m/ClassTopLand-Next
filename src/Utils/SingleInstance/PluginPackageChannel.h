#pragma once

#include <QLocalServer>
#include <functional>

class PluginPackageChannel final : public QLocalServer
{
public:
    using Receive = std::function<QString(const QString &)>;
    PluginPackageChannel(const QString &dataDirectory, Receive receive);
    bool start();
    static QString forward(const QString &dataDirectory, const QString &path);

private:
    QString name_;
};
