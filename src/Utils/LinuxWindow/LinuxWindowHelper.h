#ifndef CLASSTOPLAND_NEXT_LINUXWINDOWHELPER_H
#define CLASSTOPLAND_NEXT_LINUXWINDOWHELPER_H

#include <QMargins>
#include <QPainterPath>
#include <QPoint>
#include <QScreen>
#include <QSize>
#include <Qt>

class QWidget;

namespace LinuxWindowHelper
{
enum class Backend
{
    None,
    X11,
    WaylandLayerShell,
    WaylandGeneric
};

enum class Role
{
    CourseBar,
    TrayPanel,
    DesktopCountdown,
    FullscreenOverlay,
    OnboardingOverlay
};

Backend detectBackend();
bool isWayland();
bool isX11();
bool isCompositingActive(bool forceRefresh = false);
bool canPositionGlobally();
bool isCursorPositionReliable();
bool isLayerShellWindow(const QWidget* widget);

// Call before the widget's first show() so Wayland layer-shell configuration
// attaches before Qt creates an xdg_toplevel surface.
void prepareWindow(QWidget* widget, Role role, QScreen* targetScreen = nullptr);
void updateLayerPlacement(QWidget* widget, Qt::Edges anchors, const QMargins& margins,
                          QScreen* screen = nullptr, const QSize& desiredSize = {});
void refreshX11Hints(QWidget* widget);

Qt::Edges detectKdePanelEdge(QScreen* screen = nullptr);
QPoint defaultScreenPosition(const QSize& windowSize, QScreen* screen, int gap);

void applyRoundedMaskIfUncomposited(QWidget* widget, const QPainterPath& shape);
void applyRoundedMaskIfUncomposited(QWidget* widget, qreal radius);
void applyAlphaMaskIfUncomposited(QWidget* widget, const QImage& image);
} // namespace LinuxWindowHelper

#endif // CLASSTOPLAND_NEXT_LINUXWINDOWHELPER_H
