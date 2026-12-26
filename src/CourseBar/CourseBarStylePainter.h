#pragma once
#include "CourseBarMetrics.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include <QPainterPath>
#include <QPixmapCache>

namespace CourseBarStyle {
inline QColor color(const QString& value, int opacity = 100)
{
    QColor c = value == QStringLiteral("theme") ? ThemeManager::instance().themeColor() : QColor(value);
    c.setAlpha(qRound(255.0 * opacity / 100));
    return c;
}

inline QPixmap notificationBell(const CourseBarMetrics& m, qreal ratio)
{
    const int size = m.notificationIconSize();
    if (!size) return {};
    const auto ink = color(m.appearance.notification.textColor);
    const auto key = QStringLiteral("courseBar/bell/%1/%2/%3").arg(size).arg(ratio).arg(ink.name());
    QPixmap bell;
    if (QPixmapCache::find(key, &bell)) return bell;
    const QPixmap source(QStringLiteral(":/res/images/ring.png"));
    if (source.isNull()) return {};
    const int pixels = qMax(1, qRound(size * ratio));
    bell = source.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter painter(&bell);
    painter.setCompositionMode(QPainter::CompositionMode_SourceIn);
    painter.fillRect(bell.rect(), ink);
    painter.end();
    bell.setDevicePixelRatio(ratio);
    QPixmapCache::insert(key, bell);
    return bell;
}

inline QPainterPath shape(QRectF rect, qreal radius, bool dockedRight = false)
{
    QPainterPath path;
    if (dockedRight && radius > 0 && !rect.isEmpty()) {
        // A collapsed bar can be narrower than its height (restore handle only).
        const qreal r = qMin(radius, qMin(rect.width(), rect.height() / 2));
        path.moveTo(rect.topRight());
        path.lineTo(rect.left() + r, rect.top());
        path.arcTo(rect.left(), rect.top(), 2*r, 2*r, 90, 90);
        path.lineTo(rect.left(), rect.bottom() - r);
        path.arcTo(rect.left(), rect.bottom() - 2*r, 2*r, 2*r, 180, 90);
        path.lineTo(rect.bottomRight());
        path.closeSubpath();
        return path;
    }
    path.addRoundedRect(rect, radius, radius);
    return path;
}

inline QColor background(const CourseBarMetrics& m)
{
    const auto& bg = m.appearance.background;
    return color(bg.color, bg.mode == QStringLiteral("transparent") ? 0 : bg.opacity);
}

inline void frame(QPainter& p, const QRectF& rect, const CourseBarMetrics& m, bool acrylic = false, bool dockedRight = false)
{
    const auto& border = m.appearance.border;
    const auto radius = m.radius(m.appearance.background.radius);
    p.setRenderHint(QPainter::Antialiasing);
    // Both the preview and the live bar clip the composed result. Applying
    // edge coverage twice would produce a thin fringe around opaque fills.
    if (!acrylic) p.fillRect(rect, background(m));
    if (border.enabled && border.width > 0) {
        const qreal width = m.scaled(border.width);
        const qreal inset = width / 2;
        p.strokePath(shape(rect.adjusted(inset, inset, -inset, -inset), qMax(0., radius - inset), dockedRight),
                     QPen(color(border.color, border.opacity), width));
    }
}

inline void highlight(QPainter& p, const QRectF& rect, const CourseBarMetrics& m)
{
    const auto& h = m.appearance.highlight;
    p.setRenderHint(QPainter::Antialiasing);
    p.fillPath(shape(rect, m.radius(h.radius)), color(h.color, h.opacity));
}

inline void drawCenteredText(QPainter& painter, const QRectF& rect, const QFont& font,
                             const QString& text, const QColor& color, qreal ratio)
{
    const auto textImage = courseBarTextImage(font, text, ratio, color);
    if (textImage.image.isNull()) return;
    const qreal x = rect.x() + qRound((rect.width() * ratio - textImage.image.width()) / 2) / ratio;
    const qreal y = rect.y() + qRound(((rect.height() - textImage.lineHeight) / 2.0 + textImage.top) * ratio) / ratio;
    painter.drawImage(QPointF(x, y), textImage.image);
}

inline void progress(QPainter& p, const QRect& rect, const CourseBarMetrics& m, double remaining)
{
    const auto& bar = m.appearance.progress;
    if (!bar.enabled) return;
    p.setRenderHint(QPainter::Antialiasing);
    const auto radius = qMin(rect.height() / 2., m.radius(bar.radius));
    p.fillPath(shape(rect, radius), color(bar.trackColor, bar.trackOpacity));
    const int span = qRound(rect.width() * remaining);
    if (span > 0)
        p.fillPath(shape(QRect(rect.x() + (rect.width() - span) / 2, rect.y(), span, rect.height()), radius),
                   color(bar.color));
}
}
