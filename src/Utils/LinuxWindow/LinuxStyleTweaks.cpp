#include "LinuxStyleTweaks.h"
#include "LinuxWindowHelper.h"

#include <ElaTheme.h>
#include <QApplication>
#include <QDir>
#include <QEvent>
#include <QFontDatabase>
#include <QFrame>
#include <QSettings>
#include <QStandardPaths>
#include <QWidget>
#include <cstring>

namespace LinuxStyleTweaks
{
namespace
{
bool isElaCustomPopup(const QObject* obj)
{
    if (!obj || !obj->isWidgetType())
        return false;
    const QMetaObject* meta = obj->metaObject();
    while (meta)
    {
        const char* name = meta->className();
        if (std::strcmp(name, "QComboBoxPrivateContainer") == 0 ||
            std::strcmp(name, "ElaComboBoxContainer") == 0 ||
            std::strcmp(name, "ElaMenu") == 0 ||
            std::strcmp(name, "ElaCalendarPickerContainer") == 0 ||
            std::strcmp(name, "ElaRollerPickerContainer") == 0 ||
            std::strcmp(name, "ElaToolTip") == 0 ||
            std::strcmp(name, "ElaSuggestBoxSearchViewContainer") == 0)
        {
            return true;
        }
        meta = meta->superClass();
    }
    return false;
}

void sanitizePopupWidget(QWidget* widget)
{
    if (!widget)
        return;
    widget->setProperty("_KDE_NET_WM_SKIP_SHADOW", true);
    widget->setAutoFillBackground(false);
    if (auto* frame = qobject_cast<QFrame*>(widget))
    {
        if (frame->frameStyle() != QFrame::NoFrame)
            frame->setFrameStyle(QFrame::NoFrame);
        if (frame->lineWidth() != 0)
            frame->setLineWidth(0);
        if (frame->midLineWidth() != 0)
            frame->setMidLineWidth(0);
    }
}
} // namespace

bool shouldEnableAnimations()
{
#ifdef Q_OS_LINUX
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    const QString kdeGlobals = QDir(configDir).filePath(QStringLiteral("kdeglobals"));
    QSettings settings(kdeGlobals, QSettings::IniFormat);
    const QVariant factor = settings.value(QStringLiteral("KDE/AnimationDurationFactor"));
    if (factor.isValid())
    {
        bool ok = false;
        const double value = factor.toDouble(&ok);
        if (ok && value <= 0.0)
            return false;
    }
    return true;
#else
    return true;
#endif
}

QFont pickLinuxDefaultUiFont(int pixelSize)
{
    static const QStringList kPreferredFamilies = {
        QStringLiteral("Noto Sans CJK SC"),
        QStringLiteral("Source Han Sans SC"),
        QStringLiteral("Source Han Sans CN"),
        QStringLiteral("HarmonyOS Sans SC"),
        QStringLiteral("MiSans"),
        QStringLiteral("WenQuanYi Micro Hei"),
        QStringLiteral("WenQuanYi Zen Hei"),
        QStringLiteral("Droid Sans Fallback")
    };

    QFont font = QFontDatabase::systemFont(QFontDatabase::GeneralFont);
    for (const QString& family : kPreferredFamilies)
    {
        if (QFontDatabase::hasFamily(family))
        {
            font.setFamily(family);
            break;
        }
    }
    if (pixelSize > 0)
        font.setPixelSize(pixelSize);
    font.setHintingPreference(QFont::PreferDefaultHinting);
    return font;
}

QString pickLinuxMonospaceFont()
{
#ifdef Q_OS_LINUX
    const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    if (!fixed.family().isEmpty())
        return fixed.family();
    return QStringLiteral("DejaVu Sans Mono");
#else
    return QStringLiteral("Consolas");
#endif
}

void applyApplicationTweaks(QApplication& app, int fontPixelSize)
{
#ifdef Q_OS_LINUX
    app.setFont(pickLinuxDefaultUiFont(fontPixelSize));
    if (shouldEnableAnimations())
    {
        QApplication::setEffectEnabled(Qt::UI_General, true);
        QApplication::setEffectEnabled(Qt::UI_AnimateCombo, true);
    }
    eTheme->setWindowShadowEnabled(LinuxWindowHelper::isCompositingActive(true));
    app.installEventFilter(new LinuxPopupShadowGuard(&app));
#else
    Q_UNUSED(app);
    Q_UNUSED(fontPixelSize);
#endif
}

LinuxPopupShadowGuard::LinuxPopupShadowGuard(QObject* parent)
    : QObject(parent)
{
}

bool LinuxPopupShadowGuard::eventFilter(QObject* watched, QEvent* event)
{
    switch (event->type())
    {
    case QEvent::Create:
    case QEvent::Polish:
    case QEvent::Show:
        if (isElaCustomPopup(watched))
        {
            if (event->type() == QEvent::Show && LinuxWindowHelper::isX11())
                eTheme->setWindowShadowEnabled(LinuxWindowHelper::isCompositingActive());
            sanitizePopupWidget(static_cast<QWidget*>(watched));
        }
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}

} // namespace LinuxStyleTweaks
