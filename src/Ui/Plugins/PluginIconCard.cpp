#include "PluginIconCard.h"

#include "../../Core/Plugins/PluginManifest.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include <ElaIcon.h>
#include <ElaTheme.h>
#include <QEvent>
#include <QImage>
#include <QImageReader>
#include <QPainter>
#include <QPixmap>

namespace
{
QImage loadCustomImage(const QString &path)
{
    if (path.isEmpty())
        return {};
    QImageReader reader(path);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    return reader.read();
}
} // namespace

QImage PluginIconCard::renderGlyphImage(ElaIconType::IconName iconName, int boxSize, int glyphSize, qreal dpr,
                                        const QColor &color)
{
    const auto safeIcon = iconName == ElaIconType::None ? ElaIconType::PuzzlePiece : iconName;
    const QSize logicalBox(boxSize, boxSize);
    QImage canvas(logicalBox * dpr, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(dpr);
    canvas.fill(Qt::transparent);

    const QPixmap glyph =
        ElaIcon::getInstance()->getElaIcon(safeIcon, glyphSize, color).pixmap(QSize(glyphSize, glyphSize), dpr);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    const qreal x = (boxSize - glyphSize) / 2.0;
    const qreal y = (boxSize - glyphSize) / 2.0;
    painter.drawPixmap(QPointF(x, y), glyph);
    return canvas;
}

QImage PluginIconCard::renderCustomImage(const QImage &source, int boxSize, qreal dpr)
{
    if (source.isNull())
        return {};

    const int padding = boxSize >= 48 ? 6 : 4;
    const int contentLogical = qMax(1, boxSize - padding * 2);
    const QSize targetPhysical = QSize(contentLogical, contentLogical) * dpr;
    const QImage scaled = source.scaled(targetPhysical, Qt::KeepAspectRatio, Qt::SmoothTransformation);

    QImage canvas(QSize(boxSize, boxSize) * dpr, QImage::Format_ARGB32_Premultiplied);
    canvas.setDevicePixelRatio(dpr);
    canvas.fill(Qt::transparent);

    const QSizeF logicalScaled = QSizeF(scaled.size()) / dpr;
    const QPointF origin((boxSize - logicalScaled.width()) / 2.0, (boxSize - logicalScaled.height()) / 2.0);
    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::SmoothPixmapTransform);
    painter.drawImage(QRectF(origin, logicalScaled), scaled);
    return canvas;
}

PluginIconCard::PluginIconCard(int boxSize, int glyphSize, QWidget *parent)
    : ElaImageCard(parent), boxSize_(qMax(16, boxSize)), glyphSize_(qMax(12, glyphSize))
{
    setMinimumSize(boxSize_, boxSize_);
    setFixedSize(boxSize_, boxSize_);
    setBorderRadius(8);
    setIsPreserveAspectCrop(false);
    setAttribute(Qt::WA_TransparentForMouseEvents);

    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { refreshImage(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { refreshImage(); });
    refreshImage();
}

void PluginIconCard::setPluginIcon(const Plugins::Manifest &manifest)
{
    setPluginIcon(manifest.iconPath, manifest.iconName);
}

void PluginIconCard::setPluginIcon(const QString &iconPath, ElaIconType::IconName iconName)
{
    const auto normalized = iconName == ElaIconType::None ? ElaIconType::PuzzlePiece : iconName;
    if (iconPath_ == iconPath && iconImage_.isNull() && iconName_ == normalized)
        return;
    iconPath_ = iconPath;
    iconImage_ = QImage();
    iconName_ = normalized;
    refreshImage();
}

void PluginIconCard::setPluginIcon(const QImage &image, ElaIconType::IconName iconName)
{
    const auto normalized = iconName == ElaIconType::None ? ElaIconType::PuzzlePiece : iconName;
    if (iconPath_.isEmpty() && iconImage_.cacheKey() == image.cacheKey() && iconName_ == normalized)
        return;
    iconPath_.clear();
    iconImage_ = image;
    iconName_ = normalized;
    refreshImage();
}

void PluginIconCard::paintEvent(QPaintEvent *event)
{
    const auto theme = eTheme->getThemeMode();
    const QRectF surface = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(ElaThemeColor(theme, BasicBaseLine), 1.0));
        painter.setBrush(ElaThemeColor(theme, BasicBase));
        painter.drawRoundedRect(surface, getBorderRadius(), getBorderRadius());
    }
    ElaImageCard::paintEvent(event);
}

bool PluginIconCard::event(QEvent *event)
{
    const bool handled = ElaImageCard::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange)
        refreshImage();
    return handled;
}

void PluginIconCard::refreshImage()
{
    const qreal dpr = qMax<qreal>(1.0, devicePixelRatioF());
    QImage image = !iconImage_.isNull() ? renderCustomImage(iconImage_, boxSize_, dpr)
                                        : renderCustomImage(loadCustomImage(iconPath_), boxSize_, dpr);
    if (image.isNull())
    {
        const auto color = ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal);
        image = renderGlyphImage(iconName_, boxSize_, glyphSize_, dpr, color);
    }
    setCardImage(image);
}
