#ifndef CLASSTOPLAND_NEXT_LINUXSTYLETWEAKS_H
#define CLASSTOPLAND_NEXT_LINUXSTYLETWEAKS_H

#include <QFont>
#include <QObject>
#include <QString>

class QApplication;

namespace LinuxStyleTweaks
{
bool shouldEnableAnimations();
QFont pickLinuxDefaultUiFont(int pixelSize = 0);
QString pickLinuxMonospaceFont();
void applyApplicationTweaks(QApplication& app, int fontPixelSize = 0);

// Strips native Breeze shadow / frame artifacts on Ela custom-shadow popups.
class LinuxPopupShadowGuard final : public QObject
{
    Q_OBJECT
public:
    explicit LinuxPopupShadowGuard(QObject* parent = nullptr);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
};
} // namespace LinuxStyleTweaks

#endif // CLASSTOPLAND_NEXT_LINUXSTYLETWEAKS_H
