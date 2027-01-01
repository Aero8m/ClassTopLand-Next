#ifndef CLASSTOPLAND_NEXT_LINUXSETTINGSTAB_H
#define CLASSTOPLAND_NEXT_LINUXSETTINGSTAB_H

#include "../../Utils/LinuxDesktop/LinuxDesktopIntegration.h"

#include <ElaScrollPage.h>
#include <QPointer>
#include <QStringList>
#include <QVector>

class ElaCheckBox;
class ElaPushButton;
class ElaSpinBox;
class ElaText;
class ElaToggleSwitch;
class QProcess;
class QShowEvent;
class QTimer;

class LinuxSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit LinuxSettingsTab(QWidget* parent = nullptr);
    ~LinuxSettingsTab() override;

    bool hasPendingOperations() const;

protected:
    void showEvent(QShowEvent* event) override;

private:
    void refreshState(bool syncAutostartInputs = true);
    void updateActionAvailability();
    void updateAutostartActionState();
    bool autostartNeedsUpdate() const;
    QString resolveDataDirectory() const;

    void handleInstallAppDesktop();
    void handleRemoveAppDesktop();
    void handleInstallDesktopShortcut();
    void handleRemoveDesktopShortcut();
    void handleRebuildIcon();

    void handleAutostartToggle(bool enabled);
    void handleUpdateAutostart();
    void copyAutostartCommand();

    void handleInstallCtxpkg();
    void handleRemoveCtxpkg();

    void copyEnvironmentInfo();
    void openDirectory(const QString& path, const QString& label);
    void showPreviewDialog(const QString& title, const QString& subtitle, const QString& content);

    void enqueueCommands(const QVector<LinuxDesktopIntegration::ExternalCommand>& commands,
                         const QString& successTitle,
                         const QString& successMessage);
    void startNextCommand();
    void finishCommandBatch();

    LinuxDesktopIntegration::IntegrationSnapshot snapshot_;
    LinuxDesktopIntegration::EnvironmentInfo envInfo_;
    bool initialized_ = false;
    bool autostartInputsDirty_ = false;

    ElaText* executableWarning_ = nullptr;

    ElaText* appDesktopDesc_ = nullptr;
    ElaPushButton* appDesktopActionBtn_ = nullptr;
    ElaPushButton* appDesktopPreviewBtn_ = nullptr;
    ElaPushButton* appDesktopRemoveBtn_ = nullptr;

    ElaText* desktopShortcutDesc_ = nullptr;
    ElaPushButton* desktopShortcutActionBtn_ = nullptr;
    ElaPushButton* desktopShortcutPreviewBtn_ = nullptr;
    ElaPushButton* desktopShortcutRemoveBtn_ = nullptr;

    ElaText* iconDesc_ = nullptr;
    ElaPushButton* rebuildIconBtn_ = nullptr;
    ElaPushButton* openAppsDirBtn_ = nullptr;

    ElaToggleSwitch* autostartSwitch_ = nullptr;
    ElaText* autostartDesc_ = nullptr;
    ElaSpinBox* autostartDelaySpin_ = nullptr;
    ElaCheckBox* autostartDisablePluginsCheck_ = nullptr;
    ElaPushButton* autostartUpdateBtn_ = nullptr;
    ElaPushButton* autostartPreviewBtn_ = nullptr;
    ElaPushButton* autostartCopyCmdBtn_ = nullptr;
    ElaPushButton* autostartOpenDirBtn_ = nullptr;

    ElaText* ctxpkgDesc_ = nullptr;
    ElaPushButton* ctxpkgActionBtn_ = nullptr;
    ElaPushButton* ctxpkgPreviewBtn_ = nullptr;
    ElaPushButton* ctxpkgRemoveBtn_ = nullptr;

    ElaText* envSummaryLabel_ = nullptr;
    ElaText* executablePathLabel_ = nullptr;
    ElaText* dataDirLabel_ = nullptr;
    ElaText* xdgDirsLabel_ = nullptr;
    ElaPushButton* refreshBtn_ = nullptr;
    ElaPushButton* copyEnvBtn_ = nullptr;
    ElaPushButton* openDataDirBtn_ = nullptr;
    ElaPushButton* openConfigDirBtn_ = nullptr;

    QVector<LinuxDesktopIntegration::ExternalCommand> pendingCommands_;
    QPointer<QProcess> activeProcess_;
    QTimer* commandTimeoutTimer_ = nullptr;
    QString batchSuccessTitle_;
    QString batchSuccessMessage_;
    QStringList batchWarnings_;
    QStringList batchMissingTools_;
};

#endif // CLASSTOPLAND_NEXT_LINUXSETTINGSTAB_H
