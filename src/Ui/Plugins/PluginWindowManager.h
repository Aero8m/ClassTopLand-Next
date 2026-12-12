#pragma once
#include "../../Core/Plugins/PluginManager.h"
class QScreen;
class PluginWindow;
class PluginUiHost;
class PluginWindowManager final : public QObject
{
    Q_OBJECT
  public:
    PluginWindowManager(PluginManager *manager, PluginUiHost *host);
    ~PluginWindowManager() override;
    PluginWindow *window(const QString &key) const;
    QJsonArray instances(const QString &plugin = {}) const;
    void setSuppressed(bool value);
    bool suppressed() const { return suppressed_; }
    void popup(QWidget *parent, const QPoint &position, const QString &plugin = {});
    void manage(const QString &key, const QString &operation);
    void reveal(const QString &key);
    void clear(const QString &plugin = {});
  signals:
    void changed();

  private:
    using Completion = PluginManager::Completion;
    struct Entry
    {
        PluginWindow *widget;
        QString plugin, id;
        quint64 generation;
        quint64 used;
    };
    void request(const QString &plugin, const QString &op, const QJsonObject &args, Completion reply);
    void open(const QString &plugin, bool dynamic, const QJsonObject &args, Completion reply);
    void closeWindows(const QStringList &keys, bool destroy, Completion reply);
    void watchScreen(QScreen *screen);
    void screensChanged();
    void release(const QString &key);
    void send(const QString &key, const QString &name, const QJsonValue &value = {});
    PluginManager *manager_;
    PluginUiHost *host_;
    QMap<QString, Entry> entries_;
    quint64 serial_ = 0;
    bool suppressed_ = false;
};
