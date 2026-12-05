#include "PluginMarketPage.h"
#include "../../Core/CloudSync/CloudEndpoint.h"
#include "../../Core/Plugins/PluginManifest.h"
#include "../SettingsLayout.h"
#include "../UiWidgets.h"
#include <ElaComboBox.h>
#include <ElaIcon.h>
#include <ElaInteractiveCard.h>
#include <ElaLineEdit.h>
#include <ElaProgressBar.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaScrollPageArea.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <QCryptographicHash>
#include <QDir>
#include <QEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPainter>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollBar>
#include <QTemporaryFile>
#include <QTimer>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QtAlgorithms>

namespace
{
const auto catalogPath = QStringLiteral("/plugin-market/catalog");
constexpr qint64 maxPackage = 32 * 1024 * 1024;
constexpr int pageSize = 20;
constexpr int cardWidth = 270;
constexpr int pageMargin = 24;

class MarketCard final : public ElaInteractiveCard
{
  public:
    MarketCard(const QString &name, const QString &id, QWidget *parent)
        : ElaInteractiveCard(parent), name_(name.isEmpty() ? id : name), id_(id)
    {
        setMinimumWidth(cardWidth);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(86);
        setBorderRadius(8);
        setCardPixmapSize(36, 36);
        setCardPixMode(ElaCardPixType::PixMode::Default);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setAccessibleName(name_);
        setAccessibleDescription(id_);
        setToolTip(QStringLiteral("<qt>%1<br>%2</qt>").arg(name_.toHtmlEscaped(), id_.toHtmlEscaped()));
        const auto updateIcon = [this] {
            const auto color = ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal);
            setCardPixmap(ElaIcon::getInstance()->getElaIcon(ElaIconType::PuzzlePiece, 26, color)
                              .pixmap(getCardPixmapSize(), devicePixelRatioF()));
            update();
        };
        connect(eTheme, &ElaTheme::themeModeChanged, this, updateIcon);
        updateIcon();
        updateText();
    }

  protected:
    void resizeEvent(QResizeEvent *event) override
    {
        ElaInteractiveCard::resizeEvent(event);
        updateText();
    }

    void paintEvent(QPaintEvent *event) override
    {
        const auto theme = eTheme->getThemeMode();
        const auto surface = rect().adjusted(1, 1, -2, -2);
        {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            painter.setPen(Qt::NoPen);
            painter.setBrush(ElaThemeColor(theme, BasicBase));
            painter.drawRoundedRect(surface, getBorderRadius(), getBorderRadius());
        }
        ElaInteractiveCard::paintEvent(event);
        const auto color = hasFocus() || isChecked() ? ElaThemeColor(theme, PrimaryNormal)
                                                    : ElaThemeColor(theme, BasicBorder);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color, hasFocus() || isChecked() ? 2 : 1, hasFocus() ? Qt::DashLine : Qt::SolidLine));
        painter.drawRoundedRect(surface, getBorderRadius(), getBorderRadius());
    }

  private:
    void updateText()
    {
        const int textWidth = qMax(0, width() - getCardPixmapSize().width() - 38);
        auto textFont = font();
        textFont.setWeight(QFont::Bold);
        textFont.setPixelSize(getTitlePixelSize());
        setTitle(QFontMetrics(textFont).elidedText(name_.simplified(), Qt::ElideRight, textWidth));
        textFont.setWeight(QFont::Normal);
        textFont.setPixelSize(getSubTitlePixelSize());
        setSubTitle(QFontMetrics(textFont).elidedText(id_, Qt::ElideMiddle, textWidth));
    }

    QString name_;
    QString id_;
};

QString errorMessage(const CloudApi::Reply &reply)
{
    if (!reply.message.isEmpty())
        return reply.message;
    return reply.transportError.isEmpty() ? QStringLiteral("当前无法读取插件市场，请稍后重试")
                                          : reply.transportError;
}

struct Download
{
    explicit Download(qint64 size)
        : file(std::make_shared<QTemporaryFile>(QDir::temp().filePath(QStringLiteral("ctx-market-XXXXXX.ctxpkg")))),
          expectedSize(size) {}

    std::shared_ptr<QTemporaryFile> file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 expectedSize;
    qint64 received = 0;
    bool failed = false;

    bool read(QNetworkReply *reply)
    {
        const auto bytes = reply->readAll();
        if (bytes.size() > expectedSize - received || file->write(bytes) != bytes.size())
        {
            failed = true;
            return false;
        }
        hash.addData(bytes);
        received += bytes.size();
        return true;
    }
};
}

PluginMarketPage::PluginMarketPage(Install install, QWidget *parent)
    : ElaScrollPage(parent), install_(std::move(install)), network_(new QNetworkAccessManager(this))
{
    const auto title = QStringLiteral("插件市场");
    auto *header = new QWidget(this);
    auto *headerLayout = AppUi::pageContent(header, title, 28);
    headerLayout->setContentsMargins(pageMargin, 20, pageMargin, 12);
    auto *searchRow = new QHBoxLayout;
    search_ = new ElaLineEdit(header);
    search_->setAccessibleName(QStringLiteral("搜索插件"));
    search_->setPlaceholderText(QStringLiteral("输入插件名称或 ID"));
    search_->setMaxLength(128);
    search_->setIsClearButtonEnable(true);
    searchButton_ = AppUi::button(QStringLiteral("搜索"), header, true);
    searchRow->addWidget(search_, 1);
    searchRow->addWidget(searchButton_);
    headerLayout->addLayout(searchRow);

    auto *transfer = AppUi::card(headerLayout, {});
    transferPanel_ = transfer->parentWidget();
    transferStatus_ = AppUi::text({}, transferPanel_, 13);
    transfer->addWidget(transferStatus_);
    progress_ = new ElaProgressBar(transferPanel_);
    progress_->setAccessibleName(QStringLiteral("插件包下载进度"));
    progress_->setRange(0, 100);
    progress_->setTextVisible(false);
    transfer->addWidget(progress_);
    setTransferStatus({});
    setTopCustomWidget(header);

    auto *body = AppUi::page(this, {});
    setWindowTitle(title);
    body->setContentsMargins(pageMargin, 4, pageMargin, 20);
    auto *content = body->parentWidget();
    scroll_ = findChild<ElaScrollArea *>();

    grid_ = new QGridLayout;
    grid_->setSpacing(12);
    body->addLayout(grid_);

    detailPanel_ = new ElaScrollPageArea(content);
    AppUi::configureCard(detailPanel_);
    auto *details = new QVBoxLayout(detailPanel_);
    AppUi::configureCardLayout(details);
    detailTitle_ = AppUi::text({}, detailPanel_, 20);
    details->addWidget(detailTitle_);
    detailBody_ = AppUi::text({}, detailPanel_, 14);
    detailBody_->setTextInteractionFlags(Qt::TextSelectableByMouse);
    details->addWidget(detailBody_);
    detailStatus_ = AppUi::text({}, detailPanel_, 13);
    details->addWidget(detailStatus_);
    retryDetail_ = AppUi::button(QStringLiteral("重试详情"), detailPanel_);
    details->addWidget(retryDetail_, 0, Qt::AlignLeft);
    auto *installRow = new QHBoxLayout;
    versions_ = new ElaComboBox(detailPanel_);
    versions_->setAccessibleName(QStringLiteral("插件版本"));
    versions_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    versions_->setMinimumContentsLength(12);
    download_ = AppUi::button(QStringLiteral("下载安装"), detailPanel_, true);
    installRow->addWidget(versions_);
    installRow->addWidget(download_);
    installRow->addStretch();
    details->addLayout(installRow);
    detailPanel_->hide();

    catalogStatus_ = AppUi::text({}, content, 14);
    body->addWidget(catalogStatus_);
    more_ = AppUi::button(QStringLiteral("加载更多"), content);
    body->addWidget(more_, 0, Qt::AlignHCenter);
    more_->hide();
    body->addStretch();

    connect(search_, &ElaLineEdit::returnPressed, this, &PluginMarketPage::searchCatalog);
    connect(searchButton_, &ElaPushButton::clicked, this, &PluginMarketPage::searchCatalog);
    connect(more_, &ElaPushButton::clicked, this, &PluginMarketPage::loadCatalog);
    connect(retryDetail_, &ElaPushButton::clicked, this, &PluginMarketPage::loadDetail);
    connect(versions_, &ElaComboBox::currentIndexChanged, this, &PluginMarketPage::updateDownloadButton);
    connect(download_, &ElaPushButton::clicked, this, &PluginMarketPage::download);
    updateDownloadButton();
    scroll_->viewport()->installEventFilter(this);
}

void PluginMarketPage::openMarket(const QString &origin)
{
    cancelRequests();
    marketOpen_ = true;
    origin_ = Cloud::normalizeOrigin(origin);
    searchCatalog();
}

void PluginMarketPage::cancelRequests()
{
    marketOpen_ = false;
    catalogApi_.abortAll();
    catalogLoading_ = false;
    detailApi_.abortAll();
    if (downloadReply_)
    {
        auto *reply = downloadReply_;
        downloadReply_ = nullptr;
        reply->disconnect(this);
        reply->abort();
        reply->deleteLater();
    }
    if (!installPending_) setTransferStatus({});
    updateDownloadButton();
}

bool PluginMarketPage::eventFilter(QObject *watched, QEvent *event)
{
    if (scroll_ && watched == scroll_->viewport() && event->type() == QEvent::Resize)
    {
        const int width = scroll_->viewport()->width() - 2 * pageMargin;
        const int spacing = grid_->spacing();
        const int columns = qBound(1, (width + spacing) / (cardWidth + spacing), 3);
        if (columns != columns_)
        {
            columns_ = columns;
            arrangeCards();
        }
    }
    return ElaScrollPage::eventFilter(watched, event);
}

void PluginMarketPage::searchCatalog()
{
    catalogApi_.abortAll();
    catalogLoading_ = false;
    detailApi_.abortAll();
    selected_ = nullptr;
    detailPanel_->hide();
    versions_->clear();
    pluginId_.clear();
    qDeleteAll(cards_);
    cards_.clear();
    catalogIds_.clear();
    page_ = 0;
    query_ = search_->text().trimmed();
    more_->hide();
    scroll_->verticalScrollBar()->setValue(0);
    loadCatalog();
}

void PluginMarketPage::loadCatalog()
{
    if (catalogLoading_) return;
    const int page = page_ + 1;
    catalogStatus_->setVisible(page == 1);
    catalogStatus_->setText(QStringLiteral("正在加载插件目录…"));
    if (more_->isVisible()) more_->setText(QStringLiteral("正在加载…"));
    if (origin_.isEmpty())
    {
        catalogStatus_->setText(QStringLiteral("请在云同步设置中填写有效的 CTX 服务地址"));
        more_->hide();
        return;
    }
    catalogLoading_ = true;
    auto url = Cloud::apiUrl(origin_, catalogPath);
    QUrlQuery params;
    params.addQueryItem(QStringLiteral("page"), QString::number(page));
    params.addQueryItem(QStringLiteral("page_size"), QString::number(pageSize));
    params.addQueryItem(QStringLiteral("q"), QString::fromLatin1(QUrl::toPercentEncoding(query_)));
    url.setQuery(params);
    catalogApi_.get(url, {}, [this, page](const CloudApi::Reply &reply) {
        catalogLoading_ = false;
        const auto data = QJsonDocument::fromJson(reply.body).object().value(QStringLiteral("data")).toObject();
        const auto items = data.value(QStringLiteral("items"));
        if (!reply.ok() || !items.isArray())
        {
            catalogStatus_->setText(reply.ok() ? QStringLiteral("服务器返回的插件目录无效") : errorMessage(reply));
            catalogStatus_->show();
            more_->setText(QStringLiteral("重试"));
            more_->show();
            return;
        }
        auto *lastCard = cards_.isEmpty() ? nullptr : cards_.constLast();
        for (const auto &value : items.toArray())
        {
            const auto item = value.toObject();
            const auto id = item.value(QStringLiteral("plugin_id")).toString();
            if (id.isEmpty() || catalogIds_.contains(id)) continue;
            addCatalogCard(id, item.value(QStringLiteral("name")).toString());
        }
        page_ = page;
        const bool hasMore = qint64(page_) * pageSize < data.value(QStringLiteral("total")).toInteger();
        more_->setText(QStringLiteral("加载更多"));
        const bool restoreFocus = !hasMore && more_->hasFocus();
        more_->setVisible(hasMore);
        catalogStatus_->setText(query_.isEmpty() ? QStringLiteral("暂无已上架的插件") : QStringLiteral("未找到匹配的插件"));
        catalogStatus_->setVisible(cards_.isEmpty());
        arrangeCards();
        if (restoreFocus)
            (lastCard ? static_cast<QWidget *>(lastCard) : search_)->setFocus();
    });
}

void PluginMarketPage::addCatalogCard(const QString &id, const QString &name)
{
    auto *card = new MarketCard(name, id, grid_->parentWidget());
    cards_.append(card);
    catalogIds_.insert(id);
    connect(card, &ElaInteractiveCard::clicked, this, [this, card, id] { selectCard(card, id); });
}

void PluginMarketPage::arrangeCards()
{
    while (auto *item = grid_->takeAt(0)) delete item;
    const int columns = qMax(1, columns_);
    for (int column = 0; column < 3; ++column)
        grid_->setColumnStretch(column, column < columns ? 1 : 0);

    const qsizetype index = cards_.indexOf(selected_);
    const qsizetype rowWithDetail = index < 0 ? -1 : index / columns;
    QWidget *previous = searchButton_;
    for (qsizetype i = 0; i < cards_.size(); ++i)
    {
        const qsizetype row = i / columns;
        auto *card = cards_[i];
        grid_->addWidget(card, int(row + (rowWithDetail >= 0 && row > rowWithDetail)), int(i % columns));
        setTabOrder(previous, card);
        previous = card;
        if (row == rowWithDetail && (i % columns == columns - 1 || i == cards_.size() - 1))
        {
            grid_->addWidget(detailPanel_, int(row + 1), 0, 1, columns);
            setTabOrder(previous, retryDetail_);
            setTabOrder(retryDetail_, versions_);
            setTabOrder(versions_, download_);
            previous = download_;
        }
    }
    setTabOrder(search_, searchButton_);
    setTabOrder(previous, more_);
}

void PluginMarketPage::selectCard(ElaInteractiveCard *card, const QString &id)
{
    detailApi_.abortAll();
    versions_->clear();
    if (selected_) selected_->setChecked(false);
    if (selected_ == card)
    {
        selected_ = nullptr;
        pluginId_.clear();
        detailPanel_->hide();
        arrangeCards();
        return;
    }
    selected_ = card;
    pluginId_ = id;
    card->setChecked(true);
    detailTitle_->setText(card->accessibleName());
    detailPanel_->show();
    arrangeCards();
    loadDetail();
    QTimer::singleShot(0, this, [this, card = QPointer<ElaInteractiveCard>(card)] {
        if (marketOpen_ && card && selected_ == card)
            scroll_->ensureWidgetVisible(detailTitle_, 0, 12);
    });
}

void PluginMarketPage::loadDetail()
{
    detailApi_.abortAll();
    versions_->clear();
    versions_->hide();
    download_->hide();
    detailBody_->hide();
    retryDetail_->hide();
    detailStatus_->show();
    const auto pluginId = pluginId_;
    static const QRegularExpression validId(QStringLiteral("\\A[a-z][a-z0-9-]*(?:\\.[a-z][a-z0-9-]*)+\\z"));
    if (pluginId.size() > 128 || !validId.match(pluginId).hasMatch())
    {
        detailStatus_->setText(QStringLiteral("服务器返回的插件 ID 无效"));
        return;
    }
    detailStatus_->setText(QStringLiteral("正在加载插件详情…"));
    detailApi_.get(Cloud::apiUrl(origin_, catalogPath + QLatin1Char('/') + pluginId), {},
        [this, pluginId](const CloudApi::Reply &reply) {
            if (!reply.ok())
            {
                detailStatus_->setText(errorMessage(reply));
                retryDetail_->show();
                return;
            }
            const auto data = QJsonDocument::fromJson(reply.body).object().value(QStringLiteral("data")).toObject();
            if (data.value(QStringLiteral("plugin_id")).toString() != pluginId ||
                data.value(QStringLiteral("manifest_version")).toInt() != 3 ||
                data.value(QStringLiteral("api_version")).toInt() != 2)
            {
                detailStatus_->setText(QStringLiteral("插件详情无效或需要较新的插件 API"));
                retryDetail_->show();
                return;
            }
            const auto name = data.value(QStringLiteral("name")).toString();
            if (!name.isEmpty()) detailTitle_->setText(name);
            const auto permissions = data.value(QStringLiteral("permissions")).toObject();
            detailBody_->setText(QStringLiteral("%1\n\n%2\n\n市场版本 %3 的权限\n%4")
                .arg(pluginId, data.value(QStringLiteral("description")).toString(),
                     data.value(QStringLiteral("version")).toString(),
                     Plugins::permissionDescription(permissions)));
            detailBody_->show();
            for (const auto &value : data.value(QStringLiteral("versions")).toArray())
            {
                const auto version = value.toObject();
                versions_->addItem(version.value(QStringLiteral("version")).toString(), version);
            }
            const bool hasVersions = versions_->count() > 0;
            versions_->setVisible(hasVersions);
            download_->setVisible(hasVersions);
            detailStatus_->setText(QStringLiteral("暂无可下载的版本"));
            detailStatus_->setVisible(!hasVersions);
            updateDownloadButton();
        });
}

void PluginMarketPage::setTransferStatus(const QString &message, bool showProgress)
{
    transferStatus_->setText(message);
    progress_->setVisible(showProgress);
    transferPanel_->setVisible(!message.isEmpty());
}

void PluginMarketPage::updateDownloadButton()
{
    download_->setEnabled(marketOpen_ && !downloadReply_ && !installPending_ && selected_ &&
                          versions_->currentIndex() >= 0);
}

void PluginMarketPage::download()
{
    if (!download_->isEnabled()) return;
    const auto asset = versions_->currentData().toJsonObject();
    const auto version = asset.value(QStringLiteral("version")).toString();
    const auto sha = asset.value(QStringLiteral("sha256")).toString();
    const auto size = asset.value(QStringLiteral("size")).toInteger(-1);
    static const QRegularExpression validVersion(QStringLiteral("\\A[0-9]+\\.[0-9]+\\.[0-9]+(?:-[a-zA-Z0-9.-]+)?\\z"));
    static const QRegularExpression validHash(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    const auto path = catalogPath + QLatin1Char('/') + pluginId_ + QStringLiteral("/versions/")
        + version + QStringLiteral("/download");
    if (version.size() > 128 || !validVersion.match(version).hasMatch() || !validHash.match(sha).hasMatch() ||
        size <= 0 || size > maxPackage || asset.value(QStringLiteral("download_path")).toString() !=
            QStringLiteral("/api/v1") + path)
    {
        setTransferStatus(QStringLiteral("服务器返回的下载信息无效"));
        return;
    }
    const auto transfer = std::make_shared<Download>(size);
    if (!transfer->file->open())
    {
        setTransferStatus(QStringLiteral("无法创建插件包临时文件"));
        return;
    }
    QNetworkRequest request(Cloud::apiUrl(origin_, path));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setTransferTimeout(15000);
    request.setRawHeader("Accept", "application/octet-stream");
    auto *reply = network_->get(request);
    QTimer::singleShot(60000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
    reply->setReadBufferSize(64 * 1024);
    downloadReply_ = reply;
    updateDownloadButton();
    const auto title = selected_->accessibleName().simplified();
    const auto name = title.size() > 96 ? pluginId_ : title;
    progress_->setValue(0);
    setTransferStatus(QStringLiteral("正在下载 %1 v%2…").arg(name, version), true);
    connect(reply, &QNetworkReply::readyRead, this, [this, reply, transfer] {
        if (!transfer->read(reply)) reply->abort();
        else progress_->setValue(int(transfer->received * 100 / transfer->expectedSize));
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, transfer, sha, version, id = pluginId_, name] {
        downloadReply_ = nullptr;
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const bool complete = reply->error() == QNetworkReply::NoError && status == 200 &&
            !transfer->failed && transfer->read(reply);
        reply->deleteLater();
        if (!complete || transfer->received != transfer->expectedSize ||
            transfer->hash.result().toHex() != sha.toLatin1() || !transfer->file->flush())
        {
            setTransferStatus(status == 404 ? QStringLiteral("该插件版本当前不可下载")
                                            : QStringLiteral("插件包下载失败或完整性校验未通过"));
            updateDownloadButton();
            return;
        }
        transfer->file->close();
        installPending_ = true;
        setTransferStatus(QStringLiteral("正在处理 %1 v%2 的安装请求…").arg(name, version));
        const auto error = install_(transfer->file, id, version,
            [page = QPointer<PluginMarketPage>(this), name, version](const QJsonObject &result, const QString &failure) {
                if (!page) return;
                page->installPending_ = false;
                if (!page->marketOpen_) page->setTransferStatus({});
                else if (!failure.isEmpty()) page->setTransferStatus(failure);
                else if (result.value(QStringLiteral("status")).toString() == QStringLiteral("installed"))
                    page->setTransferStatus(QStringLiteral("已安装 %1 v%2").arg(name, version));
                else page->setTransferStatus(QStringLiteral("已取消安装 %1 v%2").arg(name, version));
                page->updateDownloadButton();
            });
        if (!error.isEmpty())
        {
            installPending_ = false;
            setTransferStatus(error);
            updateDownloadButton();
        }
    });
}
