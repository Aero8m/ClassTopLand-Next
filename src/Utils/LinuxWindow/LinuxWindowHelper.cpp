#include "LinuxWindowHelper.h"

#include <QDateTime>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QLoggingCategory>
#include <QPolygon>
#include <QRegion>
#include <QStandardPaths>
#include <QTextStream>
#include <QVector>
#include <QWidget>
#include <QWindow>

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_LAYER_SHELL)
#include <LayerShellQt/Window>
#endif

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_X11)
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#ifdef None
#undef None
#endif
#ifdef Status
#undef Status
#endif
#ifdef Bool
#undef Bool
#endif
#endif

namespace LinuxWindowHelper
{
namespace
{
Q_LOGGING_CATEGORY(lcLinuxWindow, "ctx.linux.window")

constexpr char kLayerShellProp[] = "_ctl_layer_shell";
constexpr char kRoleProp[] = "_ctl_window_role";
constexpr char kX11FilterProp[] = "_ctl_x11_filter";

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_LAYER_SHELL)
LayerShellQt::Window::Anchors toLayerAnchors(Qt::Edges edges)
{
    LayerShellQt::Window::Anchors anchors = LayerShellQt::Window::AnchorNone;
    if (edges.testFlag(Qt::TopEdge))
        anchors |= LayerShellQt::Window::AnchorTop;
    if (edges.testFlag(Qt::BottomEdge))
        anchors |= LayerShellQt::Window::AnchorBottom;
    if (edges.testFlag(Qt::LeftEdge))
        anchors |= LayerShellQt::Window::AnchorLeft;
    if (edges.testFlag(Qt::RightEdge))
        anchors |= LayerShellQt::Window::AnchorRight;
    return anchors;
}

QString scopeForRole(Role role)
{
    switch (role)
    {
    case Role::CourseBar:
        return QStringLiteral("classtopland-coursebar");
    case Role::TrayPanel:
        return QStringLiteral("classtopland-tray-panel");
    case Role::DesktopCountdown:
        return QStringLiteral("classtopland-desktop-countdown");
    case Role::FullscreenOverlay:
        return QStringLiteral("classtopland-reminder");
    case Role::OnboardingOverlay:
        return QStringLiteral("classtopland-onboarding");
    }
    return QStringLiteral("classtopland-overlay");
}
#endif

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_X11)
Display* x11Display()
{
    if (!qGuiApp)
        return nullptr;
    auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>();
    return x11 ? x11->display() : nullptr;
}

void sendStateClientMessage(Display* display, ::Window window, ::Atom stateAtom, ::Atom value, bool add)
{
    if (!display || !window || !stateAtom || !value)
        return;
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = window;
    ev.xclient.message_type = stateAtom;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = add ? 1 : 0; // _NET_WM_STATE_ADD / _NET_WM_STATE_REMOVE
    ev.xclient.data.l[1] = static_cast<long>(value);
    ev.xclient.data.l[2] = 0;
    ev.xclient.data.l[3] = 1; // Normal application source indication
    ev.xclient.data.l[4] = 0;
    XSendEvent(display, DefaultRootWindow(display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
}

void setAllDesktops(Display* display, ::Window window)
{
    const ::Atom desktopAtom = XInternAtom(display, "_NET_WM_DESKTOP", False);
    if (!desktopAtom)
        return;
    const unsigned long allDesktops = 0xFFFFFFFFUL;
    XChangeProperty(display, window, desktopAtom, XA_CARDINAL, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(&allDesktops), 1);
    XEvent ev{};
    ev.xclient.type = ClientMessage;
    ev.xclient.window = window;
    ev.xclient.message_type = desktopAtom;
    ev.xclient.format = 32;
    ev.xclient.data.l[0] = static_cast<long>(allDesktops);
    ev.xclient.data.l[1] = 1;
    XSendEvent(display, DefaultRootWindow(display), False,
               SubstructureRedirectMask | SubstructureNotifyMask, &ev);
}

class X11HintFilter final : public QObject
{
public:
    explicit X11HintFilter(QWidget* target) : QObject(target), target_(target) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == target_ &&
            (event->type() == QEvent::Show || event->type() == QEvent::WinIdChange))
        {
            refreshX11Hints(target_);
        }
        return false;
    }

private:
    QWidget* target_ = nullptr;
};
#endif

} // namespace

Backend detectBackend()
{
#ifdef Q_OS_LINUX
    const QString platform = QGuiApplication::platformName().toLower();
    if (platform.contains(QLatin1String("wayland")))
    {
#ifdef CTX_HAVE_LAYER_SHELL
        return Backend::WaylandLayerShell;
#else
        return Backend::WaylandGeneric;
#endif
    }
    if (platform == QLatin1String("xcb") || platform == QLatin1String("x11"))
        return Backend::X11;
#endif
    return Backend::None;
}

bool isWayland()
{
#ifdef Q_OS_LINUX
    return QGuiApplication::platformName().toLower().contains(QLatin1String("wayland"));
#else
    return false;
#endif
}

bool isX11()
{
#ifdef Q_OS_LINUX
    const QString platform = QGuiApplication::platformName().toLower();
    return platform == QLatin1String("xcb") || platform == QLatin1String("x11");
#else
    return false;
#endif
}

bool isCompositingActive(bool forceRefresh)
{
#if defined(Q_OS_LINUX) && defined(CTX_HAVE_X11)
    if (!isX11())
        return true;

    static qint64 lastCheckMs = -1;
    static bool cachedValue = true;
    const qint64 nowMs = QDateTime::currentMSecsSinceEpoch();
    if (!forceRefresh && lastCheckMs >= 0 && (nowMs - lastCheckMs) < 500)
        return cachedValue;

    Display* display = x11Display();
    if (!display)
        return cachedValue;

    const int screenNum = DefaultScreen(display);
    const QByteArray atomName = QByteArray("_NET_WM_CM_S") + QByteArray::number(screenNum);
    const ::Atom cmAtom = XInternAtom(display, atomName.constData(), False);
    cachedValue = cmAtom && (XGetSelectionOwner(display, cmAtom) != 0);
    lastCheckMs = nowMs;
    return cachedValue;
#else
    Q_UNUSED(forceRefresh);
    return true;
#endif
}

bool canPositionGlobally()
{
    return !isWayland();
}

bool isCursorPositionReliable()
{
    return !isWayland();
}

bool isLayerShellWindow(const QWidget* widget)
{
    return widget && widget->property(kLayerShellProp).toBool();
}

void prepareWindow(QWidget* widget, Role role, QScreen* targetScreen)
{
    if (!widget)
        return;

    widget->setProperty(kRoleProp, static_cast<int>(role));

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_LAYER_SHELL)
    if (detectBackend() == Backend::WaylandLayerShell)
    {
        widget->setAttribute(Qt::WA_NativeWindow, true);
        widget->createWinId();
        QWindow* handle = widget->windowHandle();
        if (!handle)
        {
            qCWarning(lcLinuxWindow) << "Cannot obtain QWindow handle for LayerShell role" << static_cast<int>(role);
            return;
        }
        if (handle->isExposed())
        {
            qCWarning(lcLinuxWindow) << "LayerShell prepared after window exposure for role" << static_cast<int>(role);
        }
        if (targetScreen)
            handle->setScreen(targetScreen);

        auto* layer = LayerShellQt::Window::get(handle);
        if (!layer)
        {
            qCWarning(lcLinuxWindow) << "LayerShellQt::Window::get returned null";
            return;
        }
        layer->setScope(scopeForRole(role));
        layer->setCloseOnDismissed(false);
        if (targetScreen)
            layer->setScreen(targetScreen);
        else
            layer->setWantsToBeOnActiveScreen(false);

        switch (role)
        {
        case Role::CourseBar:
            layer->setLayer(LayerShellQt::Window::LayerTop);
            layer->setAnchors(LayerShellQt::Window::AnchorTop);
            layer->setExclusiveZone(0);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(false);
            break;
        case Role::TrayPanel:
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setAnchors(toLayerAnchors(detectKdePanelEdge(targetScreen)));
            layer->setExclusiveZone(0);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
            layer->setActivateOnShow(true);
            break;
        case Role::DesktopCountdown:
            layer->setLayer(LayerShellQt::Window::LayerBottom);
            layer->setAnchors(toLayerAnchors(Qt::BottomEdge | Qt::RightEdge));
            layer->setExclusiveZone(-1);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityNone);
            layer->setActivateOnShow(false);
            break;
        case Role::FullscreenOverlay:
        case Role::OnboardingOverlay:
            layer->setLayer(LayerShellQt::Window::LayerOverlay);
            layer->setAnchors(toLayerAnchors(Qt::TopEdge | Qt::BottomEdge | Qt::LeftEdge | Qt::RightEdge));
            layer->setExclusiveZone(-1);
            layer->setKeyboardInteractivity(LayerShellQt::Window::KeyboardInteractivityOnDemand);
            layer->setActivateOnShow(true);
            break;
        }
        widget->setProperty(kLayerShellProp, true);
        return;
    }
#endif

#if defined(Q_OS_LINUX) && defined(CTX_HAVE_X11)
    if (isX11())
    {
        if (!widget->property(kX11FilterProp).toBool())
        {
            widget->setProperty(kX11FilterProp, true);
            widget->installEventFilter(new X11HintFilter(widget));
        }
        if (widget->testAttribute(Qt::WA_WState_Created))
            refreshX11Hints(widget);
    }
#else
    Q_UNUSED(targetScreen);
#endif
}

void updateLayerPlacement(QWidget* widget, Qt::Edges anchors, const QMargins& margins,
                          QScreen* screen, const QSize& desiredSize)
{
#if defined(Q_OS_LINUX) && defined(CTX_HAVE_LAYER_SHELL)
    if (!isLayerShellWindow(widget))
        return;
    QWindow* handle = widget->windowHandle();
    if (!handle)
        return;
    auto* layer = LayerShellQt::Window::get(handle);
    if (!layer)
        return;
    const LayerShellQt::Window::Anchors newAnchors = toLayerAnchors(anchors);
    const bool screenChanged = (screen && layer->screen() != screen);
    const bool anchorsChanged = (layer->anchors() != newAnchors);
    const bool marginsChanged = (layer->margins() != margins);
    const bool sizeChanged = (desiredSize.isValid() && layer->desiredSize() != desiredSize);
    if (screenChanged)
    {
        handle->setScreen(screen);
        layer->setScreen(screen);
    }
    if (anchorsChanged)
        layer->setAnchors(newAnchors);
    if (marginsChanged)
        layer->setMargins(margins);
    if (sizeChanged)
        layer->setDesiredSize(desiredSize);
    // LayerShellQt sends zwlr_layer_surface_v1 requests without calling
    // wl_surface.commit(); schedule a minimal repaint so QtWayland commits them.
    if ((anchorsChanged || marginsChanged || sizeChanged) && handle->isExposed())
        widget->update(0, 0, 1, 1);
#else
    Q_UNUSED(widget);
    Q_UNUSED(anchors);
    Q_UNUSED(margins);
    Q_UNUSED(screen);
    Q_UNUSED(desiredSize);
#endif
}

void refreshX11Hints(QWidget* widget)
{
#if defined(Q_OS_LINUX) && defined(CTX_HAVE_X11)
    if (!widget || !isX11() || !widget->testAttribute(Qt::WA_WState_Created))
        return;
    const QVariant roleVar = widget->property(kRoleProp);
    if (!roleVar.isValid())
        return;
    const Role role = static_cast<Role>(roleVar.toInt());
    Display* display = x11Display();
    if (!display)
        return;
    const ::Window win = static_cast<::Window>(widget->winId());
    if (!win)
        return;

    const ::Atom stateAtom = XInternAtom(display, "_NET_WM_STATE", False);
    const ::Atom skipTaskbar = XInternAtom(display, "_NET_WM_STATE_SKIP_TASKBAR", False);
    const ::Atom skipPager = XInternAtom(display, "_NET_WM_STATE_SKIP_PAGER", False);
    const ::Atom sticky = XInternAtom(display, "_NET_WM_STATE_STICKY", False);
    const ::Atom above = XInternAtom(display, "_NET_WM_STATE_ABOVE", False);
    const ::Atom below = XInternAtom(display, "_NET_WM_STATE_BELOW", False);
    const ::Atom fullscreen = XInternAtom(display, "_NET_WM_STATE_FULLSCREEN", False);

    const bool putBelow = (role == Role::DesktopCountdown);
    const bool putFullscreen = (role == Role::OnboardingOverlay);
    QVector<::Atom> states;
    states << skipTaskbar << skipPager << sticky << (putBelow ? below : above);
    if (putFullscreen && fullscreen)
        states << fullscreen;
    XChangeProperty(display, win, stateAtom, XA_ATOM, 32, PropModeReplace,
                    reinterpret_cast<const unsigned char*>(states.constData()), states.size());

    sendStateClientMessage(display, win, stateAtom, skipTaskbar, true);
    sendStateClientMessage(display, win, stateAtom, skipPager, true);
    sendStateClientMessage(display, win, stateAtom, sticky, true);
    sendStateClientMessage(display, win, stateAtom, putBelow ? above : below, false);
    sendStateClientMessage(display, win, stateAtom, putBelow ? below : above, true);
    if (putFullscreen && fullscreen)
        sendStateClientMessage(display, win, stateAtom, fullscreen, true);
    setAllDesktops(display, win);
    XFlush(display);
#else
    Q_UNUSED(widget);
#endif
}

Qt::Edges detectKdePanelEdge(QScreen* screen)
{
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString appletsPath = QDir(configDir).filePath(QStringLiteral("plasma-org.kde.plasma.desktop-appletsrc"));
    QFile file(appletsPath);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text))
        return Qt::BottomEdge | Qt::RightEdge;

    const int targetScreenIndex = screen ? QGuiApplication::screens().indexOf(screen) : -1;

    struct PanelInfo
    {
        int location = -1;
        int lastScreen = -1;
        bool isPanel = false;
    };

    PanelInfo current;
    bool inContainment = false;
    int firstLocation = -1;
    int matchedLocation = -1;

    const auto flushCurrent = [&] {
        if (current.isPanel && current.location >= 3 && current.location <= 6)
        {
            if (firstLocation < 0)
                firstLocation = current.location;
            if (targetScreenIndex >= 0 && current.lastScreen == targetScreenIndex && matchedLocation < 0)
                matchedLocation = current.location;
        }
        current = {};
    };

    QTextStream stream(&file);
    while (!stream.atEnd())
    {
        const QString line = stream.readLine().trimmed();
        if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']')))
        {
            flushCurrent();
            // Match top-level [Containments][<id>] only (not sub-sections like Applets or Configuration).
            const int bracketCount = line.count(QLatin1Char('['));
            inContainment = (bracketCount == 2 && line.startsWith(QLatin1String("[Containments][")));
            continue;
        }
        if (!inContainment)
            continue;
        if (line.startsWith(QLatin1String("plugin=")))
        {
            const QString plugin = line.mid(7).trimmed();
            current.isPanel = (plugin == QLatin1String("org.kde.panel"));
        }
        else if (line.startsWith(QLatin1String("location=")))
        {
            bool ok = false;
            const int value = line.mid(9).trimmed().toInt(&ok);
            if (ok)
                current.location = value;
        }
        else if (line.startsWith(QLatin1String("lastScreen=")))
        {
            bool ok = false;
            const int value = line.mid(11).trimmed().toInt(&ok);
            if (ok)
                current.lastScreen = value;
        }
    }
    flushCurrent();

    const int chosen = matchedLocation >= 0 ? matchedLocation : firstLocation;
    switch (chosen)
    {
    case 3: // Top
        return Qt::TopEdge | Qt::RightEdge;
    case 5: // Left
        return Qt::BottomEdge | Qt::LeftEdge;
    case 4: // Bottom
    case 6: // Right
    default:
        return Qt::BottomEdge | Qt::RightEdge;
    }
}

QPoint defaultScreenPosition(const QSize& windowSize, QScreen* screen, int gap)
{
    QScreen* resolved = screen ? screen : QGuiApplication::primaryScreen();
    if (!resolved)
        return QPoint(gap, gap);
    const QRect avail = resolved->availableGeometry();
    const Qt::Edges edges = detectKdePanelEdge(resolved);
    const int x = edges.testFlag(Qt::LeftEdge)
                      ? avail.left() + gap
                      : avail.right() - windowSize.width() - gap + 1;
    const int y = edges.testFlag(Qt::TopEdge)
                      ? avail.top() + gap
                      : avail.bottom() - windowSize.height() - gap + 1;
    return QPoint(qBound(avail.left(), x, qMax(avail.left(), avail.right() - windowSize.width() + 1)),
                  qBound(avail.top(), y, qMax(avail.top(), avail.bottom() - windowSize.height() + 1)));
}

void applyRoundedMaskIfUncomposited(QWidget* widget, const QPainterPath& shape)
{
    if (!widget)
        return;
    if (isCompositingActive())
    {
        if (!widget->mask().isEmpty())
            widget->clearMask();
        return;
    }
    const QPolygon polygon = shape.toFillPolygon().toPolygon();
    if (!polygon.isEmpty())
        widget->setMask(QRegion(polygon));
}

void applyRoundedMaskIfUncomposited(QWidget* widget, qreal radius)
{
    if (!widget)
        return;
    if (isCompositingActive())
    {
        if (!widget->mask().isEmpty())
            widget->clearMask();
        return;
    }
    QPainterPath path;
    path.addRoundedRect(QRectF(widget->rect()), radius, radius);
    applyRoundedMaskIfUncomposited(widget, path);
}

void applyAlphaMaskIfUncomposited(QWidget* widget, const QImage& image)
{
    if (!widget)
        return;
    if (isCompositingActive())
    {
        if (!widget->mask().isEmpty())
            widget->clearMask();
        return;
    }
    if (image.isNull())
    {
        widget->clearMask();
        return;
    }
    const QImage alpha = image.convertToFormat(QImage::Format_ARGB32);
    const qreal dpr = alpha.devicePixelRatio() > 0.0 ? alpha.devicePixelRatio() : 1.0;
    const int logicalW = qMax(1, qRound(alpha.width() / dpr));
    const int logicalH = qMax(1, qRound(alpha.height() / dpr));
    QImage scaled = (alpha.width() == logicalW && alpha.height() == logicalH)
                        ? alpha
                        : alpha.scaled(logicalW, logicalH, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    QVector<QRect> rects;
    rects.reserve(scaled.height());
    for (int y = 0; y < scaled.height(); ++y)
    {
        const auto* row = reinterpret_cast<const QRgb*>(scaled.constScanLine(y));
        int runStart = -1;
        for (int x = 0; x < scaled.width(); ++x)
        {
            const bool opaque = qAlpha(row[x]) > 48;
            if (opaque && runStart < 0)
            {
                runStart = x;
            }
            else if (!opaque && runStart >= 0)
            {
                rects.append(QRect(runStart, y, x - runStart, 1));
                runStart = -1;
            }
        }
        if (runStart >= 0)
            rects.append(QRect(runStart, y, scaled.width() - runStart, 1));
    }
    QRegion region;
    if (!rects.isEmpty())
        region.setRects(rects.constData(), static_cast<int>(rects.size()));
    widget->setMask(region);
}

} // namespace LinuxWindowHelper
