#include "CourseBarPreview.h"
#include <ElaTheme.h>
#include <cmath>

namespace {
using namespace CourseBarStyle;

QColor backdropColor(int backdrop)
{
    return QColor(backdrop == 1 ? "#f3f6fa" : backdrop == 2 ? "#202534" : "#98b6d6");
}

QColor composite(const QColor& fg, const QColor& bg)
{
    const double a = fg.alphaF();
    return QColor::fromRgbF(fg.redF()*a + bg.redF()*(1-a), fg.greenF()*a + bg.greenF()*(1-a),
                            fg.blueF()*a + bg.blueF()*(1-a));
}

double luminance(QColor c)
{
    auto linear = [](double x) { return x <= .04045 ? x / 12.92 : std::pow((x + .055) / 1.055, 2.4); };
    return .2126 * linear(c.redF()) + .7152 * linear(c.greenF()) + .0722 * linear(c.blueF());
}

bool low(QColor fg, QColor bg)
{
    const double a = luminance(fg), b = luminance(bg);
    return (qMax(a,b) + .05) / (qMin(a,b) + .05) < 3.0;
}

void sample(QPainter& p, QRect area, const CourseBarAppearanceConfig& style,
            int backdrop, bool notification, bool compact)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setClipPath(shape(area, 8));
    if (backdrop == 0) {
        QLinearGradient sky(area.topLeft(), area.bottomRight());
        sky.setColorAt(0, QColor("#5176a6"));
        sky.setColorAt(.55, QColor("#bbd5ef"));
        sky.setColorAt(1, QColor("#efcfbf"));
        p.fillRect(area, sky);
        QPainterPath hill;
        hill.moveTo(area.bottomLeft());
        hill.quadTo(area.center().x(), area.top() - area.height() / 3, area.right(), area.bottom());
        p.fillPath(hill, QColor(49, 100, 141, 75));
    } else p.fillRect(area, backdropColor(backdrop));

    CourseBarMetrics m;
    m.appearance = style;
    const QStringList items = notification ? QStringList{QStringLiteral("即将上课 · 请准备好课本")}
        : compact ? QStringList{QStringLiteral("语文"), QStringLiteral("数学"), QStringLiteral("英语")}
                  : QStringList{QStringLiteral("周五 12/18"), QStringLiteral("语文"), QStringLiteral("数学"),
                                QStringLiteral("英语"), QStringLiteral("物理"), QStringLiteral("08:32")};
    const auto font = m.font(notification);
    QList<int> widths;
    int width = 0;
    if (notification) {
        width = m.notificationPadding() + QFontMetrics(font).horizontalAdvance(items.first());
    } else {
        width = m.handleWidth() + m.leadingSpacing() + m.rightMargin() - m.courseSpacing();
        for (const auto& item : items) {
            widths.append(m.textWidth(item, font));
            width += widths.last() + m.courseSpacing();
        }
    }
    const auto scale = qMin(1., qMin((area.width() - 16.) / width, (area.height() - 10.) / m.height));
    if (scale <= 0) { p.restore(); return; }
    p.translate(area.x() + (area.width() - width * scale)/2, area.y() + (area.height() - m.height * scale)/2);
    p.scale(scale, scale);
    const QRect bar(0, 0, width, m.height);
    p.setClipPath(shape(bar, m.radius(style.background.radius)), Qt::IntersectClip);
    p.setFont(font);
    if (notification) {
        p.fillRect(bar, color(style.notification.color));
        p.setPen(color(style.notification.textColor));
        const int icon = m.notificationIconSize();
        if (icon) {
            const QRect target(m.notificationInset(), (m.height - icon) / 2, icon, icon);
            p.setRenderHint(QPainter::SmoothPixmapTransform);
            p.drawPixmap(target, notificationBell(m, p.device()->devicePixelRatioF()));
        }
        const QRect textArea(m.notificationTextLeft(), 0, width - m.notificationPadding(), m.height);
        p.drawText(textArea, Qt::AlignCenter, items.first());
    } else {
        frame(p, bar, m);
        p.fillRect(QRect(0, 0, m.handleWidth(), m.height), color(style.handle.color, style.handle.opacity));
        int x = m.handleWidth() + m.leadingSpacing();
        for (int i = 0; i < items.size(); ++i) {
            const bool active = i == (compact ? 1 : 2);
            if (active) {
                const int extension = qRound(m.courseSpacing() * .72);
                QRect block(x - extension, 0, widths[i] + 2 * extension, m.height);
                highlight(p, block, m);
                block.setTop(m.height - m.progressHeight());
                progress(p, block, m, .62);
            }
            const auto ink = courseBarTextImage(font, items[i], p.device()->devicePixelRatioF(),
                                               color(active ? style.text.activeColor : style.text.color));
            p.drawImage(QPointF(x + m.textGuard(), (m.height - ink.lineHeight) / 2. + ink.top), ink.image);
            x += widths[i] + m.courseSpacing();
        }
    }
    p.restore();
}
}

CourseBarPreview::CourseBarPreview(QWidget* parent) : ElaScrollPageArea(parent)
{
    setFixedHeight(66);
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
}

bool CourseBarPreview::lowContrast() const
{
    using namespace CourseBarStyle;
    CourseBarMetrics m;
    m.appearance = style;
    const auto bg = composite(background(m), backdropColor(backdrop));
    const auto active = composite(color(style.highlight.color, style.highlight.opacity), bg);
    return notification ? low(color(style.notification.textColor), color(style.notification.color))
                        : low(color(style.text.color), bg) || low(color(style.text.activeColor), active);
}

void CourseBarPreview::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    sample(p, rect(), style, backdrop, notification, false);
}

CourseBarPresetCard::CourseBarPresetCard(const CourseBarPreset& value, QWidget* parent)
    : ElaPushButton(parent), preset(value)
{
    setFixedHeight(76);
    setAutoDefault(false);
    setBorderRadius(7);
    setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    setCheckable(true);
    setAccessibleName(preset.name + " " + preset.provider);
    setToolTip(accessibleName());
    setObjectName("preset/" + preset.id);
}

void CourseBarPresetCard::paintEvent(QPaintEvent* event)
{
    ElaPushButton::paintEvent(event);
    QPainter p(this);
    sample(p, rect().adjusted(5, 5, -5, -28), preset.appearance, 0, false, true);
    const auto title = preset.provider.isEmpty() ? preset.name : preset.name + QStringLiteral(" · ") + preset.provider;
    p.setPen(ElaThemeColor(eTheme->getThemeMode(), BasicText));
    p.drawText(rect().adjusted(8, 48, -8, -2), Qt::AlignCenter,
               fontMetrics().elidedText(title, Qt::ElideRight, width()-18));
    if (isChecked()) {
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(QPen(ThemeManager::instance().themeColor(), 2));
        p.drawRoundedRect(rect().adjusted(1,1,-1,-1), 8, 8);
    }
}
