#pragma once
#include <ElaWindow.h>
#include <ElaWidgetToolsDef.h>
#include <QMap>
#include <QPointer>
#include <QJsonObject>
#include <functional>
#include <optional>
class QDragEnterEvent;
class QDropEvent;
class PluginManager;
class PluginUiHost;
class PluginMainPage;
class PluginMarketPage;
class CloudSyncService;
class PluginCenterWindow final : public ElaWindow
{
    Q_OBJECT
  public:
    PluginCenterWindow(PluginManager *manager, PluginUiHost *ui, QWidget *parent = nullptr,
                       CloudSyncService *cloud = nullptr);
    bool navigate(const QString &plugin, const QString &page, const QString &componentInstance = {},
                  QString *error = nullptr);
    using InstallGuard = std::function<QString(const QString &)>;
    using InstallCompletion = std::function<void(const QJsonObject &, const QString &)>;
    QString queuePackage(const QString &path, InstallGuard guard = {}, InstallCompletion completion = {});
    bool installingPackage() const { return installingPackage_; }

  protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

  private:
    struct PackageIdentity
    {
        QString id;
        QString version;
    };
    QString queueInstall(const QString &path, InstallGuard guard, InstallCompletion completion,
                         std::optional<PackageIdentity> expected);
    void installPackage(const QString &path, const InstallGuard &guard, InstallCompletion completion,
                        const std::optional<PackageIdentity> &expected);
    void refresh();
    bool select(const QString &key, QString *error = nullptr);
    PluginMainPage *ensurePlugin(const QString &plugin);
    PluginManager *manager_;
    PluginUiHost *ui_;
    QWidget *management_;
    PluginMarketPage *market_ = nullptr;
    CloudSyncService *cloud_;
    QMap<QString, QWidget *> navigationPages_;
    QMap<QString, PluginMainPage *> plugins_;
    QMap<QString, ElaIconType::IconName> pageSidebarIcons_;
    QString currentKey_ = QStringLiteral("management");
    bool closing_ = false, approved_ = false;
    bool installingPackage_ = false;
};
