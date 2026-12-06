#include "PluginMarketPage.h"
#include "../../Core/CloudSync/CloudEndpoint.h"
#include "../../Core/Plugins/PluginManifest.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include "../../Core/Update/CurlTransfer.h"
#include "../../Ui/Plugins/PluginIconCard.h"
#include "../../Ui/SettingsLayout.h"
#include "../../Ui/UiWidgets.h"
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
#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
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
    MarketCard(const QString &name, const QString &id, const QString &subtitle,
               ElaIconType::IconName iconName, QWidget *parent)
        : ElaInteractiveCard(parent),
          name_(name.isEmpty() ? id : name),
          subtitle_(subtitle),
          iconName_(iconName == ElaIconType::None ? ElaIconType::PuzzlePiece : iconName)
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
        setAccessibleDescription(subtitle_);
        setToolTip(QStringLiteral("<qt>%1<br>%2<br>%3</qt>")
            .arg(name_.toHtmlEscaped(), subtitle_.toHtmlEscaped(), id.toHtmlEscaped()));
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { updateIcon(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { updateIcon(); });
        updateIcon();
        updateText();
    }

    void setIconName(ElaIconType::IconName iconName)
    {
        const auto normalized = iconName == ElaIconType::None ? ElaIconType::PuzzlePiece : iconName;
        if (iconName_ == normalized)
            return;
        iconName_ = normalized;
        if (iconImage_.isNull())
            updateIcon();
    }

    void setIconImage(const QImage &image)
    {
        if (iconImage_.cacheKey() == image.cacheKey())
            return;
        iconImage_ = image;
        updateIcon();
    }

    ElaIconType::IconName iconName() const { return iconName_; }
    QImage iconImage() const { return iconImage_; }

  protected:
    bool event(QEvent *event) override
    {
        const bool handled = ElaInteractiveCard::event(event);
        if (event->type() == QEvent::DevicePixelRatioChange)
            updateIcon();
        return handled;
    }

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
    void updateIcon()
    {
        const qreal dpr = qMax<qreal>(1.0, devicePixelRatioF());
        QImage image = PluginIconCard::renderCustomImage(iconImage_, 36, dpr);
        if (image.isNull())
        {
            const auto color = ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal);
            image = PluginIconCard::renderGlyphImage(iconName_, 36, 26, dpr, color);
        }
        setCardPixmap(QPixmap::fromImage(image));
        update();
    }

    void updateText()
    {
        const int textWidth = qMax(0, width() - getCardPixmapSize().width() - 38);
        auto textFont = font();
        textFont.setWeight(QFont::Bold);
        textFont.setPixelSize(getTitlePixelSize());
        setTitle(QFontMetrics(textFont).elidedText(name_.simplified(), Qt::ElideRight, textWidth));
        textFont.setWeight(QFont::Normal);
        textFont.setPixelSize(getSubTitlePixelSize());
        setSubTitle(QFontMetrics(textFont).elidedText(subtitle_, Qt::ElideRight, textWidth));
    }

    QString name_;
    QString subtitle_;
    ElaIconType::IconName iconName_ = ElaIconType::PuzzlePiece;
    QImage iconImage_;
};

ElaIconType::IconName parseMarketIconName(const QJsonObject &object)
{
    const auto iconText = object.value(QStringLiteral("icon")).toString();
    if (iconText.isEmpty())
        return ElaIconType::PuzzlePiece;
    const auto parsed = Plugins::parseElaIconName(iconText);
    if (!parsed || *parsed == ElaIconType::None)
        return ElaIconType::PuzzlePiece;
    return *parsed;
}

QImage decodeMarketIconImage(const QByteArray &bytes)
{
    if (bytes.isEmpty() || bytes.size() > 1024 * 1024)
        return {};
    QByteArray copy(bytes);
    QBuffer buffer(&copy);
    if (!buffer.open(QIODevice::ReadOnly))
        return {};
    QImageReader reader(&buffer);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    static const QSet<QByteArray> allowedFormats = {
        QByteArrayLiteral("png"), QByteArrayLiteral("jpg"), QByteArrayLiteral("jpeg"),
        QByteArrayLiteral("ico"), QByteArrayLiteral("bmp"), QByteArrayLiteral("webp")};
    if (!allowedFormats.contains(reader.format().toLower()) || !reader.canRead())
        return {};
    constexpr int maxDimension = 2048;
    const QSize declaredSize = reader.size();
    if (declaredSize.isValid() &&
        (declaredSize.width() <= 0 || declaredSize.height() <= 0 ||
         declaredSize.width() > maxDimension || declaredSize.height() > maxDimension))
        return {};
    const QImage image = reader.read();
    if (image.isNull() || image.width() <= 0 || image.height() <= 0 ||
        image.width() > maxDimension || image.height() > maxDimension)
        return {};
    return image;
}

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

    bool write(QByteArrayView bytes)
    {
        if (bytes.size() > expectedSize - received || file->write(bytes.data(), bytes.size()) != bytes.size())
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
    : ElaScrollPage(parent), install_(std::move(install)), downloadDeadline_(new QTimer(this))
{
    downloadDeadline_->setSingleShot(true);
    connect(downloadDeadline_, &QTimer::timeout, this, [this] {
        if (!downloadActive_) return;
        ++downloadGeneration_;
        downloadActive_ = false;
        if (downloadTransfer_) downloadTransfer_->cancel();
        setTransferStatus(QStringLiteral("插件包下载超时，请稍后重试"));
        updateDownloadButton();
    });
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
    progress_->setTextVisible(true);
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
    auto *detailHeader = new QHBoxLayout;
    detailHeader->setContentsMargins(0, 0, 0, 0);
    detailHeader->setSpacing(12);
    detailIcon_ = new PluginIconCard(48, 30, detailPanel_);
    detailHeader->addWidget(detailIcon_, 0, Qt::AlignVCenter);
    detailTitle_ = AppUi::text({}, detailPanel_, 20);
    detailHeader->addWidget(detailTitle_, 1, Qt::AlignVCenter);
    details->addLayout(detailHeader);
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

PluginMarketPage::~PluginMarketPage() = default;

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
    iconApi_.abortAll();
    if (downloadActive_)
    {
        ++downloadGeneration_;
        downloadActive_ = false;
        downloadDeadline_->stop();
        if (downloadTransfer_) downloadTransfer_->cancel();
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
    iconApi_.abortAll();
    selected_ = nullptr;
    detailPanel_->hide();
    versions_->clear();
    pluginId_.clear();
    qDeleteAll(cards_);
    cards_.clear();
    catalogIds_.clear();
    iconCache_.clear();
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
            const auto author = item.value(QStringLiteral("author")).toString();
            const auto release = item.value(QStringLiteral("release_version")).toString();
            const auto subtitle = author.isEmpty() || release.isEmpty()
                ? id : QStringLiteral("%1 · %2").arg(author, release);
            addCatalogCard(id, item.value(QStringLiteral("name")).toString(), subtitle,
                           parseMarketIconName(item), item.value(QStringLiteral("icon_path")).toString());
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

void PluginMarketPage::addCatalogCard(const QString &id, const QString &name, const QString &subtitle,
                                      ElaIconType::IconName iconName, const QString &iconPath)
{
    auto *card = new MarketCard(name, id, subtitle, iconName, grid_->parentWidget());
    cards_.append(card);
    catalogIds_.insert(id);
    connect(card, &ElaInteractiveCard::clicked, this, [this, card, id] { selectCard(card, id); });
    if (!iconPath.isEmpty())
        fetchIcon(iconPath, card, id);
}

void PluginMarketPage::fetchIcon(const QString &iconPath, ElaInteractiveCard *card, const QString &pluginId)
{
    QUrl iconUrl;
    if (iconPath.isEmpty() || !Cloud::resolveApiPath(origin_, iconPath, iconUrl))
        return;
    const auto applyImage = [this, cardPtr = QPointer<ElaInteractiveCard>(card), pluginId](const QImage &image) {
        if (image.isNull())
            return;
        auto iconName = ElaIconType::PuzzlePiece;
        if (cardPtr)
        {
            auto *marketCard = static_cast<MarketCard *>(cardPtr.data());
            marketCard->setIconImage(image);
            iconName = marketCard->iconName();
        }
        if ((cardPtr && selected_ == cardPtr) || (!cardPtr && pluginId_ == pluginId))
            detailIcon_->setPluginIcon(image, iconName);
    };
    const auto cached = iconCache_.constFind(iconPath);
    if (cached != iconCache_.cend())
    {
        applyImage(cached.value());
        return;
    }
    iconApi_.get(iconUrl, {}, [this, iconPath, applyImage](const CloudApi::Reply &reply) {
        if (!reply.ok())
            return;
        const QImage image = decodeMarketIconImage(reply.body);
        if (image.isNull())
            return;
        iconCache_.insert(iconPath, image);
        applyImage(image);
    });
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
    auto *marketCard = static_cast<MarketCard *>(card);
    detailIcon_->setPluginIcon(marketCard->iconImage(), marketCard->iconName());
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
            const auto iconName = parseMarketIconName(data);
            const auto iconPath = data.value(QStringLiteral("icon_path")).toString();
            if (selected_)
                static_cast<MarketCard *>(selected_)->setIconName(iconName);
            if (!iconPath.isEmpty())
            {
                const auto cached = iconCache_.constFind(iconPath);
                if (cached != iconCache_.cend())
                    detailIcon_->setPluginIcon(cached.value(), iconName);
                else
                {
                    detailIcon_->setPluginIcon(QImage(), iconName);
                    fetchIcon(iconPath, selected_, pluginId);
                }
            }
            else
            {
                if (selected_)
                    static_cast<MarketCard *>(selected_)->setIconImage(QImage());
                detailIcon_->setPluginIcon(QImage(), iconName);
            }
            const auto permissions = data.value(QStringLiteral("permissions")).toObject();
            const auto author = data.value(QStringLiteral("author")).toString();
            const auto release = data.value(QStringLiteral("release_version"))
                .toString(data.value(QStringLiteral("version")).toString());
            const auto identity = author.isEmpty() ? pluginId : QStringLiteral("%1 · %2").arg(author, pluginId);
            detailBody_->setText(QStringLiteral("%1\n\n%2\n\n市场版本 %3 的权限\n%4")
                .arg(identity, data.value(QStringLiteral("description")).toString(),
                     release, Plugins::permissionDescription(permissions)));
            detailBody_->show();
            const auto releases = data.value(QStringLiteral("releases"));
            const auto entries = releases.isArray() ? releases.toArray()
                : data.value(QStringLiteral("versions")).toArray();
            for (const auto &value : entries)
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
    download_->setEnabled(marketOpen_ && !downloadActive_ && !installPending_ && selected_ &&
                          versions_->currentIndex() >= 0);
}

void PluginMarketPage::download()
{
    if (!download_->isEnabled()) return;
    const auto asset = versions_->currentData().toJsonObject();
    const auto version = asset.value(QStringLiteral("version")).toString();
    const auto packageVersion = asset.value(QStringLiteral("package_version")).toString(version);
    const auto releaseId = asset.value(QStringLiteral("id")).toString();
    const bool releaseDownload = asset.contains(QStringLiteral("id"));
    const auto sha = asset.value(QStringLiteral("sha256")).toString();
    const auto size = asset.value(QStringLiteral("size")).toInteger(-1);
    static const QRegularExpression validVersion(QStringLiteral("\\A[0-9]+\\.[0-9]+\\.[0-9]+(?:-[a-zA-Z0-9.-]+)?\\z"));
    static const QRegularExpression validHash(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    static const QRegularExpression validReleaseId(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    const auto path = catalogPath + QLatin1Char('/') + pluginId_
        + (releaseDownload ? QStringLiteral("/releases/") + releaseId : QStringLiteral("/versions/") + version)
        + QStringLiteral("/download");
    if (version.isEmpty() || packageVersion.size() > 128 || !validVersion.match(packageVersion).hasMatch() ||
        (releaseDownload && !validReleaseId.match(releaseId).hasMatch()) || !validHash.match(sha).hasMatch() ||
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
    if (!downloadTransfer_) downloadTransfer_ = std::make_unique<CurlTransfer>();
    const auto title = selected_->accessibleName().simplified();
    const auto name = title.size() > 96 ? pluginId_ : title;
    const quint64 generation = ++downloadGeneration_;
    auto progressPending = std::make_shared<bool>(false);
    const auto totalKiB = size / 1024.0;
    downloadActive_ = true;
    updateDownloadButton();
    progress_->setValue(0);
    setTransferStatus(
        QStringLiteral("正在下载 %1 %2（0% · 0.0 / %3 KiB）…").arg(name, version).arg(totalKiB, 0, 'f', 1),
        true);
    downloadDeadline_->start(120000);
    const bool started = downloadTransfer_->start(
        Cloud::apiUrl(origin_, path),
        {},
        false,
        20000,
        [this, transfer, progressPending, generation, name, version, totalKiB](
            int status, const QByteArray &, QByteArrayView bytes) -> bool {
            if (status != 200 || !transfer->write(bytes)) return false;
            if (!*progressPending)
            {
                *progressPending = true;
                QTimer::singleShot(0, this, [this, transfer, progressPending, generation, name, version, totalKiB] {
                    *progressPending = false;
                    if (!downloadActive_ || generation != downloadGeneration_) return;
                    const int percent = int(transfer->received * 100 / transfer->expectedSize);
                    progress_->setValue(percent);
                    setTransferStatus(
                        QStringLiteral("正在下载 %1 %2（%3% · %4 / %5 KiB）…")
                            .arg(name, version)
                            .arg(percent)
                            .arg(transfer->received / 1024.0, 0, 'f', 1)
                            .arg(totalKiB, 0, 'f', 1),
                        true);
                });
            }
            return true;
        },
        [this, transfer, sha, version, packageVersion, id = pluginId_, name, generation](
            const CurlTransfer::Result &result) {
            if (generation != downloadGeneration_) return;
            downloadDeadline_->stop();
            downloadActive_ = false;
            const bool complete = !result.stalled && result.status == 200 && !transfer->failed &&
                transfer->received == transfer->expectedSize &&
                transfer->hash.result().toHex() == sha.toLatin1() && transfer->file->flush();
            if (!complete)
            {
                QString reason;
                if (result.status == 404)
                    reason = QStringLiteral("该插件版本当前不可下载");
                else if (result.stalled)
                    reason = QStringLiteral("插件包下载超时，请稍后重试");
                else
                    reason = QStringLiteral("插件包下载失败或完整性校验未通过");
                setTransferStatus(reason);
                updateDownloadButton();
                return;
            }
            progress_->setValue(100);
            transfer->file->close();
            installPending_ = true;
            setTransferStatus(QStringLiteral("正在处理 %1 %2 的安装请求…").arg(name, version));
            const auto error = install_(transfer->file, id, packageVersion,
                [page = QPointer<PluginMarketPage>(this), name, version](const QJsonObject &result, const QString &failure) {
                    if (!page) return;
                    page->installPending_ = false;
                    if (!page->marketOpen_) page->setTransferStatus({});
                    else if (!failure.isEmpty()) page->setTransferStatus(failure);
                    else if (result.value(QStringLiteral("status")).toString() == QStringLiteral("installed"))
                        page->setTransferStatus(QStringLiteral("已安装 %1 %2").arg(name, version));
                    else page->setTransferStatus(QStringLiteral("已取消安装 %1 %2").arg(name, version));
                    page->updateDownloadButton();
                });
            if (!error.isEmpty())
            {
                installPending_ = false;
                setTransferStatus(error);
                updateDownloadButton();
            }
        });
    if (!started)
    {
        downloadDeadline_->stop();
        downloadActive_ = false;
        setTransferStatus(QStringLiteral("无法启动 libcurl 下载插件包"));
        updateDownloadButton();
    }
}
