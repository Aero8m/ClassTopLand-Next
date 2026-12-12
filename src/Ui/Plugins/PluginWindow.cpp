#include "PluginWindow.h"
#include "../../Core/Plugins/PluginManifest.h"
#include "../../Core/Plugins/PluginWindowProperties.h"
#include <ElaApplication.h>
#include <ElaIcon.h>
#include <ElaTheme.h>
#include <QMetaProperty>
#include <QApplication>
#include <QCloseEvent>
#include <QMetaEnum>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScreen>
#include <QWindow>

using namespace Qt::StringLiterals;

PluginWindow::PluginWindow(const QString &package, bool preview) : package_(package), preview_(preview)
{
    setObjectName("window");
    setAttribute(Qt::WA_QuitOnClose, false);
    if (preview_)
        setAttribute(Qt::WA_DontShowOnScreen);
    setIsDefaultClosed(false);
    setIsStayTop(false);
    connect(this, &ElaWidget::closeButtonClicked, this, &PluginWindow::closeRequested);
    options_ = {{"resizable", true},
                {"acceptFocus", true},
                {"activateOnShow", true},
                {"shadow", true},
                {"type", "window"},
                {"titleBarHeight", getAppBarHeight()},
                {"showInTaskbar", true},
                {"windowButtons",
                 QJsonArray{"StayTopButtonHint", "MinimizeButtonHint", "MaximizeButtonHint", "CloseButtonHint"}}};
    resize(640, 480);
}

static int enumKey(QMetaEnum type, const QJsonValue &key)
{
    return type.keyToValue(key.toString().toLatin1().constData());
}

QString PluginWindow::apply(QJsonObject patch)
{
    const auto failure = PluginWindowProperties::validate(patch, package_);
    if (!failure.isEmpty())
        return failure;
    const auto rect = patch.take("geometry").toObject();
    for (auto it = rect.begin(); it != rect.end(); ++it)
        patch[it.key()] = it.value();
    const bool first = !options_.contains("title");
    auto next = options_;
    if ((patch.contains("x") || patch.contains("y")) && !patch.contains("anchor"))
        next.remove("anchor");
    for (auto it = patch.begin(); it != patch.end(); ++it)
        next[it.key()] = it.value();
    if (patch.value("alwaysOnTop").toBool())
        next["alwaysOnBottom"] = false;
    if (patch.value("alwaysOnBottom").toBool())
        next["alwaysOnTop"] = false;
    if (patch.contains("type") && !patch.contains("showInTaskbar"))
        next["showInTaskbar"] = patch.value("type") == "window" || patch.value("type") == "dialog";
    if (patch.contains("windowFlags") && !patch.contains("frameless"))
        next["frameless"] = patch.value("windowFlags").toArray().contains("FramelessWindowHint");
    if ((patch.contains("frameless") || patch.contains("windowFlags")) && !patch.contains("titleBarVisible"))
        next["titleBarVisible"] = !next.value("frameless").toBool();
    auto attributes = options_.value("attributes").toObject();
    const auto changes = patch.value("attributes").toObject();
    for (auto i = changes.begin(); i != changes.end(); ++i)
        attributes[i.key()] = i.value();
    if (patch.contains("transparentBackground"))
        attributes.remove("WA_TranslucentBackground");
    if (patch.contains("activateOnShow"))
        attributes.remove("WA_ShowWithoutActivating");
    next["attributes"] = attributes;
    if (attributes.contains("WA_TranslucentBackground"))
        next["transparentBackground"] = attributes.value("WA_TranslucentBackground");
    if (attributes.contains("WA_ShowWithoutActivating"))
        next["activateOnShow"] = !attributes.value("WA_ShowWithoutActivating").toBool();
    const auto mergedFailure = PluginWindowProperties::validate(next, package_);
    if (!mergedFailure.isEmpty())
        return mergedFailure;
    const bool visible = patch.value("visible").toBool(wanted_);
    const auto type = next.value("type").toString();
    Qt::WindowFlags flags = type == "popup"                         ? Qt::Popup
                            : !next.value("showInTaskbar").toBool() ? Qt::Tool
                            : type == "dialog"                      ? Qt::Dialog
                                                                    : Qt::Window;
    flags.setFlag(Qt::WindowStaysOnTopHint, next.value("alwaysOnTop").toBool());
    flags.setFlag(Qt::WindowStaysOnBottomHint, next.value("alwaysOnBottom").toBool());
    flags.setFlag(Qt::WindowDoesNotAcceptFocus, !next.value("acceptFocus").toBool());
    flags.setFlag(Qt::WindowTransparentForInput, next.value("clickThrough").toBool());
    flags.setFlag(Qt::NoDropShadowWindowHint, !next.value("shadow").toBool());
    for (const auto &flag : next.value("windowFlags").toArray())
        flags |= Qt::WindowType(enumKey(QMetaEnum::fromType<Qt::WindowType>(), flag));
    const bool translucent =
        next.value("transparentBackground").toBool() || next.value("cornerRadius").toInt() > 0 ||
        (next.contains("backgroundColor") && QColor(next.value("backgroundColor").toString()).alpha() < 255);
    // On Windows ElaAppBar handles the non-client area of a standard frame.
    // Forcing FramelessWindowHint there offsets the client area and clips the right edge.
#ifdef Q_OS_WIN
    if (!translucent && !next.value("frameless").toBool() && type != "popup")
    {
        if (!(flags & Qt::CustomizeWindowHint))
            flags |= Qt::WindowTitleHint | Qt::WindowSystemMenuHint | Qt::WindowMinMaxButtonsHint | Qt::WindowCloseButtonHint;
    }
    else
#endif
        flags |= Qt::FramelessWindowHint;
    const bool reset = first || flags != windowFlags() ||
                       (patch.contains("alwaysOnTop") && getIsStayTop() != flags.testFlag(Qt::WindowStaysOnTopHint)) ||
                       testAttribute(Qt::WA_TranslucentBackground) != translucent || patch.contains("windowModality");
    const auto oldPos = pos();
    const auto oldSize = size();
    configuring_ = true;
    if (reset)
    {
        hide();
        // Ela may already have created a native handle for the system backdrop.
        // Qt chooses its alpha backing store when creating that handle, before applying input transparency.
        if (testAttribute(Qt::WA_TranslucentBackground) != translucent && internalWinId())
            destroy();
        setAttribute(Qt::WA_TranslucentBackground, translucent);
        setWindowFlags(flags);
        eApp->syncWindowDisplayMode(this, !translucent);
        setIsStayTop(flags.testFlag(Qt::WindowStaysOnTopHint));
    }
    options_ = next;
    for (auto it = attributes.begin(); it != attributes.end(); ++it)
        setAttribute(Qt::WidgetAttribute(enumKey(QMetaEnum::fromType<Qt::WidgetAttribute>(), it.key())), it->toBool());
    setAttribute(Qt::WA_ShowWithoutActivating,
                 preview_ || !next.value("activateOnShow").toBool() || flags.testFlag(Qt::WindowDoesNotAcceptFocus));
    if (patch.contains("title"))
        setWindowTitle(patch.value("title").toString());
    if (patch.contains("icon"))
    {
        const auto icon = patch.value("icon").toString();
        const auto glyph = Plugins::parseElaIconName(icon);
        setWindowIcon(glyph ? ElaIcon::getInstance()->getElaIcon(*glyph)
                            : QIcon(Plugins::resolvePackageIconImage(package_, icon, nullptr)));
    }
    if (patch.contains("opacity"))
        setWindowOpacity(patch.value("opacity").toDouble());
    if (patch.contains("cursor"))
        setCursor(QCursor(Qt::CursorShape(enumKey(QMetaEnum::fromType<Qt::CursorShape>(), patch.value("cursor")))));
    if (patch.contains("locale"))
        setLocale(QLocale(patch.value("locale").toString()));
    if (patch.contains("inputMethodHints"))
    {
        Qt::InputMethodHints hints;
        for (const auto &hint : patch.value("inputMethodHints").toArray())
            hints |= Qt::InputMethodHint(enumKey(QMetaEnum::fromType<Qt::InputMethodHint>(), hint));
        setInputMethodHints(hints);
    }
    if (first || patch.contains("windowButtons"))
    {
        ElaAppBarType::ButtonFlags buttons;
        for (const auto &button : next.value("windowButtons").toArray())
            buttons |= ElaAppBarType::ButtonType(enumKey(QMetaEnum::fromType<ElaAppBarType::ButtonType>(), button));
        setWindowButtonFlags(buttons);
    }
    if (patch.contains("palette"))
    {
        auto colors = palette();
        const auto roles = patch.value("palette").toObject();
        for (auto it = roles.begin(); it != roles.end(); ++it)
            colors.setColor(QPalette::ColorRole(enumKey(QMetaEnum::fromType<QPalette::ColorRole>(), it.key())),
                            QColor(it->toString()));
        setPalette(colors);
    }
    if (patch.contains("font"))
    {
        QFont f;
        f.fromString(patch.value("font").toString());
        setFont(f);
    }
    for (const QString &key : QStringList{"baseSize", "sizeIncrement"})
        if (patch.contains(key))
        {
            const auto size = patch.value(key).toObject();
            setProperty(key.toLatin1(), QSize(size.value("width").toInt(), size.value("height").toInt()));
        }
    if (patch.contains("sizePolicy"))
    {
        const auto policy = patch.value("sizePolicy").toObject();
        const auto type = QMetaEnum::fromType<QSizePolicy::Policy>();
        setSizePolicy(QSizePolicy::Policy(enumKey(type, policy.value("horizontal"))),
                      QSizePolicy::Policy(enumKey(type, policy.value("vertical"))));
    }
    if (patch.contains("styleSheet"))
        setStyleSheet(patch.value("styleSheet").toString());
    const bool bar = next.value("titleBarVisible").toBool(!next.value("frameless").toBool());
    setAppBarHeight(bar ? next.value("titleBarHeight").toInt() : 0);
    if (auto *appBar = findChild<ElaAppBar *>())
        appBar->setVisible(bar);
    for (const QString &name :
         QStringList{"focusPolicy", "contextMenuPolicy", "windowModality", "layoutDirection", "toolTip",
                     "toolTipDuration", "statusTip", "whatsThis", "accessibleName", "accessibleDescription",
                     "accessibleIdentifier", "mouseTracking", "tabletTracking", "acceptDrops", "updatesEnabled",
                     "enabled", "autoFillBackground", "windowModified", "windowFilePath"})
        if (patch.contains(name))
            setProperty(name.toLatin1(), patch.value(name).toVariant());
    setMinimumSize(next.value("minimumWidth").toInt(), next.value("minimumHeight").toInt());
    setMaximumSize(next.value("maximumWidth").toInt(QWIDGETSIZE_MAX),
                   next.value("maximumHeight").toInt(QWIDGETSIZE_MAX));
    resize(patch.value("width").toInt(width()), patch.value("height").toInt(height()));
    setIsFixedSize(!next.value("resizable").toBool());
    if (getIsFixedSize())
        setFixedSize(size());
    if (first || patch.contains("screen") || patch.contains("anchor") || patch.contains("offsetX") ||
        patch.contains("offsetY") || (next.contains("anchor") && (patch.contains("width") || patch.contains("height"))))
        place();
    else if (reset)
        move(oldPos);
    if (patch.contains("x") || patch.contains("y"))
        move(patch.value("x").toInt(x()), patch.value("y").toInt(y()));
    configuring_ = false;
    if (!reset && oldPos != pos())
        emit windowEvent("move", PluginWindowProperties::geometry(this->geometry()));
    if (!reset && oldSize != size())
        emit windowEvent("resize", PluginWindowProperties::geometry(this->geometry()));
    present(visible);
    update();
    return {};
}

void PluginWindow::place()
{
    auto *target = QGuiApplication::primaryScreen();
    for (auto *s : QGuiApplication::screens())
        if (s->name() == options_.value("screen").toString())
            target = s;
    if (!target)
        return;
    if (screen() != target)
        setScreen(target);
    const auto area = target->availableGeometry();
    const auto anchor = options_.value("anchor").toString("center").toLower();
    const int dx = area.width() - width(), dy = area.height() - height();
    move(area.x() +
             (anchor.contains("left")    ? 0
              : anchor.contains("right") ? dx
                                         : dx / 2) +
             options_.value("offsetX").toInt(),
         area.y() +
             (anchor.contains("top")      ? 0
              : anchor.contains("bottom") ? dy
                                          : dy / 2) +
             options_.value("offsetY").toInt());
}

void PluginWindow::present(bool visible, bool activate)
{
    wanted_ = visible;
    if (!visible || suppressed_)
    {
        hide();
        return;
    }
    if (activate && isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);
    show();
    if (activate && !preview_ && !windowFlags().testFlag(Qt::WindowStaysOnBottomHint))
    {
        raise();
        if (!testAttribute(Qt::WA_ShowWithoutActivating))
            activateWindow();
    }
}
void PluginWindow::suppress(bool value)
{
    suppressed_ = value;
    present(wanted_);
}
QJsonObject PluginWindow::snapshot() const
{
    auto p = options_;
    const auto bounds = PluginWindowProperties::geometry(this->geometry());
    for (auto it = bounds.begin(); it != bounds.end(); ++it)
        p[it.key()] = it.value();
    p["geometry"] = bounds;
    p["visible"] = isVisible();
    p["enabled"] = isEnabled();
    p["screen"] = screen() ? screen()->name() : QString();
    p["opacity"] = windowOpacity();
    p["state"] = isMinimized() ? "minimized" : isMaximized() ? "maximized" : isFullScreen() ? "fullscreen" : "normal";
    p["alwaysOnTop"] = getIsStayTop();
    p["acceptFocus"] = !windowFlags().testFlag(Qt::WindowDoesNotAcceptFocus);
    p["activateOnShow"] = !testAttribute(Qt::WA_ShowWithoutActivating);
    p["clickThrough"] = windowFlags().testFlag(Qt::WindowTransparentForInput);
    p["alwaysOnBottom"] = windowFlags().testFlag(Qt::WindowStaysOnBottomHint);
    p["shadow"] = !windowFlags().testFlag(Qt::NoDropShadowWindowHint);
    p["titleBarHeight"] = getAppBarHeight();
    p["minimumWidth"] = minimumWidth();
    p["minimumHeight"] = minimumHeight();
    p["maximumWidth"] = maximumWidth();
    p["maximumHeight"] = maximumHeight();
    p["locale"] = locale().name();
    p["font"] = font().toString();
    p["baseSize"] = QJsonObject{{"width", baseSize().width()}, {"height", baseSize().height()}};
    p["sizeIncrement"] = QJsonObject{{"width", sizeIncrement().width()}, {"height", sizeIncrement().height()}};
    const auto policy = QMetaEnum::fromType<QSizePolicy::Policy>();
    p["sizePolicy"] = QJsonObject{{"horizontal", policy.valueToKey(sizePolicy().horizontalPolicy())},
                                  {"vertical", policy.valueToKey(sizePolicy().verticalPolicy())}};
    if (!p.contains("inputMethodHints"))
        p["inputMethodHints"] = QJsonArray();
    if (!p.contains("palette"))
        p["palette"] = QJsonObject();
    for (const QString &key : QStringList{"anchor", "icon", "backgroundColor"})
        if (!p.contains(key))
            p[key] = QJsonValue::Null;
    p["cursor"] = QString::fromLatin1(QMetaEnum::fromType<Qt::CursorShape>().valueToKey(cursor().shape()));
    const auto properties = PluginWindowProperties::catalog().value("properties").toObject();
    for (auto it = properties.begin(); it != properties.end(); ++it)
    {
        if (p.contains(it.key()))
            continue;
        const int index = metaObject()->indexOfProperty(it.key().toLatin1());
        if (index >= 0)
        {
            const auto field = metaObject()->property(index);
            const auto value = field.read(this);
            p[it.key()] = field.isEnumType()
                              ? QJsonValue(QString::fromLatin1(field.enumerator().valueToKey(value.toInt())))
                              : QJsonValue::fromVariant(value);
        }
        else if (it.value() == "attributes")
            p[it.key()] = QJsonObject();
        else if (it.value() == "flags")
            p[it.key()] = QJsonArray();
        else if (it.value() == "positiveOrZero" || it.value() == "integer")
            p[it.key()] = 0;
    }
    p["titleBarVisible"] = getAppBarHeight() > 0;
    for (const QString &key : QStringList{"hideOnClose", "transparentBackground", "alwaysOnBottom", "frameless",
                                          "clickThrough", "draggable"})
        if (!p.contains(key))
            p[key] = false;
    return p;
}
void PluginWindow::paintEvent(QPaintEvent *event)
{
    if (!options_.contains("backgroundColor") && !testAttribute(Qt::WA_TranslucentBackground))
    {
        const auto mode = eApp->getWindowDisplayMode();
        if (mode == ElaApplicationType::Normal || mode == ElaApplicationType::ElaMica)
            return ElaWidget::paintEvent(event);
        // Native backdrops can follow the system's dark mode independently of
        // the app. Match the surface to the same Ela theme as the title and controls.
        QPainter painter(this);
        painter.fillRect(rect(), ElaThemeColor(eTheme->getThemeMode(), WindowBase));
        return;
    }
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(options_.value("backgroundColor") == "palette(window)"
                         ? ElaThemeColor(eTheme->getThemeMode(), WindowBase)
                     : options_.contains("backgroundColor") ? QColor(options_.value("backgroundColor").toString())
                     : options_.value("transparentBackground").toBool() ? QColor(Qt::transparent)
                                                                        : palette().color(QPalette::Window));
    const auto radius = options_.value("cornerRadius").toInt();
    painter.drawRoundedRect(rect(), radius, radius);
}
void PluginWindow::mousePressEvent(QMouseEvent *event)
{
    if (options_.value("draggable").toBool() && event->button() == Qt::LeftButton && windowHandle() && !preview_)
        windowHandle()->startSystemMove();
    else
        ElaWidget::mousePressEvent(event);
}
void PluginWindow::closeEvent(QCloseEvent *event)
{
    event->ignore();
    emit closeRequested();
}
bool PluginWindow::event(QEvent *event)
{
    // DeferredDelete and nested close handlers can destroy the receiver in QWidget::event.
    const QPointer<PluginWindow> self(this);
    const auto result = ElaWidget::event(event);
    if (!self || configuring_)
        return result;
    switch (event->type())
    {
    case QEvent::Move:
        emit windowEvent("move", PluginWindowProperties::geometry(this->geometry()));
        break;
    case QEvent::Resize:
        emit windowEvent("resize", PluginWindowProperties::geometry(this->geometry()));
        break;
    case QEvent::Show:
        emit windowEvent("show", true);
        break;
    case QEvent::Hide:
        emit windowEvent("hide", false);
        break;
    case QEvent::WindowActivate:
        emit windowEvent("focusIn", true);
        break;
    case QEvent::WindowDeactivate:
        emit windowEvent("focusOut", false);
        break;
    case QEvent::WindowStateChange:
        emit windowEvent("stateChanged", snapshot().value("state"));
        break;
    case QEvent::ScreenChangeInternal:
        emit windowEvent("screenChanged", snapshot().value("screen"));
        break;
    default:
        break;
    }
    return result;
}
