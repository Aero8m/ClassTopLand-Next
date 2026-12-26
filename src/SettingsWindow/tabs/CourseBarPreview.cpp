#include "CourseBarPreview.h"
#include "../../Utils/LinuxWindow/LinuxWindowHelper.h"
#include "../../CourseBar/CourseBarComponentRegistry.h"
#include "../../CourseBar/CourseBarItem.h"
#include "../../Ui/UiWidgets.h"
#include <ElaTheme.h>
#include <QApplication>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QIODevice>
#include <QMap>
#include <QMimeData>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QTimer>
#include <QVariant>
#include <QWheelEvent>
#include <cmath>

namespace CourseBarDrag {
QMimeData* mimeData(int index, const QString& scope)
{
    QByteArray encoded;
    QDataStream stream(&encoded, QIODevice::WriteOnly);
    QMap<int, QVariant> roles;
    roles.insert(Qt::UserRole, index);
    roles.insert(Qt::UserRole + 1, scope);
    stream << 0 << 0 << roles;
    auto* mime = new QMimeData;
    mime->setData(mimeType, encoded);
    return mime;
}

int sourceIndex(const QMimeData* mime, const QString& scope)
{
    if (!mime || !mime->hasFormat(mimeType)) return -1;
    QDataStream stream(mime->data(mimeType));
    int row = -1, column = -1;
    QMap<int, QVariant> roles;
    stream >> row >> column >> roles;
    if (stream.status() != QDataStream::Ok || !stream.atEnd() ||
        roles.value(Qt::UserRole + 1).toString() != scope || !roles.contains(Qt::UserRole))
        return -1;
    return roles.value(Qt::UserRole).toInt();
}
}

namespace {
using namespace CourseBarStyle;

constexpr qreal kMinInteractiveScale = 0.65;
constexpr qreal kHorizontalPadding = 8.0;
constexpr qreal kVerticalPadding = 5.0;
constexpr qreal kAutoScrollEdge = 28.0;
constexpr qreal kAutoScrollStep = 8.0;
constexpr double kSampleProgress = 0.62;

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

void paintBackdrop(QPainter& p, const QRectF& area, int backdrop)
{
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
    } else {
        p.fillRect(area, backdropColor(backdrop));
    }
}

QString fallbackComponentName(CourseBarComponentType type)
{
    switch (type) {
    case CourseBarComponentType::Date: return QObject::tr("日期");
    case CourseBarComponentType::CourseView: return QObject::tr("课程查看");
    case CourseBarComponentType::TextTip: return QObject::tr("文本提示");
    case CourseBarComponentType::Countdown: return QObject::tr("倒计时");
    case CourseBarComponentType::Plugin: return QObject::tr("插件组件");
    }
    return {};
}

int countdownWidth(const CourseBarMetrics& m, const QFont& font)
{
    int inkWidth = 0;
    for (int first = 0; first <= 2; ++first) {
        for (int last = 0; last <= 9; ++last) {
            const QString sample = QStringLiteral("%1:00:%2")
                .arg(first * 10, 2, 10, QLatin1Char('0')).arg(last, 2, 10, QLatin1Char('0'));
            inkWidth = qMax(inkWidth, CourseBarMetrics::inkWidth(font, sample));
        }
    }
    return inkWidth + 2 * m.textGuard();
}

struct SampleCourse {
    QString text;
    bool active;
};

template <typename SegmentList>
void populateCourseView(SegmentList& segment, const CourseBarMetrics& hostMetrics,
                        int courseSpacing, const QFont& font, bool compact)
{
    CourseBarMetrics courseMetrics = hostMetrics;
    courseMetrics.baseCourseSpacing = qBound(0, courseSpacing, CourseBarConfig::MaximumSpacing);
    const QList<SampleCourse> courses = compact
        ? QList<SampleCourse>{{QStringLiteral("语"), false},
                              {QStringLiteral("数学"), true},
                              {QStringLiteral("英"), false}}
        : QList<SampleCourse>{{QStringLiteral("语"), false},
                              {QStringLiteral("数"), false},
                              {QStringLiteral("英语"), true},
                              {QStringLiteral("物"), false}};

    QList<CourseBarItemLayoutSpec> specs;
    specs.reserve(courses.size());
    for (const auto& course : courses)
        specs.append({courseMetrics.textWidth(course.text, font), course.active, -1, -1});
    const auto layout = computeCourseBarItemLayout(specs, courseMetrics, 0);
    for (qsizetype i = 0; i < courses.size(); ++i) {
        const auto& place = layout.items[i];
        segment.courses.append({place.x, place.leftEdge, place.rightEdge,
                                place.textWidth, courses[i].text, courses[i].active});
    }
    segment.width = qMax(1, layout.totalWidth);
}

void drawStaticSample(QPainter& p, QRect area, const CourseBarAppearanceConfig& style,
                      int backdrop, bool notification, bool compact)
{
    p.save();
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.setClipPath(shape(area, AppUi::Metrics::CardRadius));
    paintBackdrop(p, area, backdrop);

    CourseBarMetrics m;
    m.appearance = style;
    const auto font = m.font(notification);
    const qreal ratio = p.device()->devicePixelRatioF();

    if (notification) {
        const QString text = QStringLiteral("即将上课 · 请准备好课本");
        const int width = m.notificationPadding() + QFontMetrics(font).horizontalAdvance(text);
        const qreal scale = qMin(1., qMin((area.width() - 2 * kHorizontalPadding) / width,
                                          (area.height() - 2 * kVerticalPadding) / m.height));
        if (scale <= 0) { p.restore(); return; }
        p.translate(area.x() + (area.width() - width * scale) / 2,
                    area.y() + (area.height() - m.height * scale) / 2);
        p.scale(scale, scale);
        const QRect bar(0, 0, width, m.height);
        p.setClipPath(shape(bar, m.radius(style.background.radius)), Qt::IntersectClip);
        p.setFont(font);
        p.fillRect(bar, color(style.notification.color));
        p.setPen(color(style.notification.textColor));
        const int icon = m.notificationIconSize();
        if (icon) {
            const QRect target(m.notificationInset(), (m.height - icon) / 2, icon, icon);
            p.drawPixmap(target, notificationBell(m, ratio));
        }
        const QRect textArea(m.notificationTextLeft(), 0, width - m.notificationPadding(), m.height);
        p.drawText(textArea, Qt::AlignCenter, text);
        p.restore();
        return;
    }

    struct MiniCourse { int x, leftEdge, rightEdge, textWidth; QString text; bool active; };
    struct MiniSegment { int x = 0, width = 0; QString label; QList<MiniCourse> courses; };
    QList<MiniSegment> segments;
    auto appendText = [&](const QString& text, bool isCountdown = false) {
        MiniSegment seg;
        seg.label = text;
        seg.width = isCountdown ? countdownWidth(m, font) : m.textWidth(text, font);
        segments.append(seg);
    };
    if (!compact) appendText(QStringLiteral("周五 12/18"));
    {
        MiniSegment view;
        populateCourseView(view, m, CourseBarConfig::DefaultSpacing, font, compact);
        segments.append(view);
    }
    if (!compact) appendText(QStringLiteral("00:35:00"), true);

    int x = m.handleWidth() + m.leadingSpacing();
    for (qsizetype i = 0; i < segments.size(); ++i) {
        if (i > 0) x += m.componentSpacing();
        segments[i].x = x;
        x += segments[i].width;
    }
    const int barWidth = qMax(1, x + m.rightMargin());
    const qreal scale = qMin(1., qMin((area.width() - 2 * kHorizontalPadding) / barWidth,
                                      (area.height() - 2 * kVerticalPadding) / m.height));
    if (scale <= 0) { p.restore(); return; }

    p.translate(area.x() + (area.width() - barWidth * scale) / 2,
                area.y() + (area.height() - m.height * scale) / 2);
    p.scale(scale, scale);
    const QRect bar(0, 0, barWidth, m.height);
    p.setClipPath(shape(bar, m.radius(style.background.radius)), Qt::IntersectClip);
    frame(p, bar, m);
    p.fillRect(QRect(0, 0, m.handleWidth(), m.height), color(style.handle.color, style.handle.opacity));

    const QColor normalText = color(style.text.color);
    const QColor activeText = color(style.text.activeColor);
    for (const auto& seg : segments) {
        if (seg.courses.isEmpty()) {
            drawCenteredText(p, QRectF(seg.x, 0, seg.width, m.height), font, seg.label, normalText, ratio);
            continue;
        }
        for (const auto& course : seg.courses) {
            const int blockWidth = course.textWidth + course.leftEdge + course.rightEdge;
            if (course.active) {
                QRect block(seg.x + course.x, 0, blockWidth, m.height);
                highlight(p, block, m);
                block.setTop(m.height - m.progressHeight());
                progress(p, block, m, kSampleProgress);
            }
            const QRectF textRect(seg.x + course.x + course.leftEdge, 0, course.textWidth, m.height);
            drawCenteredText(p, textRect, font, course.text,
                             course.active ? activeText : normalText, ratio);
        }
    }
    p.restore();
}
}

CourseBarPreview::CourseBarPreview(QWidget* parent) : ElaScrollPageArea(parent)
{
    setFixedHeight(66);
    setMouseTracking(true);
    autoScrollTimer_ = new QTimer(this);
    autoScrollTimer_->setInterval(16);
    connect(autoScrollTimer_, &QTimer::timeout, this, [this] {
        if (!interactive_ || autoScrollDir_ == 0 || maxScroll_ <= 0) {
            stopAutoScroll();
            return;
        }
        const qreal next = qBound(0.0, scrollOffset_ + autoScrollDir_ * kAutoScrollStep, maxScroll_);
        if (qFuzzyCompare(next, scrollOffset_)) return;
        scrollOffset_ = next;
        updateLayout();
        insertion_ = insertionAt(lastDragPos_);
        update();
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
}

void CourseBarPreview::setInteractive(bool enabled, const QString& dragScope)
{
    interactive_ = enabled;
    dragScope_ = dragScope;
    setAcceptDrops(enabled);
    setFocusPolicy(enabled ? Qt::StrongFocus : Qt::NoFocus);
    if (enabled) AppUi::excludeFromTouchScrolling(this);
    rebuildSegments();
    updateLayout();
    update();
}

void CourseBarPreview::setConfig(const CourseBarConfig& config, const CourseBarComponentRegistry* registry)
{
    config_ = config;
    registry_ = registry;
    style = config.appearance;
    if (!dragging_) {
        pressedIndex_ = -1;
        insertion_ = -1;
    }
    rebuildSegments();
    updateLayout();
    if (interactive_ && !dragging_) {
        if (LinuxWindowHelper::isCursorPositionReliable()) {
            updateHover(mapFromGlobal(QCursor::pos()));
        } else if (property("_ctl_last_hover").isValid()) {
            updateHover(property("_ctl_last_hover").toPointF());
        }
    }
    update();
}

void CourseBarPreview::setSelectedComponent(int index)
{
    if (selectedIndex_ == index) return;
    selectedIndex_ = index;
    update();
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

void CourseBarPreview::rebuildSegments()
{
    segments_.clear();
    if (!interactive_) {
        metrics_ = CourseBarMetrics();
        metrics_.appearance = style;
        barWidth_ = 1;
        return;
    }

    metrics_ = CourseBarMetrics(config_);
    style = config_.appearance;
    const QFont font = metrics_.font();
    const QFontMetrics fontMetrics(font);

    if (config_.enable) {
        for (int i = 0; i < config_.components.size(); ++i) {
            const auto& component = config_.components.at(i);
            if (!component.enabled) continue;
            const QString name = registry_ ? registry_->name(component) : fallbackComponentName(component.type);
            Segment seg;
            seg.configIndex = i;
            seg.tooltip = tr("第 %1 个组件：%2；拖动调整位置").arg(i + 1).arg(name);
            switch (component.type) {
            case CourseBarComponentType::Date:
                seg.label = QStringLiteral("周五 12/18");
                seg.width = metrics_.textWidth(seg.label, font);
                break;
            case CourseBarComponentType::CourseView:
                populateCourseView(seg, metrics_, component.courseSpacing, font, false);
                break;
            case CourseBarComponentType::Countdown:
                seg.label = QStringLiteral("00:35:00");
                seg.width = countdownWidth(metrics_, font);
                break;
            case CourseBarComponentType::TextTip:
                if (component.text.isEmpty()) {
                    seg.placeholder = true;
                    seg.label = tr("文本提示");
                    seg.tooltip = tr("第 %1 个组件：%2（当前为空，预览中保留占位便于拖动）").arg(i + 1).arg(name);
                } else {
                    seg.label = component.text;
                }
                seg.width = metrics_.textWidth(seg.label, font);
                break;
            case CourseBarComponentType::Plugin: {
                const QString preview = registry_ ? registry_->previewText(component) : tr("静态预览");
                const QString raw = preview.trimmed().isEmpty() ? name : preview;
                seg.label = fontMetrics.elidedText(raw, Qt::ElideRight, metrics_.scaled(260));
                seg.width = metrics_.textWidth(seg.label, font);
                if (seg.label != raw)
                    seg.tooltip = tr("第 %1 个组件：%2（%3）；拖动调整位置").arg(i + 1).arg(name, raw);
                break;
            }
            }
            seg.width = qMax(1, seg.width);
            segments_.append(seg);
        }
    }

    if (segments_.isEmpty()) {
        barWidth_ = qMax(1, metrics_.handleWidth() + metrics_.rightMargin());
        return;
    }

    int x = metrics_.handleWidth() + metrics_.leadingSpacing();
    for (qsizetype i = 0; i < segments_.size(); ++i) {
        if (i > 0) x += metrics_.componentSpacing();
        segments_[i].x = x;
        x += segments_[i].width;
    }
    barWidth_ = qMax(1, x + metrics_.rightMargin());
}

void CourseBarPreview::updateLayout()
{
    hitRegions_.clear();
    if (!interactive_ || width() <= 0 || height() <= 0) return;

    const qreal availW = qMax(1.0, width() - 2 * kHorizontalPadding);
    const qreal availH = qMax(1.0, height() - 2 * kVerticalPadding);
    const qreal vScale = availH / qMax(1, metrics_.height);
    const qreal hScale = availW / qMax(1, barWidth_);
    const qreal baseScale = qMin(1.0, vScale);
    const qreal minHorizontalScale = qMin(baseScale, kMinInteractiveScale);
    scale_ = qMax(minHorizontalScale, qMin(baseScale, hScale));

    const qreal scaledWidth = barWidth_ * scale_;
    const qreal scaledHeight = metrics_.height * scale_;
    maxScroll_ = qMax(0.0, scaledWidth - availW);
    scrollOffset_ = qBound(0.0, scrollOffset_, maxScroll_);

    const qreal originX = maxScroll_ > 0.0
        ? kHorizontalPadding - scrollOffset_
        : (width() - scaledWidth) / 2.0;
    const qreal originY = (height() - scaledHeight) / 2.0;

    barRect_ = QRectF(originX, originY, scaledWidth, scaledHeight);
    handleRect_ = QRectF(originX, originY, metrics_.handleWidth() * scale_, scaledHeight);

    hitRegions_.reserve(segments_.size());
    for (const auto& seg : segments_) {
        hitRegions_.append({seg.configIndex,
                            QRectF(originX + seg.x * scale_, originY, seg.width * scale_, scaledHeight),
                            seg.tooltip,
                            seg.placeholder});
    }
}

void CourseBarPreview::drawBar(QPainter& p, const QRectF& area, const CourseBarMetrics& m,
                               const QList<Segment>& segments, int barWidth, qreal scale,
                               qreal originX, qreal originY)
{
    p.save();
    p.setClipPath(shape(area, AppUi::Metrics::CardRadius));
    paintBackdrop(p, area, backdrop);
    if (scale <= 0) {
        p.restore();
        return;
    }

    p.save();
    p.translate(originX, originY);
    p.scale(scale, scale);
    const QRect bar(0, 0, barWidth, m.height);
    p.setClipPath(shape(bar, m.radius(m.appearance.background.radius)), Qt::IntersectClip);
    frame(p, bar, m);
    p.fillRect(QRect(0, 0, m.handleWidth(), m.height),
               color(m.appearance.handle.color, m.appearance.handle.opacity));

    const qreal ratio = p.device()->devicePixelRatioF();
    const QFont font = m.font();
    const QColor normalText = color(m.appearance.text.color);
    const QColor activeText = color(m.appearance.text.activeColor);
    for (const auto& seg : segments) {
        if (seg.courses.isEmpty()) {
            drawCenteredText(p, QRectF(seg.x, 0, seg.width, m.height), font, seg.label,
                             seg.placeholder ? QColor(normalText.red(), normalText.green(), normalText.blue(), 145)
                                             : normalText,
                             ratio);
            continue;
        }
        for (const auto& course : seg.courses) {
            const int blockWidth = course.textWidth + course.leftEdge + course.rightEdge;
            if (course.active) {
                QRect block(seg.x + course.x, 0, blockWidth, m.height);
                highlight(p, block, m);
                block.setTop(m.height - m.progressHeight());
                progress(p, block, m, kSampleProgress);
            }
            const QRectF textRect(seg.x + course.x + course.leftEdge, 0, course.textWidth, m.height);
            drawCenteredText(p, textRect, font, course.text,
                             course.active ? activeText : normalText, ratio);
        }
    }
    p.restore();

    if (interactive_ && !suppressOverlay_) {
        const QColor accent = ThemeManager::instance().themeColor();
        const QColor placeholderInk = color(m.appearance.text.color, 45);
        for (qsizetype i = 0; i < hitRegions_.size(); ++i) {
            const auto& hit = hitRegions_[i];
            const QRectF box = selectionBox(i);
            if (hit.placeholder && hit.configIndex != selectedIndex_) {
                QPen dash(placeholderInk, 1.0, Qt::DashLine);
                p.setPen(dash);
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box.adjusted(1.0, 2.0, -1.0, -2.0), 5, 5);
            }
            if (hit.configIndex == selectedIndex_) {
                p.setPen(QPen(accent, 2.0));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box, 6, 6);
            } else if (hit.configIndex == hoverIndex_ && !dragging_) {
                QColor hover = accent;
                hover.setAlpha(135);
                p.setPen(QPen(hover, 1.5));
                p.setBrush(Qt::NoBrush);
                p.drawRoundedRect(box, 6, 6);
            }
        }

        if (insertion_ >= 0 && !hitRegions_.isEmpty()) {
            qreal lineX = 0.0;
            if (insertion_ == 0) {
                const qreal gapLeft = handleRect_.right();
                const qreal gapRight = hitRegions_.first().rect.left();
                lineX = gapRight - gapLeft >= 4.0 ? (gapLeft + gapRight) / 2.0 : gapRight - 2.0;
            } else if (insertion_ >= hitRegions_.size()) {
                lineX = hitRegions_.last().rect.right() + 2.0;
            } else {
                lineX = (hitRegions_[insertion_ - 1].rect.right() + hitRegions_[insertion_].rect.left()) / 2.0;
            }
            lineX = qBound(3.0, lineX, area.width() - 3.0);
            const qreal top = qMax(4.0, barRect_.top() - 4.0);
            const qreal bottomLimit = maxScroll_ > 0.0 ? area.height() - 7.0 : area.height() - 4.0;
            const qreal bottom = qMin(bottomLimit, barRect_.bottom() + 4.0);
            p.setPen(QPen(accent, 3.0, Qt::SolidLine, Qt::RoundCap));
            p.drawLine(QPointF(lineX, top), QPointF(lineX, bottom));
        }

        if (maxScroll_ > 0.0) {
            const qreal availW = qMax(1.0, area.width() - 2 * kHorizontalPadding);
            const qreal totalW = availW + maxScroll_;
            const qreal trackY = area.height() - 4.5;
            const QRectF track(kHorizontalPadding, trackY, availW, 3.0);
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(0, 0, 0, 48));
            p.drawRoundedRect(track, 1.5, 1.5);
            const qreal thumbW = qMax(24.0, availW * (availW / totalW));
            const qreal thumbX = kHorizontalPadding + (availW - thumbW) * (scrollOffset_ / maxScroll_);
            QColor thumb = accent;
            thumb.setAlpha(185);
            p.setBrush(thumb);
            p.drawRoundedRect(QRectF(thumbX, trackY, thumbW, 3.0), 1.5, 1.5);
        }
    }

    p.restore();
}

bool CourseBarPreview::event(QEvent* event)
{
    const bool result = ElaScrollPageArea::event(event);
    if (event->type() == QEvent::DevicePixelRatioChange && interactive_) {
        rebuildSegments();
        updateLayout();
        update();
    }
    return result;
}

void CourseBarPreview::paintEvent(QPaintEvent*)
{
    QPainter p(this);
    if (!interactive_) {
        drawStaticSample(p, rect(), style, backdrop, notification, false);
        return;
    }
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    updateLayout();
    drawBar(p, rect(), metrics_, segments_, barWidth_, scale_, barRect_.x(), barRect_.y());
}

void CourseBarPreview::resizeEvent(QResizeEvent* event)
{
    ElaScrollPageArea::resizeEvent(event);
    if (interactive_) updateLayout();
}

void CourseBarPreview::wheelEvent(QWheelEvent* event)
{
    if (!interactive_ || maxScroll_ <= 0.0) {
        event->ignore();
        return;
    }
    const QPoint angle = event->angleDelta();
    const qreal delta = angle.x() != 0 ? -angle.x() : -angle.y();
    if (qFuzzyIsNull(delta)) {
        event->ignore();
        return;
    }
    const qreal next = qBound(0.0, scrollOffset_ + delta * 0.5, maxScroll_);
    if (!qFuzzyCompare(next, scrollOffset_)) {
        scrollOffset_ = next;
        updateLayout();
        updateHover(event->position());
        update();
    }
    event->accept();
}

QRectF CourseBarPreview::selectionBox(qsizetype index) const
{
    const auto& hit = hitRegions_[index];
    const qreal leftGap = index == 0
        ? qMax(0.0, hit.rect.left() - handleRect_.right())
        : qMax(0.0, hit.rect.left() - hitRegions_[index - 1].rect.right());
    const qreal rightGap = index + 1 == hitRegions_.size()
        ? qMax(0.0, barRect_.right() - hit.rect.right())
        : qMax(0.0, hitRegions_[index + 1].rect.left() - hit.rect.right());
    const qreal leftPad = qMin(6.0, qMax(0.0, leftGap * 0.5 - 1.0));
    const qreal rightPad = qMin(6.0, qMax(0.0, rightGap * 0.5 - 1.0));
    return hit.rect.adjusted(-leftPad, -1.0, rightPad, 1.0);
}

int CourseBarPreview::hitTest(const QPointF& pos) const
{
    for (qsizetype i = 0; i < hitRegions_.size(); ++i) {
        if (selectionBox(i).contains(pos)) return hitRegions_[i].configIndex;
    }
    return -1;
}

int CourseBarPreview::insertionAt(const QPointF& pos) const
{
    for (int i = 0; i < hitRegions_.size(); ++i) {
        if (pos.x() < hitRegions_[i].rect.center().x()) return i;
    }
    return static_cast<int>(hitRegions_.size());
}

void CourseBarPreview::updateHover(const QPointF& pos)
{
    if (!interactive_ || !rect().contains(pos.toPoint())) {
        if (hoverIndex_ != -1) {
            hoverIndex_ = -1;
            update();
        }
        unsetCursor();
        return;
    }
    const int hit = hitTest(pos);
    if (hit != hoverIndex_) {
        hoverIndex_ = hit;
        update();
    }
    if (hit >= 0) {
        setCursor(dragging_ ? Qt::ClosedHandCursor : Qt::OpenHandCursor);
        for (const auto& region : hitRegions_) {
            if (region.configIndex == hit) {
                setToolTip(region.tooltip);
                break;
            }
        }
    } else if (handleRect_.contains(pos)) {
        setCursor(Qt::ArrowCursor);
        setToolTip(tr("收起按钮固定在最左侧"));
    } else {
        setCursor(Qt::ArrowCursor);
        setToolTip(tr("拖动调整顺序，点击定位组件；仅显示已启用的组件"));
    }
}

void CourseBarPreview::mousePressEvent(QMouseEvent* event)
{
    if (!interactive_ || event->button() != Qt::LeftButton) {
        ElaScrollPageArea::mousePressEvent(event);
        return;
    }
    const int hit = hitTest(event->position());
    pressedIndex_ = hit;
    pressPos_ = event->pos();
    if (hit >= 0) {
        setSelectedComponent(hit);
        emit componentSelected(hit);
        setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    ElaScrollPageArea::mousePressEvent(event);
}

void CourseBarPreview::mouseMoveEvent(QMouseEvent* event)
{
    if (!interactive_) {
        ElaScrollPageArea::mouseMoveEvent(event);
        return;
    }
    if (pressedIndex_ >= 0 && (event->buttons() & Qt::LeftButton) && !dragging_) {
        if ((event->pos() - pressPos_).manhattanLength() >= QApplication::startDragDistance()) {
            const int draggedIndex = pressedIndex_;
            QRect grabRect;
            for (const auto& region : hitRegions_) {
                if (region.configIndex == draggedIndex) {
                    grabRect = region.rect.toAlignedRect().intersected(rect());
                    break;
                }
            }
            dragging_ = true;
            suppressOverlay_ = true;
            const QPixmap ghost = grabRect.isEmpty() ? QPixmap() : grab(grabRect);
            suppressOverlay_ = false;
            QDrag drag(this);
            drag.setMimeData(CourseBarDrag::mimeData(draggedIndex, dragScope_));
            if (!ghost.isNull()) {
                drag.setPixmap(ghost);
                const QPoint hotSpot = pressPos_ - grabRect.topLeft();
                drag.setHotSpot(QPoint(qBound(0, hotSpot.x(), ghost.width() - 1),
                                       qBound(0, hotSpot.y(), ghost.height() - 1)));
            }
            const QPointer<CourseBarPreview> self(this);
            drag.exec(Qt::MoveAction);
            if (!self) return;
            stopAutoScroll();
            dragging_ = false;
            pressedIndex_ = -1;
            insertion_ = -1;
            if (LinuxWindowHelper::isCursorPositionReliable()) {
                updateHover(mapFromGlobal(QCursor::pos()));
            } else {
                updateHover(property("_ctl_last_hover").toPointF());
            }
            update();
            return;
        }
    }
    setProperty("_ctl_last_hover", event->position());
    updateHover(event->position());
    ElaScrollPageArea::mouseMoveEvent(event);
}

void CourseBarPreview::mouseReleaseEvent(QMouseEvent* event)
{
    if (interactive_ && event->button() == Qt::LeftButton) {
        pressedIndex_ = -1;
        updateHover(event->position());
    }
    ElaScrollPageArea::mouseReleaseEvent(event);
}

void CourseBarPreview::leaveEvent(QEvent* event)
{
    if (interactive_ && hoverIndex_ != -1) {
        hoverIndex_ = -1;
        update();
    }
    ElaScrollPageArea::leaveEvent(event);
}

void CourseBarPreview::updateAutoScroll(const QPointF& pos)
{
    if (maxScroll_ <= 0.0) {
        stopAutoScroll();
        return;
    }
    lastDragPos_ = pos;
    if (pos.x() < kAutoScrollEdge) autoScrollDir_ = -1;
    else if (pos.x() > width() - kAutoScrollEdge) autoScrollDir_ = 1;
    else autoScrollDir_ = 0;
    if (autoScrollDir_ != 0 && !autoScrollTimer_->isActive()) autoScrollTimer_->start();
    else if (autoScrollDir_ == 0 && autoScrollTimer_->isActive()) autoScrollTimer_->stop();
}

void CourseBarPreview::stopAutoScroll()
{
    autoScrollDir_ = 0;
    if (autoScrollTimer_->isActive()) autoScrollTimer_->stop();
}

void CourseBarPreview::dragEnterEvent(QDragEnterEvent* event)
{
    if (!interactive_ || CourseBarDrag::sourceIndex(event->mimeData(), dragScope_) < 0) {
        event->ignore();
        return;
    }
    insertion_ = insertionAt(event->position());
    updateAutoScroll(event->position());
    update();
    event->setDropAction(Qt::MoveAction);
    event->accept();
}

void CourseBarPreview::dragMoveEvent(QDragMoveEvent* event)
{
    if (!interactive_ || CourseBarDrag::sourceIndex(event->mimeData(), dragScope_) < 0) {
        event->ignore();
        return;
    }
    insertion_ = insertionAt(event->position());
    updateAutoScroll(event->position());
    update();
    event->setDropAction(Qt::MoveAction);
    event->accept();
}

void CourseBarPreview::dragLeaveEvent(QDragLeaveEvent* event)
{
    stopAutoScroll();
    if (insertion_ != -1) {
        insertion_ = -1;
        update();
    }
    event->accept();
}

void CourseBarPreview::dropEvent(QDropEvent* event)
{
    stopAutoScroll();
    if (!interactive_) {
        event->ignore();
        return;
    }
    const int from = CourseBarDrag::sourceIndex(event->mimeData(), dragScope_);
    if (from < 0) {
        event->ignore();
        return;
    }
    const int slot = insertionAt(event->position());
    int to = slot < hitRegions_.size()
        ? hitRegions_[slot].configIndex
        : (!hitRegions_.isEmpty() ? hitRegions_.last().configIndex + 1 : 0);
    if (from < to) --to;
    insertion_ = -1;
    update();
    event->setDropAction(Qt::MoveAction);
    event->accept();
    if (to >= 0 && from != to) emit componentMoved(from, to);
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
    drawStaticSample(p, rect().adjusted(5, 5, -5, -28), preset.appearance, 0, false, true);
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
