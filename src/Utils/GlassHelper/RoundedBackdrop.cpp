#include "RoundedBackdrop.h"

#if defined(_WIN32) && __has_include(<windows.ui.composition.interop.h>)
#define CTL_COMPOSITION_BACKDROP
#include <windows.h>
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <wrl/client.h>
#include <wrl/wrappers/corewrappers.h>
#include <windows.system.h>
#include <windows.ui.composition.h>
#include <windows.ui.composition.desktop.h>
#include <windows.ui.composition.interop.h>
#endif

#include <QWidget>
#include "../../Core/ApplicationServices.h"
#include <QDebug>

#if defined(__linux__)
#include "../LinuxWindow/LinuxWindowHelper.h"
#include <QGuiApplication>
#include <QImage>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QRegion>
#include <QTimer>
#include <QVector>
#include <QWindow>
#include <QtMath>
#ifdef CTX_HAVE_KWINDOWSYSTEM
#include <KWindowEffects>
#endif
#ifdef CTX_HAVE_X11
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
#endif

#ifdef CTL_COMPOSITION_BACKDROP
namespace {
using Microsoft::WRL::ComPtr;
using Microsoft::WRL::Wrappers::HStringReference;
namespace Composition = ABI::Windows::UI::Composition;
namespace SystemUI = ABI::Windows::System;

void check(HRESULT hr)
{
    if (FAILED(hr)) throw hr;
}

template<class To, class From>
ComPtr<To> query(const ComPtr<From>& from)
{
    ComPtr<To> result;
    check(from.As(&result));
    return result;
}

void ensureDispatcher()
{
    ComPtr<SystemUI::IDispatcherQueueStatics> factory;
    check(RoGetActivationFactory(HStringReference(RuntimeClass_Windows_System_DispatcherQueue).Get(),
                                 IID_PPV_ARGS(&factory)));
    ComPtr<SystemUI::IDispatcherQueue> queue;
    check(factory->GetForCurrentThread(&queue));
    if (queue) return;
    // A thread can have only one dispatcher. Keep it alive between presets.
    struct Dispatcher final : QObject {
        ComPtr<SystemUI::IDispatcherQueueController> controller;
    };
    auto dispatcher = std::make_unique<Dispatcher>();
    check(CreateDispatcherQueueController({sizeof(DispatcherQueueOptions), DQTYPE_THREAD_CURRENT, DQTAT_COM_STA},
                                          &dispatcher->controller));
    ApplicationServices::own(dispatcher.release());
}
}

struct RoundedBackdrop::Impl
{
    HWND window = nullptr;
    int lastWidth = 0, lastHeight = 0;
    float lastRadius = 0;
    bool lastDockedRight = false;
    ComPtr<Composition::ICompositor> compositor;
    ComPtr<Composition::ICompositionTarget> target;
    ComPtr<Composition::IVisual> visual;
    ComPtr<Composition::ICompositionRoundedRectangleGeometry> geometry;

    ~Impl()
    {
        target = nullptr;
        if (window) DestroyWindow(window);
    }

    void initialize()
    {
        ensureDispatcher();
        ComPtr<IInspectable> instance;
        check(RoActivateInstance(HStringReference(RuntimeClass_Windows_UI_Composition_Compositor).Get(), &instance));
        compositor = query<Composition::ICompositor>(instance);
        window = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW |
                                 WS_EX_TRANSPARENT | WS_EX_TOPMOST, L"STATIC", L"", WS_POPUP,
                                 0, 0, 0, 0, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window) throw HRESULT_FROM_WIN32(GetLastError());
        // DWMWA_USE_HOSTBACKDROPBRUSH (Windows 11). Never fall back to a
        // rectangular accent behind a rounded bar on unsupported systems.
        const BOOL enabled = TRUE;
        check(DwmSetWindowAttribute(window, 17, &enabled, sizeof(enabled)));
        ComPtr<Composition::Desktop::IDesktopWindowTarget> desktop;
        check(query<Composition::Desktop::ICompositorDesktopInterop>(compositor)
                  ->CreateDesktopWindowTarget(window, FALSE, &desktop));
        target = query<Composition::ICompositionTarget>(desktop);
        ComPtr<Composition::ISpriteVisual> sprite;
        check(compositor->CreateSpriteVisual(&sprite));
        visual = query<Composition::IVisual>(sprite);
        ComPtr<Composition::ICompositionBackdropBrush> brush;
        check(query<Composition::ICompositor3>(compositor)->CreateHostBackdropBrush(&brush));
        check(sprite->put_Brush(query<Composition::ICompositionBrush>(brush).Get()));
        check(query<Composition::ICompositor5>(compositor)->CreateRoundedRectangleGeometry(&geometry));
        ComPtr<Composition::ICompositionGeometricClip> clip;
        check(query<Composition::ICompositor6>(compositor)->CreateGeometricClipWithGeometry(
            query<Composition::ICompositionGeometry>(geometry).Get(), &clip));
        check(visual->put_Clip(query<Composition::ICompositionClip>(clip).Get()));
        check(target->put_Root(visual.Get()));
    }

    void position(HWND bar, float radius, bool dockedRight)
    {
        RECT rect{};
        if (!GetWindowRect(bar, &rect)) throw HRESULT_FROM_WIN32(GetLastError());
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0) {
            ShowWindow(window, SW_HIDE);
            return;
        }
        radius = qMin(radius, qMin(dockedRight ? float(width) : width * .5f, height * .5f));
        if (width != lastWidth || height != lastHeight || radius != lastRadius || dockedRight != lastDockedRight) {
            // Extend only the clip past the docked edge. The sprite and HWND
            // retain their actual size, so only the left arcs remain visible.
            const int extension = dockedRight ? qCeil(radius) : 0;
            const ABI::Windows::Foundation::Numerics::Vector2 size{float(width), float(height)};
            check(geometry->put_Size({size.X + extension, size.Y}));
            check(geometry->put_CornerRadius({radius, radius}));
            check(visual->put_Size(size));
            // The visual clip does not affect native hit testing. Let clicks in
            // the transparent corners reach the window beneath the bar.
            // Keep the binary hit region just outside the geometric clip's
            // antialiasing fringe. Units here are physical pixels.
            const int diameter = qMax(1, qRound(2 * radius) - 4);
            HRGN region = CreateRoundRectRgn(0, 0, width + extension + 1, height + 1, diameter, diameter);
            if (!region) throw E_OUTOFMEMORY;
            if (dockedRight) {
                HRGN bounds = CreateRectRgn(0, 0, width, height);
                const bool clipped = bounds && CombineRgn(region, region, bounds, RGN_AND) != ERROR;
                if (bounds) DeleteObject(bounds);
                if (!clipped) {
                    DeleteObject(region);
                    throw E_FAIL;
                }
            }
            if (!SetWindowRgn(window, region, TRUE)) {
                DeleteObject(region);
                throw E_FAIL;
            }
            lastWidth = width;
            lastHeight = height;
            lastRadius = radius;
            lastDockedRight = dockedRight;
        }
        if (!SetWindowPos(window, bar, rect.left, rect.top, width, height,
                          SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOOWNERZORDER))
            throw HRESULT_FROM_WIN32(GetLastError());
    }
};
#elif defined(__linux__)
namespace {
QPainterPath roundedBarShape(const QRectF& rect, qreal radius, bool dockedRight)
{
    QPainterPath path;
    if (dockedRight && radius > 0 && !rect.isEmpty()) {
        const qreal r = qMin(radius, qMin(rect.width(), rect.height() / 2.0));
        path.moveTo(rect.topRight());
        path.lineTo(rect.left() + r, rect.top());
        path.arcTo(rect.left(), rect.top(), 2 * r, 2 * r, 90, 90);
        path.lineTo(rect.left(), rect.bottom() - r);
        path.arcTo(rect.left(), rect.bottom() - 2 * r, 2 * r, 2 * r, 180, 90);
        path.lineTo(rect.bottomRight());
        path.closeSubpath();
        return path;
    }
    path.addRoundedRect(rect, radius, radius);
    return path;
}

QRegion buildBlurRegion(const QSize& size, qreal radius, bool dockedRight)
{
    if (size.isEmpty() || radius <= 0.0)
        return {};
    const qreal clampedRadius = qMin(radius, qMin(dockedRight ? qreal(size.width()) : size.width() / 2.0,
                                                  size.height() / 2.0));
    QImage mask(size, QImage::Format_Grayscale8);
    mask.fill(0);
    {
        QPainter painter(&mask);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawPath(roundedBarShape(QRectF(QPointF(0, 0), QSizeF(size)), clampedRadius, dockedRight));
    }
    QRegion region;
    constexpr uchar kCoverageThreshold = 180;
    for (int y = 0; y < size.height(); ++y) {
        const uchar* row = mask.constScanLine(y);
        int x = 0;
        while (x < size.width()) {
            while (x < size.width() && row[x] < kCoverageThreshold)
                ++x;
            if (x >= size.width())
                break;
            const int start = x;
            while (x < size.width() && row[x] >= kCoverageThreshold)
                ++x;
            region += QRect(start, y, x - start, 1);
        }
    }
    return region;
}

#ifdef CTX_HAVE_X11
void setX11BlurRegion(QWidget* bar, bool enabled, const QRegion& logicalRegion)
{
    if (!bar || !LinuxWindowHelper::isX11())
        return;
    auto* x11 = qGuiApp ? qGuiApp->nativeInterface<QNativeInterface::QX11Application>() : nullptr;
    Display* display = x11 ? x11->display() : nullptr;
    if (!display)
        return;
    const ::Window window = static_cast<::Window>(bar->winId());
    if (!window)
        return;
    const ::Atom blurAtom = XInternAtom(display, "_KDE_NET_WM_BLUR_BEHIND_REGION", False);
    if (!blurAtom)
        return;
    if (!enabled) {
        XDeleteProperty(display, window, blurAtom);
        XFlush(display);
        return;
    }
    if (logicalRegion.isEmpty()) {
        // KWin treats an empty CARDINAL property (0 elements) as blurring the whole window.
        XChangeProperty(display, window, blurAtom, XA_CARDINAL, 32, PropModeReplace, nullptr, 0);
        XFlush(display);
        return;
    }
    const qreal dpr = qMax<qreal>(1.0, bar->devicePixelRatioF());
    QVector<unsigned long> rects;
    rects.reserve(logicalRegion.rectCount() * 4);
    for (const QRect& r : logicalRegion) {
        const int x = qRound(r.x() * dpr);
        const int y = qRound(r.y() * dpr);
        const int w = qMax(0, qRound((r.x() + r.width()) * dpr) - x);
        const int h = qMax(0, qRound((r.y() + r.height()) * dpr) - y);
        if (w <= 0 || h <= 0)
            continue;
        rects.push_back(static_cast<unsigned long>(x));
        rects.push_back(static_cast<unsigned long>(y));
        rects.push_back(static_cast<unsigned long>(w));
        rects.push_back(static_cast<unsigned long>(h));
    }
    if (rects.isEmpty()) {
        XDeleteProperty(display, window, blurAtom);
    } else {
        XChangeProperty(display, window, blurAtom, XA_CARDINAL, 32, PropModeReplace,
                        reinterpret_cast<const unsigned char*>(rects.constData()),
                        static_cast<int>(rects.size()));
    }
    XFlush(display);
}
#endif
} // namespace

struct RoundedBackdrop::Impl
{
    QPointer<QWindow> lastWindow;
    QPointer<QWidget> lastWidget;
    QSize lastSize;
    qreal lastRadius = -1.0;
    qreal lastDpr = 0.0;
    bool lastDockedRight = false;
    bool lastEnabled = false;
    bool lastCompositing = false;
    bool usedKWindowSystem = false;

    ~Impl()
    {
        if (lastEnabled)
            clear();
    }

    void clear()
    {
#ifdef CTX_HAVE_KWINDOWSYSTEM
        if (usedKWindowSystem && lastWindow) {
            KWindowEffects::enableBlurBehind(lastWindow.data(), false);
            KWindowEffects::enableBackgroundContrast(lastWindow.data(), false);
            if (lastWidget && lastWidget->isVisible() && LinuxWindowHelper::isWayland())
                lastWidget->update(0, 0, 1, 1);
        }
#endif
#ifdef CTX_HAVE_X11
        if (!usedKWindowSystem && lastWidget && lastWidget->internalWinId() != 0)
            setX11BlurRegion(lastWidget.data(), false, {});
#endif
        lastEnabled = false;
        usedKWindowSystem = false;
        lastSize = {};
        lastRadius = -1.0;
        lastDpr = 0.0;
    }

    void apply(QWidget* bar, double radius, bool dockedRight, bool enabled)
    {
        if (!bar)
            return;
        QWindow* window = bar->windowHandle();
        const bool compositing = !LinuxWindowHelper::isX11() || LinuxWindowHelper::isCompositingActive();
        const bool active = enabled && bar->isVisible() && !bar->isMinimized() && compositing && window != nullptr;

        if (!active) {
            if (lastEnabled || lastWindow != window) {
                clear();
                lastWindow = window;
                lastWidget = bar;
                lastCompositing = compositing;
            }
            return;
        }

        const QSize size = bar->size();
        const qreal dpr = bar->devicePixelRatioF();
        const qreal normalizedRadius = qMax<qreal>(0.0, radius);
        if (lastEnabled && lastWindow == window && lastSize == size && qFuzzyCompare(lastRadius + 1.0, normalizedRadius + 1.0)
            && qFuzzyCompare(lastDpr, dpr) && lastDockedRight == dockedRight && lastCompositing == compositing) {
            return;
        }

        if (lastWindow && lastWindow != window && lastEnabled)
            clear();

        const QRegion region = buildBlurRegion(size, normalizedRadius, dockedRight);
        bool applied = false;
        bool deferredWaylandCommit = false;
#ifdef CTX_HAVE_KWINDOWSYSTEM
        const bool blurAvailable = KWindowEffects::isEffectAvailable(KWindowEffects::BlurBehind);
        if (blurAvailable || LinuxWindowHelper::isWayland()) {
            deferredWaylandCommit = LinuxWindowHelper::isWayland() && !blurAvailable;
            KWindowEffects::enableBlurBehind(window, true, region);
            if (KWindowEffects::isEffectAvailable(KWindowEffects::BackgroundContrast)) {
                KWindowEffects::enableBackgroundContrast(window, true, 1.05, 1.0, 1.25, region);
            } else {
                KWindowEffects::enableBackgroundContrast(window, false);
            }
            applied = true;
            usedKWindowSystem = true;
        }
#endif
#ifdef CTX_HAVE_X11
        if (!applied && LinuxWindowHelper::isX11()) {
            setX11BlurRegion(bar, true, region);
            applied = true;
            usedKWindowSystem = false;
        }
#endif
        lastWindow = window;
        lastWidget = bar;
        lastSize = size;
        lastRadius = normalizedRadius;
        lastDpr = dpr;
        lastDockedRight = dockedRight;
        lastCompositing = compositing;
        lastEnabled = applied;
        if (applied && LinuxWindowHelper::isWayland()) {
            bar->update(0, 0, 1, 1);
            if (deferredWaylandCommit) {
                // On the first Wayland call, KF6WindowSystem binds ext_background_effect_manager_v1
                // asynchronously and queues set_blur_region until capabilities arrive; trigger one
                // follow-up commit so the pending blur region takes effect immediately.
                QPointer<QWidget> target(bar);
                QTimer::singleShot(50, bar, [target] {
                    if (target && target->isVisible())
                        target->update(0, 0, 1, 1);
                });
            }
        }
    }
};
#else
struct RoundedBackdrop::Impl {};
#endif

RoundedBackdrop::RoundedBackdrop() = default;
RoundedBackdrop::~RoundedBackdrop() = default;

void RoundedBackdrop::sync(QWidget* bar, double radius, bool dockedRight, bool enabled)
{
#ifdef CTL_COMPOSITION_BACKDROP
    if (unavailable_) return;
    if (!enabled || radius <= 0 || !bar->isVisible() || bar->isMinimized()) {
        if (impl_) ShowWindow(impl_->window, SW_HIDE);
        return;
    }
    try {
        if (!impl_) {
            impl_ = std::make_unique<Impl>();
            impl_->initialize();
        }
        impl_->position(reinterpret_cast<HWND>(bar->winId()), float(radius * bar->devicePixelRatioF()), dockedRight);
    } catch (HRESULT error) {
        unavailable_ = true;
        impl_.reset();
        qWarning() << "Rounded backdrop unavailable, using tint only:" << Qt::hex << error;
    }
#elif defined(__linux__)
    if (unavailable_ || !bar) return;
    if (!impl_) {
        if (!enabled || !bar->isVisible() || bar->isMinimized())
            return;
        impl_ = std::make_unique<Impl>();
    }
    impl_->apply(bar, radius, dockedRight, enabled);
#else
    Q_UNUSED(bar)
    Q_UNUSED(radius)
    Q_UNUSED(dockedRight)
    Q_UNUSED(enabled)
#endif
}
