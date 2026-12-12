#pragma once
#include "PluginManifest.h"

// One registry per runtime generation. Only published records are visible in the tray.
class PluginQuickPanelRegistry
{
  public:
    static QString validate(const Plugins::Manifest &manifest, const QJsonObject &button);
    void reset(const Plugins::Manifest &manifest);
    QString change(const Plugins::Manifest &manifest, const QString &operation, const QJsonObject &args);
    QString registrationError() const;
    QJsonObject find(const QString &id) const;
    QJsonArray buttons() const { return buttons_; }

  private:
    QJsonArray buttons_;
    QStringList pending_;
};
