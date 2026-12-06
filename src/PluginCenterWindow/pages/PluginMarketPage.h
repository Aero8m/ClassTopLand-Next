#pragma once

#include "../../Core/CloudSync/CloudApi.h"
#include <ElaScrollPage.h>
#include <ElaWidgetToolsDef.h>
#include <QHash>
#include <QImage>
#include <QList>
#include <QSet>
#include <functional>
#include <memory>

class CurlTransfer;
class ElaComboBox;
class ElaInteractiveCard;
class ElaLineEdit;
class ElaProgressBar;
class ElaPushButton;
class ElaScrollArea;
class ElaScrollPageArea;
class ElaText;
class PluginIconCard;
class QGridLayout;
class QJsonObject;
class QTemporaryFile;
class QTimer;

class PluginMarketPage final : public ElaScrollPage
{
  public:
    using InstallCompletion = std::function<void(const QJsonObject &, const QString &)>;
    using Install = std::function<QString(std::shared_ptr<QTemporaryFile>, const QString &, const QString &,
                                          InstallCompletion)>;

    explicit PluginMarketPage(Install install, QWidget *parent = nullptr);
    ~PluginMarketPage() override;
    void openMarket(const QString &origin);
    void cancelRequests();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

  private:
    void searchCatalog();
    void loadCatalog();
    void addCatalogCard(const QString &id, const QString &name, const QString &subtitle,
                        ElaIconType::IconName iconName, const QString &iconPath);
    void fetchIcon(const QString &iconPath, ElaInteractiveCard *card, const QString &pluginId);
    void arrangeCards();
    void selectCard(ElaInteractiveCard *card, const QString &id);
    void loadDetail();
    void setTransferStatus(const QString &message, bool showProgress = false);
    void download();
    void updateDownloadButton();

    Install install_;
    CloudApi catalogApi_;
    CloudApi detailApi_;
    CloudApi iconApi_;
    std::unique_ptr<CurlTransfer> downloadTransfer_;
    QTimer *downloadDeadline_ = nullptr;
    ElaScrollArea *scroll_ = nullptr;
    QWidget *transferPanel_;
    ElaLineEdit *search_;
    ElaPushButton *searchButton_;
    ElaText *transferStatus_;
    ElaProgressBar *progress_;
    QGridLayout *grid_;
    ElaText *catalogStatus_;
    ElaPushButton *more_;
    ElaScrollPageArea *detailPanel_;
    PluginIconCard *detailIcon_;
    ElaText *detailTitle_;
    ElaText *detailBody_;
    ElaText *detailStatus_;
    ElaPushButton *retryDetail_;
    ElaComboBox *versions_;
    ElaPushButton *download_;
    QList<ElaInteractiveCard *> cards_;
    QSet<QString> catalogIds_;
    QHash<QString, QImage> iconCache_;
    ElaInteractiveCard *selected_ = nullptr;
    QString origin_;
    QString query_;
    QString pluginId_;
    int page_ = 0;
    int columns_ = 0;
    quint64 downloadGeneration_ = 0;
    bool catalogLoading_ = false;
    bool downloadActive_ = false;
    bool marketOpen_ = false;
    bool installPending_ = false;
};
