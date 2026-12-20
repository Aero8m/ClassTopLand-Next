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
#else
struct RoundedBackdrop::Impl {};
#endif

RoundedBackdrop::RoundedBackdrop() = default;
RoundedBackdrop::~RoundedBackdrop() = default;

void RoundedBackdrop::sync(QWidget* bar, double radius, bool dockedRight)
{
#ifdef CTL_COMPOSITION_BACKDROP
    if (unavailable_) return;
    if (radius <= 0 || !bar->isVisible() || bar->isMinimized()) {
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
#else
    Q_UNUSED(bar)
    Q_UNUSED(radius)
    Q_UNUSED(dockedRight)
#endif
}
