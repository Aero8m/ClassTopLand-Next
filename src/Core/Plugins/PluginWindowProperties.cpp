#include "PluginWindowProperties.h"
#include "PluginManifest.h"
#include "PluginUiPolicy.h"
#include <QColor>
#include <QMetaEnum>
#include <QWidget>
using namespace Qt::StringLiterals;
namespace PluginWindowProperties
{
QJsonObject geometry(const QRect &r)
{
    return {{"x", r.x()}, {"y", r.y()}, {"width", r.width()}, {"height", r.height()}};
}
static QJsonArray keys(QMetaEnum type, int first = 0)
{
    QJsonArray values;
    for (int i = 0; i < type.keyCount(); ++i)
    {
        const auto key = QString::fromLatin1(type.key(i));
        if (key == "BitmapCursor" || key == "CustomCursor" || key == "LastCursor")
            continue;
#ifndef Q_OS_MACOS
        if (key.startsWith("MacWindow"))
            continue;
#endif
#ifdef Q_OS_WIN
        if (key.startsWith("X11"))
            continue;
#else
        if (key.startsWith("MSWindows"))
            continue;
#endif
        if (quint32(type.value(i)) >= quint32(first))
            values.append(key);
    }
    return values;
}
QJsonObject catalog()
{
    static const auto result = []
    {
        QJsonObject types;
        auto add = [&](QString kind, QString names)
        {
            for (const auto &name : names.split(' '))
                types[name] = kind;
        };
        add("boolean",
            "visible enabled resizable frameless transparentBackground alwaysOnTop alwaysOnBottom acceptFocus "
            "clickThrough showInTaskbar activateOnShow draggable titleBarVisible shadow hideOnClose mouseTracking "
            "tabletTracking updatesEnabled acceptDrops windowModified autoFillBackground");
        add("string", "title icon backgroundColor screen toolTip statusTip whatsThis accessibleName "
                      "accessibleDescription accessibleIdentifier windowFilePath");
        add("integer", "x y offsetX offsetY toolTipDuration");
        add("size", "width height minimumWidth minimumHeight maximumWidth maximumHeight");
        add("positiveOrZero", "cornerRadius titleBarHeight");
        add("opacity", "opacity");
        add("geometry", "geometry");
        add("flags", "windowFlags windowButtons inputMethodHints");
        add("attributes", "attributes");
        add("string", "locale font styleSheet");
        add("dimensions", "baseSize sizeIncrement");
        add("palette", "palette");
        add("policy", "sizePolicy");
        add("enum", "cursor type anchor windowModality focusPolicy contextMenuPolicy layoutDirection");
        return QJsonObject{
            {"properties", types},
            {"type", QJsonArray{"window", "tool", "dialog", "popup"}},
            {"cursor", keys(QMetaEnum::fromType<Qt::CursorShape>())},
            {"inputMethodHints", keys(QMetaEnum::fromType<Qt::InputMethodHint>())},
            {"sizePolicy", keys(QMetaEnum::fromType<QSizePolicy::Policy>())},
            {"windowModality", keys(QMetaEnum::fromType<Qt::WindowModality>())},
            {"focusPolicy", keys(QMetaEnum::fromType<Qt::FocusPolicy>())},
            {"contextMenuPolicy", keys(QMetaEnum::fromType<Qt::ContextMenuPolicy>())},
            {"layoutDirection", keys(QMetaEnum::fromType<Qt::LayoutDirection>())},
            {"anchor", QJsonArray{"topLeft", "top", "topRight", "left", "center", "right", "bottomLeft", "bottom",
                                  "bottomRight"}},
            {"windowFlags", keys(QMetaEnum::fromType<Qt::WindowType>(), 256)},
            {"windowButtons", keys(QMetaEnum::fromType<ElaAppBarType::ButtonType>())},
            // Internal QWidget state (creation, deletion, backing store and preview isolation) belongs to the host.
            {"attributes", QJsonArray{"WA_ShowWithoutActivating",
                                      "WA_TransparentForMouseEvents",
                                      "WA_TranslucentBackground",
                                      "WA_NoSystemBackground",
                                      "WA_Hover",
                                      "WA_StyledBackground",
                                      "WA_OpaquePaintEvent",
                                      "WA_InputMethodEnabled",
                                      "WA_AcceptTouchEvents",
                                      "WA_MouseTracking",
                                      "WA_TabletTracking",
                                      "WA_AlwaysShowToolTips",
                                      "WA_NoMousePropagation",
                                      "WA_WindowPropagation",
                                      "WA_StaticContents",
                                      "WA_NoMouseReplay",
                                      "WA_AcceptDrops",
                                      "WA_NoChildEventsForParent",
                                      "WA_CustomWhatsThis",
                                      "WA_LayoutOnEntireRect",
                                      "WA_LayoutUsesWidgetRect",
                                      "WA_InputMethodTransparent",
                                      "WA_MouseNoMask",
                                      "WA_TouchPadAcceptSingleTouchEvents",
                                      "WA_NoChildEventsFromChildren",
                                      "WA_KeyboardFocusChange",
                                      "WA_KeyCompression",
                                      "WA_ContentsMarginsRespectsSafeArea",
                                      "WA_RightToLeft"}},
            {"operations",
             QJsonArray{"show", "hide", "close", "destroy", "move", "resize", "center", "setGeometry", "set", "get",
                        "activate", "raise", "lower", "minimize", "maximize", "fullscreen", "restore"}},
            {"events", QJsonArray{"show", "hide", "move", "resize", "focusIn", "focusOut", "stateChanged",
                                  "screenChanged", "closeRequested", "closed", "destroyed"}}};
    }();
    return result;
}

QString validate(const QJsonObject &p, const QString &package)
{
    const auto schema = catalog();
    const auto types = schema.value("properties").toObject();
    for (auto it = p.begin(); it != p.end(); ++it)
    {
        const auto key = it.key();
        const auto kind = types.value(key).toString();
        const auto value = it.value();
        bool ok = false;
        if (kind == "boolean")
            ok = value.isBool();
        if (kind == "integer")
            ok = value.isDouble() && value.toDouble() == value.toInt();
        if (kind == "size" || kind == "positiveOrZero")
            ok = value.isDouble() && value.toDouble() == value.toInt() &&
                 value.toInt() >= ((kind == "size" && !key.startsWith("minimum")) ? 1 : 0) &&
                 value.toInt() <= QWIDGETSIZE_MAX;
        if (kind == "opacity")
            ok = value.isDouble() && value.toDouble() >= 0 && value.toDouble() <= 1;
        if (kind == "string")
            ok = value.isString() && value.toString().size() <= 4096;
        if (kind == "enum")
            ok = schema.value(key).toArray().contains(value);
        if (kind == "flags")
        {
            ok = value.isArray();
            for (const auto &flag : value.toArray())
                if (!schema.value(key).toArray().contains(flag))
                    ok = false;
        }
        if (kind == "attributes")
        {
            ok = value.isObject();
            const auto attrs = value.toObject();
            for (auto a = attrs.begin(); a != attrs.end(); ++a)
                if (!schema.value(key).toArray().contains(a.key()) || !a->isBool() ||
                    QMetaEnum::fromType<Qt::WidgetAttribute>().keyToValue(a.key().toLatin1()) < 0)
                    ok = false;
        }
        if (kind == "dimensions")
        {
            const auto pair = value.toObject();
            ok = pair.size() == 2;
            for (const QString &axis : QStringList{"width", "height"})
            {
                const auto v = pair.value(axis).toInt(-1);
                if (v < 0 || v > QWIDGETSIZE_MAX)
                    ok = false;
            }
        }
        if (kind == "palette")
        {
            const auto entries = value.toObject();
            ok = value.isObject();
            for (auto i = entries.begin(); i != entries.end(); ++i)
            {
                const int role = QMetaEnum::fromType<QPalette::ColorRole>().keyToValue(i.key().toLatin1());
                if (role < 0 || role >= QPalette::NColorRoles || !QColor::isValidColorName(i.value().toString()))
                    ok = false;
            }
        }
        if (kind == "policy")
        {
            const auto policy = value.toObject();
            const auto names = schema.value("sizePolicy").toArray();
            ok = policy.size() == 2 && names.contains(policy.value("horizontal")) &&
                 names.contains(policy.value("vertical"));
        }
        if (kind == "geometry")
        {
            auto rect = value.toObject();
            ok = rect.size() == 4 && rect.contains("x") && rect.contains("y") && rect.contains("width") &&
                 rect.contains("height") && validate(rect, package).isEmpty();
        }
        if (!ok)
            return u"不支持的窗口属性或无效的值："_s + key;
        if (key == "styleSheet")
        {
            QString failure;
            Plugins::restrictedStyle(value.toString(), "window", false, &failure);
            if (!failure.isEmpty())
                return failure;
        }
        if (key == "font")
        {
            QFont font;
            if (!font.fromString(value.toString()))
                return u"无效的 QFont 字符串"_s;
        }
        if (key == "backgroundColor" && value != "palette(window)" && !QColor::isValidColorName(value.toString()))
            return u"无效的背景色"_s;
        if (key == "icon" && !Plugins::parseElaIconName(value.toString()))
        {
            QString error;
            if (Plugins::resolvePackageIconImage(package, value.toString(), &error).isEmpty())
                return error;
        }
    }
    if (p.value("minimumWidth").toInt() > p.value("maximumWidth").toInt(QWIDGETSIZE_MAX) ||
        p.value("minimumHeight").toInt() > p.value("maximumHeight").toInt(QWIDGETSIZE_MAX))
        return u"最小尺寸超过最大尺寸"_s;
    const auto flags = p.value("windowFlags").toArray();
    if ((p.value("alwaysOnTop").toBool() || flags.contains("WindowStaysOnTopHint")) &&
        (p.value("alwaysOnBottom").toBool() || flags.contains("WindowStaysOnBottomHint")))
        return u"不能同时置顶和沉底"_s;
    return {};
}
}
