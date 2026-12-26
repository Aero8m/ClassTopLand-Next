#include "CourseBar.h"
#include "CourseBarStylePainter.h"
#include "CourseBarComponentRegistry.h"
#include <QSet>

#include "BuiltinComponents/CourseView/CourseView.h"
#include "BuiltinComponents/Countdown/Countdown.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include "../Core/Reminders/ReminderService.h"
#include "../Utils/LinuxWindow/LinuxWindowHelper.h"

#include <ElaScrollPageArea.h>
#include <QEvent>
#include <QGuiApplication>
#include <QFontMetrics>
#include <QLabel>
#include <QLoggingCategory>
#include <QPixmap>
#include <QPropertyAnimation>
#include <QResizeEvent>
#include <QScreen>
#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>
#include <QWindow>
#include <functional>
#include <utility>

// Drive Wayland layer-shell margin transitions from the compositor frame callback
// (QWindow::requestUpdate) so each step commits atomically at VSync cadence.
class CourseBarLayerAnimator final : public QObject
{
public:
    explicit CourseBarLayerAnimator(QWidget* target)
        : QObject(target), target_(target)
    {
        fallbackTimer_.setSingleShot(true);
        connect(&fallbackTimer_, &QTimer::timeout, this, [this] {
            if (!active_) return;
            if (!midpointFired_) {
                midpointFired_ = true;
                if (onMidpoint) onMidpoint();
            }
            if (onFrame) onFrame(endMargin_);
            stop();
            if (onFinished) onFinished();
        });
    }

    ~CourseBarLayerAnimator() override { stop(); }

    std::function<void(int margin)> onFrame;
    std::function<void()> onMidpoint;
    std::function<void()> onFinished;

    void start(int startMargin, int endMargin, int durationMs, const QEasingCurve& easing)
    {
        stop();
        if (!target_) return;
        QWindow* handle = target_->windowHandle();
        if (!handle) {
            if (onMidpoint) onMidpoint();
            if (onFrame) onFrame(endMargin);
            if (onFinished) onFinished();
            return;
        }
        startMargin_ = startMargin;
        endMargin_ = endMargin;
        durationMs_ = qMax(1, durationMs);
        easing_ = easing;
        midpointFired_ = false;
        active_ = true;
        watchedWindow_ = handle;
        handle->installEventFilter(this);
        elapsed_.start();
        fallbackTimer_.start(durationMs_ + 200);
        handle->requestUpdate();
    }

    void stop()
    {
        fallbackTimer_.stop();
        active_ = false;
        if (watchedWindow_) {
            watchedWindow_->removeEventFilter(this);
            watchedWindow_.clear();
        }
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (active_ && watched == watchedWindow_.data() && event->type() == QEvent::UpdateRequest) {
            const qint64 elapsedMs = elapsed_.elapsed();
            const qreal progress = qBound<qreal>(0.0, elapsedMs / qreal(durationMs_), 1.0);
            if (!midpointFired_ && elapsedMs >= durationMs_ / 2) {
                midpointFired_ = true;
                if (onMidpoint) onMidpoint();
            }
            const int margin = qRound(startMargin_ + (endMargin_ - startMargin_) * easing_.valueForProgress(progress));
            if (onFrame) onFrame(margin);
            if (progress >= 1.0) {
                stop();
                if (onFinished) onFinished();
            } else if (watchedWindow_) {
                watchedWindow_->requestUpdate();
            }
        }
        return QObject::eventFilter(watched, event);
    }

private:
    QWidget* target_ = nullptr;
    QPointer<QWindow> watchedWindow_;
    QElapsedTimer elapsed_;
    QTimer fallbackTimer_;
    QEasingCurve easing_;
    int startMargin_ = 0;
    int endMargin_ = 0;
    int durationMs_ = 700;
    bool midpointFired_ = false;
    bool active_ = false;
};

// Paint last on the translucent backing store. A native window mask is
// binary and would discard partially covered edge pixels at high DPI.
class CourseBarCornerClip final : public ElaScrollPageArea
{
public:
    explicit CourseBarCornerClip(QWidget* parent) : ElaScrollPageArea(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setFocusPolicy(Qt::NoFocus);
        hide();
    }

    // The backing store rounds to whole device pixels at fractional scales.
    // Keep straight edges on that same grid as the antialiased corner arcs.
    static QRectF pixelBounds(QSize size, qreal scale)
    {
        return QRectF(0, 0, qRound(size.width() * scale) / scale, qRound(size.height() * scale) / scale);
    }

    void setCorners(const QRect& bounds, qreal radius, bool dockedRight)
    {
        if (radius <= 0 || bounds.isEmpty()) {
            hide();
            return;
        }

        setFixedSize(bounds.size());
        const int extent = qCeil(radius) + 1;
        QRegion edges(0, 0, extent, height());
        if (!dockedRight) edges += QRect(width() - extent, 0, extent, height());
        setMask(edges.intersected(rect()));

        const auto aligned = pixelBounds(bounds.size(), devicePixelRatioF());
        outside_ = QPainterPath();
        outside_.addRect(aligned.adjusted(-1, -1, 1, 1));
        outside_.addPath(CourseBarStyle::shape(aligned, radius, dockedRight));
        outside_.setFillRule(Qt::OddEvenFill);
        show();
        raise();
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setCompositionMode(QPainter::CompositionMode_DestinationOut);
        p.fillPath(outside_, Qt::black);
    }

private:
    QPainterPath outside_;
};

namespace {
Q_LOGGING_CATEGORY(lcCourseBar, "ctx.coursebar")

CourseRefreshService* componentService(const ICourseBarComponent* component)
{
    if (auto* view = qobject_cast<const CourseView*>(component)) return view->refreshService();
    if (auto* countdown = qobject_cast<const Countdown*>(component)) return countdown->refreshService();
    return nullptr;
}

bool componentVisible(const ICourseBarComponent* component, bool collapsed)
{
    return component->isAvailable() && (!collapsed || component->keepVisibleWhenCollapsed());
}
} // namespace

CourseBar::CourseBar(QWidget* parent, CourseBarComponentRegistry* registry, CourseRefreshService* courses) : QWidget(parent), registry_(registry), courses_(courses)
{
    qCInfo(lcCourseBar) << "Initializing the course bar";
    // set config variable and profile variable
    config = ConfigManager::instance().config().courseBarConfig;
    if (registry_) config.appearance = registry_->displayAppearance(config.appearance);
    metrics_ = CourseBarMetrics(config);
    profile = ProfileManager::instance().profile();

    initUI();
    initNotifications();
    if (registry_) connect(registry_, &CourseBarComponentRegistry::appearancePreviewChanged,
                           this, &CourseBar::reloadAppearance);
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged,
            this, &CourseBar::refreshThemeColor);
    if (config.enable) initComponents();
    auto watchScreen = [this](QScreen* screen) {
        if (screen) {
            connect(screen, &QScreen::availableGeometryChanged,
                    this, &CourseBar::scheduleGeometryUpdate, Qt::UniqueConnection);
            connect(screen, &QScreen::geometryChanged,
                    this, &CourseBar::scheduleGeometryUpdate, Qt::UniqueConnection);
        }
        scheduleGeometryUpdate();
    };
    connect(qGuiApp, &QGuiApplication::primaryScreenChanged, this, watchScreen);
    connect(qGuiApp, &QGuiApplication::screenAdded, this, watchScreen);
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, [this] {
        QTimer::singleShot(0, this, &CourseBar::scheduleGeometryUpdate);
    });
    watchScreen(QGuiApplication::primaryScreen());
    updateBarGeometry();
}


CourseBar::~CourseBar()
{

}

void CourseBar::initUI()
{
    // init window properties
    setWindowFlags(Qt::WindowType::FramelessWindowHint | Qt::WindowType::WindowStaysOnTopHint | Qt::WindowType::Tool | Qt::WindowDoesNotAcceptFocus);
    setAttribute(Qt::WidgetAttribute::WA_TranslucentBackground,true);
    setAttribute(Qt::WidgetAttribute::WA_ShowWithoutActivating,true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Minimum);
    setFixedHeight(metrics_.height);
    LinuxWindowHelper::prepareWindow(this, LinuxWindowHelper::Role::CourseBar, QGuiApplication::primaryScreen());

    cornerClip_ = new CourseBarCornerClip(this);

    // init window layout
    mainLayout = new QHBoxLayout(this);
    mainLayout->setSizeConstraint(QLayout::SetNoConstraint);
    mainLayout->setSpacing(metrics_.leadingSpacing());
    mainLayout->setContentsMargins(0, 0, metrics_.rightMargin(), 0);
    setLayout(mainLayout);

    // init hide button
    hideButton = new QPushButton(this);
    hideButton->setObjectName(QStringLiteral("hideButton"));
    hideButton->setFixedSize(metrics_.handleWidth(), metrics_.height);
    mainLayout->addWidget(hideButton);
    // Account for the handle in the left inset, while retaining the normal
    // spacing between components (including when the first one is hidden).
    componentLayout_ = new QHBoxLayout;
    componentLayout_->setObjectName(QStringLiteral("courseBarComponentsLayout"));
    componentLayout_->setContentsMargins(0, 0, 0, 0);
    componentLayout_->setSpacing(metrics_.componentSpacing());
    mainLayout->addLayout(componentLayout_);

    hideAnimation_ = new QPropertyAnimation(this, "pos", this);
    hideAnimation_->setObjectName(QStringLiteral("presentationAnimation"));
    hideAnimation_->setDuration(700);
    hideAnimation_->setEasingCurve(QEasingCurve::InOutExpo);
    layerSlideAnimator_ = new CourseBarLayerAnimator(this);
    midpointTimer_ = new QTimer(this);
    midpointTimer_->setSingleShot(true);
    midpointTimer_->setTimerType(Qt::PreciseTimer);
    midpointTimer_->setInterval(hideAnimation_->duration() / 2);
    connect(hideButton, &QPushButton::clicked, this, &CourseBar::toggleCollapsed);
    const auto applyMidpoint = [this] {
        applyPresentation();
        resize(transitionWidth_, metrics_.height);
        mainLayout->activate();
    };
    connect(midpointTimer_, &QTimer::timeout, this, applyMidpoint);
    const auto finishPresentation = [this] {
        midpointTimer_->stop();
        transitioning_ = false;
        geometryUpdatePending_ = false;
        updateBarGeometry();
        showNextNotification();
    };
    connect(hideAnimation_, &QPropertyAnimation::finished, this, finishPresentation);
    layerSlideAnimator_->onFrame = [this](int margin) {
        if (LinuxWindowHelper::isLayerShellWindow(this)) {
            LinuxWindowHelper::updateLayerPlacement(
                this, Qt::TopEdge | Qt::RightEdge, QMargins(0, 0, margin, 0), QGuiApplication::primaryScreen());
        }
    };
    layerSlideAnimator_->onMidpoint = applyMidpoint;
    layerSlideAnimator_->onFinished = finishPresentation;
}

void CourseBar::initComponents()
{
    QSet<CourseRefreshService*> connectedSources;
    for (auto component : config.components)
    {
        bool addedComponent = false;
        if (!component.enabled) continue;
        if (registry_) {
            if (auto* created = registry_->create(component, courses_, this)) { componentLayout_->addWidget(created); components.append(created); addedComponent = true; }
        }
        else if (component.type == CourseBarComponentType::Date)
        {
            addedComponent = true;
            ICourseBarComponent* newComponent = new Date(this);
            componentLayout_->addWidget(newComponent);
            components.append(newComponent);
        }
        else if (component.type == CourseBarComponentType::CourseView)
        {
            auto* newComponent = new CourseView(this);
            componentLayout_->addWidget(newComponent);
            components.append(newComponent);
            addedComponent = true;
        }
        else if (component.type == CourseBarComponentType::Countdown)
        {
            auto* newComponent = new Countdown(this);
            componentLayout_->addWidget(newComponent);
            components.append(newComponent);
            addedComponent = true;
        }
        else if (component.type == CourseBarComponentType::TextTip)
        {
            auto* newComponent = new TextTip(this);
            newComponent->setText(component.text);
            componentLayout_->addWidget(newComponent);
            components.append(newComponent);
            addedComponent = true;
        }
        if (addedComponent)
        {
            components.last()->setKeepVisibleWhenCollapsed(component.keepVisibleWhenCollapsed);
            auto componentMetrics = metrics_;
            if (component.type == CourseBarComponentType::CourseView)
                componentMetrics.baseCourseSpacing = component.courseSpacing;
            components.last()->applyMetrics(componentMetrics);
            connect(components.last(), &ICourseBarComponent::preferredSizeChanged,
                    this, &CourseBar::scheduleGeometryUpdate);
            if (auto* service = componentService(components.last()); service && !connectedSources.contains(service)) {
                connectedSources.insert(service);
                disconnect(service, nullptr, this, nullptr);
                connect(service, &CourseRefreshService::tableChanged, this, &CourseBar::scheduleStatusChanged);
            }
            qCDebug(lcCourseBar) << "Added course bar component, type" << int(component.type);
        } else {
            qCWarning(lcCourseBar) << "Could not create course bar component, type" << int(component.type);
        }
    }
    if (components.isEmpty())
    {
        auto* newComponent = new TextTip(this);
        newComponent->setText("当前尚未添加组件");
        componentLayout_->addWidget(newComponent);
        components.append(newComponent);
        newComponent->applyMetrics(metrics_);
        connect(newComponent, &ICourseBarComponent::preferredSizeChanged,
                this, &CourseBar::scheduleGeometryUpdate);
    }
}


void CourseBar::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    updateShape();
    if (!LinuxWindowHelper::isLayerShellWindow(this))
        centerOnScreen();
    updateNotificationGeometry();
}

bool CourseBar::hasCourseViews() const
{
    if (!config.enable) return false;
    for (const auto* component : components)
        if (componentService(component)) return true;
    return false;
}

QString CourseBar::scheduleStatus() const
{
    if (!config.enable) return tr("课程条已关闭");
    for (auto* component : components) {
        auto* service = componentService(component);
        if (!service) continue;
        const auto& table = service->table();
        if (!table.valid) {
            if (table.error == QStringLiteral("Multiple week schedules match; select an explicit index"))
                return tr("多张课表匹配，请手动选择");
            if (table.error == QStringLiteral("Odd/even schedules require a week reference date"))
                return tr("请在档案编辑的“基本信息”中设置学期第一天");
            return tr("课表匹配失败：%1").arg(table.error);
        }
        if (table.name.isEmpty()) return tr("今日无匹配课表");
        if (table.classes.isEmpty()) return tr("%1 · 今日无课程").arg(table.name);
        return tr("%1 · 今日 %2 节").arg(table.name).arg(table.classes.size());
    }
    return tr("课程栏未启用");
}

void CourseBar::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    const auto bounds = CourseBarCornerClip::pixelBounds(size(), devicePixelRatioF());
    CourseBarStyle::frame(painter, bounds, metrics_, acrylic_, dockedRight_);
}

void CourseBar::syncBackdrop()
{
    const auto& bg = metrics_.appearance.background;
    const bool enabled = bg.mode == QStringLiteral("acrylic") && bg.opacity > 0;
    backdrop_.sync(this, enabled ? metrics_.radius(bg.radius) : 0, dockedRight_, enabled);
}

void CourseBar::updateShape()
{
    const qreal radius = metrics_.radius(metrics_.appearance.background.radius);
    if (LinuxWindowHelper::isX11() && !LinuxWindowHelper::isCompositingActive()) {
        if (cornerClip_) cornerClip_->hide();
        LinuxWindowHelper::applyRoundedMaskIfUncomposited(this, CourseBarStyle::shape(rect(), radius, dockedRight_));
        return;
    }
    if (!mask().isEmpty()) clearMask();
    if (cornerClip_)
        cornerClip_->setCorners(rect(), radius, dockedRight_);
}

void CourseBar::reloadAppearance()
{
    const auto& saved = ConfigManager::instance().config().courseBarConfig.appearance;
    const auto& appearance = registry_ ? registry_->displayAppearance(saved) : saved;
    if (config.appearance.toJson() == appearance.toJson()) return;
    const auto& previous = config.appearance.notification;
    const auto& next = appearance.notification;
    const bool notificationResized = previous.showIcon != next.showIcon ||
        previous.iconSize != next.iconSize || previous.fontSize != next.fontSize;
    config.appearance = appearance;
    if (metrics_.sameLayout(CourseBarMetrics(config))) {
        metrics_.appearance = config.appearance;
        if (notificationResized) {
            updateNotificationMetrics();
            updateNotificationGeometry();
            if (currentNotification_) scheduleGeometryUpdate();
        }
        for (auto* component : std::as_const(components)) {
            auto updated = component->metrics();
            updated.appearance = config.appearance;
            component->applyMetrics(updated);
        }
    } else {
        updateMetrics();
        updateNotificationGeometry();
        scheduleGeometryUpdate();
    }
    refreshThemeColor();
}

void CourseBar::reloadConfig()
{
    hideAnimation_->stop();
    if (layerSlideAnimator_) layerSlideAnimator_->stop();
    midpointTimer_->stop();
    transitioning_ = false;
    geometryUpdatePending_ = false;
    notificationAnimation_->stop();
    notificationTimer_->stop();
    notificationLayer_->hide();
    notificationPhase_ = NotificationPhase::Hidden;
    currentNotification_.reset();
    pendingNotifications_.clear();

    if (courses_) disconnect(courses_, nullptr, this, nullptr);
    for (auto* component : std::as_const(components)) {
        componentLayout_->removeWidget(component);
        delete component;
    }
    components.clear();
    config = ConfigManager::instance().config().courseBarConfig;
    if (registry_) config.appearance = registry_->displayAppearance(config.appearance);
    updateMetrics();
    refreshThemeColor();
    // A disabled bar has no running component services or queued notifications.
    if (config.enable) initComponents();
    updateBarGeometry();
    setVisible(config.enable);
    emit scheduleStatusChanged();
}

void CourseBar::reloadProfile()
{
    profile = ProfileManager::instance().profile();
    for (auto* component : components) {
        if (auto* service = componentService(component); service && service != courses_) service->reloadTable();
    }
    scheduleGeometryUpdate();
    emit scheduleStatusChanged();
}

bool CourseBar::event(QEvent* event)
{
    const bool result = QWidget::event(event);
    if (event->type() == QEvent::LayoutRequest) scheduleGeometryUpdate();
    switch (event->type()) {
    case QEvent::Move:
    case QEvent::Resize:
    case QEvent::Show:
    case QEvent::Hide:
    case QEvent::WindowStateChange:
    case QEvent::ZOrderChange:
        syncBackdrop();
        break;
    case QEvent::DevicePixelRatioChange:
        if (notificationIcon_) notificationIcon_->setPixmap(CourseBarStyle::notificationBell(metrics_, devicePixelRatioF()));
        updateShape();
        syncBackdrop();
        break;
    default:
        break;
    }
    return result;
}

void CourseBar::scheduleGeometryUpdate()
{
    if (geometryUpdatePending_) return;
    geometryUpdatePending_ = true;
    if (transitioning_) return;
    QTimer::singleShot(0, this, [this] {
        geometryUpdatePending_ = false;
        updateBarGeometry();
    });
}

void CourseBar::updateBarGeometry()
{
    if (transitioning_) {
        geometryUpdatePending_ = true;
        return;
    }
    QScreen* screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    applyPresentation();
    // Let the content extend beyond the screen; do not clamp or scroll courses.
    resize(barWidth(collapsed_), metrics_.height);
    mainLayout->activate();
    centerOnScreen();
}

void CourseBar::centerOnScreen()
{
    QScreen* screen = QGuiApplication::primaryScreen();
    if (transitioning_ || !screen) return;
    if (LinuxWindowHelper::isLayerShellWindow(this)) {
        LinuxWindowHelper::updateLayerPlacement(
            this, Qt::TopEdge | Qt::RightEdge, QMargins(0, 0, layerRightMargin(collapsed_, width()), 0), screen);
        return;
    }
    move(barPosition(collapsed_, width()));
}

int CourseBar::layerRightMargin(bool collapsed, int width) const
{
    if (collapsed) return 0;
    QScreen* screen = QGuiApplication::primaryScreen();
    if (!screen) return 0;
    return qMax(0, (screen->availableGeometry().width() - width) / 2);
}

QPoint CourseBar::barPosition(bool collapsed, int width) const
{
    QScreen* screen = QGuiApplication::primaryScreen();
    if (!screen) return pos();
    const QRect available = screen->availableGeometry();
    return QPoint(available.x() + (collapsed ? available.width() - width
        : (available.width() - width) / 2), available.y());
}

int CourseBar::barWidth(bool collapsed) const
{
    int width = hideButton->width();
    int count = 0;
    for (ICourseBarComponent* component : components) {
        if (!componentVisible(component, collapsed)) continue;
        width += component->sizeHint().width();
        ++count;
    }
    // A lone restore button must not leave an empty right margin.
    if (!collapsed || count > 0) width += metrics_.rightMargin();
    if (count > 0)
        width += mainLayout->spacing() + (count - 1) * componentLayout_->spacing();
    if (!collapsed && currentNotification_) width = qMax(width, notificationMinimumWidth());
    return qMax(1, width);
}

void CourseBar::applyPresentation()
{
    // Switch corners with the displayed content, even when both widths match.
    if (dockedRight_ != collapsed_) {
        dockedRight_ = collapsed_;
        updateShape();
        syncBackdrop();
        update();
    }
    bool hasContent = false;
    for (ICourseBarComponent* component : components) {
        const bool visible = componentVisible(component, collapsed_);
        component->setVisible(visible);
        hasContent |= visible;
    }
    mainLayout->setContentsMargins(0, 0, collapsed_ && !hasContent ? 0 : metrics_.rightMargin(), 0);
    hideButton->raise();
    if (notificationLayer_ && notificationPhase_ != NotificationPhase::Hidden)
        notificationLayer_->raise();
    if (cornerClip_ && cornerClip_->isVisible()) cornerClip_->raise();
}

void CourseBar::toggleCollapsed()
{
    if (transitioning_ || currentNotification_ || !QGuiApplication::primaryScreen()) return;
    updateBarGeometry();
    const bool previousCollapsed = collapsed_;
    const int previousWidth = width();
    collapsed_ = !collapsed_;
    transitionWidth_ = barWidth(collapsed_);
    transitioning_ = true;
    if (LinuxWindowHelper::isLayerShellWindow(this) && layerSlideAnimator_) {
        layerSlideAnimator_->start(
            layerRightMargin(previousCollapsed, previousWidth),
            layerRightMargin(collapsed_, transitionWidth_),
            hideAnimation_->duration(),
            hideAnimation_->easingCurve());
    } else {
        hideAnimation_->setStartValue(pos());
        hideAnimation_->setEndValue(barPosition(collapsed_, transitionWidth_));
        hideAnimation_->start();
        midpointTimer_->start();
    }
}

void CourseBar::refreshThemeColor()
{
    const auto& style = metrics_.appearance;
    const QColor tint = CourseBarStyle::background(metrics_);
    const bool blur = style.background.mode == QStringLiteral("acrylic") && tint.alpha() > 0 && style.background.radius == 0;
    if (blur || acrylic_) {
        const bool applied = GlassHelper::setAcrylic(this, blur, tint);
        if (!applied && acrylic_) GlassHelper::setAcrylic(this, false, {});
        acrylic_ = blur && applied;
    }
    updateShape();
    syncBackdrop();
    const auto handle = CourseBarStyle::color(style.handle.color, style.handle.opacity);
    hideButton->setStyleSheet(QStringLiteral("background: %1; border:none;").arg(handle.name(QColor::HexArgb)));
    notificationIcon_->setPixmap(CourseBarStyle::notificationBell(metrics_, devicePixelRatioF()));
    notificationLayer_->setStyleSheet(QStringLiteral("QWidget#notificationLayer { background: %1; }")
        .arg(CourseBarStyle::color(style.notification.color).name()));
    notificationText_->setStyleSheet(QStringLiteral("color: %1; background: transparent;")
        .arg(CourseBarStyle::color(style.notification.textColor).name()));
    update();
}

void CourseBar::initNotifications()
{
    // This is a sibling of all components, deliberately outside mainLayout.
    notificationLayer_ = new QWidget(this);
    notificationLayer_->setObjectName(QStringLiteral("notificationLayer"));
    notificationLayer_->setFocusPolicy(Qt::NoFocus);
    notificationLayout_ = new QHBoxLayout(notificationLayer_);
    notificationLayout_->setSizeConstraint(QLayout::SetNoConstraint);
    notificationIcon_ = new QLabel(notificationLayer_);
    notificationIcon_->setObjectName(QStringLiteral("notificationIcon"));
    notificationIcon_->setAlignment(Qt::AlignCenter);
    const QPixmap bell(QStringLiteral(":/res/images/ring.png"));
    if (bell.isNull()) {
        qCWarning(lcCourseBar) << "Could not load the notification bell resource";
    }
    notificationText_ = new QLabel(notificationLayer_);
    notificationText_->setObjectName(QStringLiteral("notificationText"));
    notificationText_->setAlignment(Qt::AlignCenter);
    notificationText_->setTextFormat(Qt::PlainText);
    notificationText_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    refreshThemeColor();
    notificationLayout_->addWidget(notificationIcon_);
    notificationLayout_->addWidget(notificationText_, 1);
    notificationLayer_->hide();
    updateMetrics();

    notificationAnimation_ = new QPropertyAnimation(notificationLayer_, "geometry", this);
    notificationAnimation_->setObjectName(QStringLiteral("notificationAnimation"));
    notificationAnimation_->setDuration(500);
    notificationAnimation_->setEasingCurve(QEasingCurve::OutExpo);
    notificationTimer_ = new QTimer(this);
    notificationTimer_->setObjectName(QStringLiteral("notificationTimer"));
    notificationTimer_->setSingleShot(true);
    notificationTimer_->setInterval(5000);
    connect(notificationTimer_, &QTimer::timeout, this, &CourseBar::dismissNotification);
    connect(notificationAnimation_, &QPropertyAnimation::finished, this, [this] {
        if (notificationPhase_ == NotificationPhase::Entering) {
            notificationPhase_ = NotificationPhase::Holding;
            notificationLayer_->setGeometry(rect());
            notificationTimer_->start(currentNotification_ ? currentNotification_->durationMs : 5000);
        } else if (notificationPhase_ == NotificationPhase::Leaving) {
            finishNotification();
        }
    });
}

void CourseBar::showNotification(const QString& message)
{
    showNotification(QStringList{message});
}

void CourseBar::showNotification(const QStringList& messages)
{
    Notification notification;
    for (const QString& message : messages) {
        if (!message.trimmed().isEmpty()) notification.messages.append(message);
    }
    if (!notification.messages.isEmpty()) enqueueNotification(notification);
}

void CourseBar::showReminder(const ReminderNotification& reminder)
{
    if (reminder.text.trimmed().isEmpty()) return;
    Notification notification;
    notification.durationMs = reminder.durationMs;
    notification.reminderKey = reminder.key;
    notification.reminderRevision = reminder.revision;
    notification.tableRevision = reminder.tableRevision;
    notification.eventKey = reminder.occurrence;
    notification.isRemote = reminder.isRemote;
    notification.messages = {reminder.text};
    enqueueNotification(notification);
}

void CourseBar::invalidateReminders(const QStringList& keys, bool dismissCurrent)
{
    const auto matches = [&](const Notification& n) {
        return !n.isRemote && !n.reminderKey.isEmpty() && (keys.contains(QStringLiteral("*")) || keys.contains(n.reminderKey));
    };
    for (qsizetype i = pendingNotifications_.size(); i > 0; --i)
        if (matches(pendingNotifications_[i - 1])) pendingNotifications_.removeAt(i - 1);
    if (dismissCurrent && currentNotification_ && matches(*currentNotification_)) finishNotification();
}

void CourseBar::enqueueNotification(const Notification& notification)
{
    if (!config.enable) return;
    // Multiple course components may publish the same course boundary.
    if (!notification.eventKey.isEmpty()) {
        if (currentNotification_ && currentNotification_->eventKey == notification.eventKey) return;
        for (const Notification& pending : pendingNotifications_)
            if (pending.eventKey == notification.eventKey) return;
    }
    pendingNotifications_.enqueue(notification);
    showNextNotification();
}

void CourseBar::showNextNotification()
{
    if (currentNotification_ || transitioning_) return;
    while (!pendingNotifications_.isEmpty()) {
        // Use animation completion to resume, without a nested event loop.
        if (collapsed_) {
            toggleCollapsed();
            return;
        }
        currentNotification_ = pendingNotifications_.dequeue();
        updateBarGeometry();
        selectNotificationText();
        notificationPhase_ = NotificationPhase::Entering;
        notificationAnimation_->setDirection(QAbstractAnimation::Forward);
        notificationAnimation_->setStartValue(notificationHiddenRect());
        notificationAnimation_->setEndValue(rect());
        notificationLayer_->setGeometry(notificationHiddenRect());
        notificationLayer_->show();
        notificationLayer_->raise();
        if (cornerClip_ && cornerClip_->isVisible()) cornerClip_->raise();
        notificationAnimation_->start();
        return;
    }
}

void CourseBar::dismissNotification()
{
    if (notificationPhase_ != NotificationPhase::Holding) return;
    notificationPhase_ = NotificationPhase::Leaving;
    notificationAnimation_->setStartValue(notificationHiddenRect());
    notificationAnimation_->setEndValue(rect());
    notificationAnimation_->setDirection(QAbstractAnimation::Backward);
    notificationAnimation_->start();
}

void CourseBar::finishNotification()
{
    notificationTimer_->stop();
    notificationAnimation_->stop();
    notificationLayer_->hide();
    notificationPhase_ = NotificationPhase::Hidden;
    currentNotification_.reset();
    updateBarGeometry();
    QTimer::singleShot(0, this, &CourseBar::showNextNotification);
}

void CourseBar::updateMetrics()
{
    metrics_ = CourseBarMetrics(config);
    setFixedHeight(metrics_.height);
    hideButton->setFixedSize(metrics_.handleWidth(), metrics_.height);
    mainLayout->setSpacing(metrics_.leadingSpacing());
    componentLayout_->setSpacing(metrics_.componentSpacing());
    updateNotificationMetrics();
    for (auto* component : std::as_const(components)) {
        auto componentMetrics = metrics_;
        componentMetrics.baseCourseSpacing = component->metrics().baseCourseSpacing;
        component->applyMetrics(componentMetrics);
    }
}

void CourseBar::updateNotificationMetrics()
{
    const int inset = metrics_.notificationInset();
    notificationLayout_->setContentsMargins(inset, 0, inset, 0);
    notificationLayout_->setSpacing(inset);
    const int iconSize = metrics_.notificationIconSize();
    notificationIcon_->setVisible(iconSize > 0);
    notificationIcon_->setFixedSize(iconSize, iconSize);
    notificationText_->setFont(metrics_.font(true));
    notificationText_->setContentsMargins(metrics_.textGuard(), 0, metrics_.textGuard(), 0);
}

int CourseBar::notificationMinimumWidth() const
{
    if (!currentNotification_) return 0;
    const QFontMetrics metrics(notificationText_->font());
    int textWidth = metrics.horizontalAdvance(currentNotification_->messages.first());
    for (const QString& message : currentNotification_->messages)
        textWidth = qMin(textWidth, metrics.horizontalAdvance(message));
    const int desired = metrics_.notificationPadding() + textWidth;
    const auto* targetScreen = QGuiApplication::primaryScreen();
    return targetScreen ? qMin(desired, targetScreen->availableGeometry().width()) : desired;
}

void CourseBar::selectNotificationText()
{
    if (!currentNotification_) return;
    const int available = width() - metrics_.notificationPadding();
    const QFontMetrics metrics(notificationText_->font());
    QString text = currentNotification_->messages.last();
    for (const QString& message : currentNotification_->messages) {
        if (metrics.horizontalAdvance(message) <= available) {
            text = message;
            break;
        }
    }
    notificationText_->setText(metrics.elidedText(text, Qt::ElideRight, qMax(0, available)));
    notificationText_->setToolTip(text);
}

QRect CourseBar::notificationHiddenRect() const
{
    return QRect((width() - height()) / 2, -metrics_.scaled(78), height(), height());
}

void CourseBar::updateNotificationGeometry()
{
    if (!notificationLayer_ || !currentNotification_) return;
    selectNotificationText();
    if (notificationPhase_ == NotificationPhase::Holding) {
        notificationLayer_->setGeometry(rect());
    } else if (notificationPhase_ == NotificationPhase::Entering || notificationPhase_ == NotificationPhase::Leaving) {
        const int time = notificationAnimation_->currentTime();
        notificationAnimation_->setStartValue(notificationHiddenRect());
        notificationAnimation_->setEndValue(rect());
        notificationAnimation_->setCurrentTime(time);
    }
    notificationLayer_->raise();
    if (cornerClip_ && cornerClip_->isVisible()) cornerClip_->raise();
}
