#ifndef CLASSTOPLAND_NEXT_LINUXDESKTOPINTEGRATION_H
#define CLASSTOPLAND_NEXT_LINUXDESKTOPINTEGRATION_H

#include <QString>
#include <QStringList>
#include <QVector>

namespace LinuxDesktopIntegration
{
inline constexpr int MaxAutostartDelaySeconds = 120;

enum class EntryStatus
{
    Missing,
    Active,
    DisabledByFile,
    OutdatedPath,
    SymlinkOrError
};

struct XdgPaths
{
    QString configHome;
    QString dataHome;
    QString desktopDir;
    QStringList systemApplicationDirs;
    QStringList systemAutostartDirs;

    static XdgPaths defaultPaths();

    QString applicationsDir() const;
    QString autostartDir() const;
    QString iconsHicolorDir() const;
    QString mimeDir() const;
    QString mimePackagesDir() const;

    QString appDesktopPath() const;
    QString desktopShortcutPath() const;
    QString autostartPath() const;
    QString iconPath() const;
    QString mimePackagePath() const;
    QString ctxpkgHandlerDesktopPath() const;
};

struct ExecutableInfo
{
    QString path;
    bool isAppImage = false;
    bool exists = false;
    bool isExecutable = false;
    bool isTemporaryPath = false;
};

struct EntryState
{
    EntryStatus status = EntryStatus::Missing;
    QString path;
    QString execLine;
    QString execTarget;
    QString errorMessage;
    bool hasSystemEntry = false;
    QString systemEntryPath;
    bool hasExecutableBit = false;
    bool iconNeedsUpdate = false;
};

struct AutostartState : EntryState
{
    int delaySeconds = 0;
    bool usesLegacyGnomeDelay = false;
    bool disablePlugins = false;
    bool hiddenFlag = false;
    bool gnomeDisabledFlag = false;
};

struct IconState
{
    bool exists = false;
    bool isSymlink = false;
    QString path;
    QString errorMessage;
};

struct ToolAvailability
{
    bool updateDesktopDatabase = false;
    bool updateMimeDatabase = false;
    bool gtkUpdateIconCache = false;
    bool xdgMime = false;
    bool gio = false;
};

struct IntegrationSnapshot
{
    XdgPaths paths;
    ExecutableInfo executable;
    EntryState appDesktop;
    EntryState desktopShortcut;
    AutostartState autostart;
    EntryState ctxpkgAssociation;
    IconState icon;
    ToolAvailability tools;
};

struct ExternalCommand
{
    QString program;
    QStringList arguments;
    QString description;
};

struct EnvironmentInfo
{
    QString backendName;
    QString desktopEnvironment;
    QString sessionType;
    QString compositingStatus;
    QString osName;
    QString qtVersion;
    QString dataDir;
    ExecutableInfo executable;
    XdgPaths paths;

    QString toClipboardText() const;
};

ExecutableInfo resolveExecutableInfo();

// Freedesktop Desktop Entry Spec escaping helpers.
// General string escaping is Pass 1 (INI value level).
QString escapeDesktopString(const QString& value);
QString unescapeDesktopString(const QString& value);
// Exec argument quoting and percent doubling are Pass 2 (Exec field level).
QString quoteExecArg(const QString& arg);
QString buildExecLine(const QString& execPath, const QStringList& args = {}, const QString& fieldCode = {});
QStringList tokenizeExecLine(const QString& unescapedExecLine);
// Shell-safe launch command for manual WM configs (e.g. Hyprland/Sway/i3).
QString buildShellCommandLine(const QString& execPath, const QStringList& args = {});

QString buildAppDesktopContent(const ExecutableInfo& executable, const QString& iconPath = {});
QString buildDesktopShortcutContent(const ExecutableInfo& executable, const QString& iconPath = {});
QString buildAutostartContent(const ExecutableInfo& executable, int delaySeconds, bool disablePlugins,
                              const QString& iconPath = {});
QString buildAutostartDisableOverrideContent();
QString buildCtxpkgMimeXml();
QString buildCtxpkgHandlerDesktopContent(const ExecutableInfo& executable, const QString& iconPath = {});

IntegrationSnapshot inspect(const XdgPaths& paths = XdgPaths::defaultPaths(),
                            const ExecutableInfo& executable = resolveExecutableInfo());

bool installIcon(const XdgPaths& paths, QString* error = nullptr);
bool removeIconIfUnused(const XdgPaths& paths, bool* removed = nullptr, QString* error = nullptr);

bool installAppDesktop(const XdgPaths& paths, const ExecutableInfo& executable,
                       bool* iconInstalled = nullptr, QString* error = nullptr);
bool removeAppDesktop(const XdgPaths& paths, bool* iconRemoved = nullptr, QString* error = nullptr);

bool installDesktopShortcut(const XdgPaths& paths, const ExecutableInfo& executable,
                            bool* iconInstalled = nullptr, QString* error = nullptr);
bool removeDesktopShortcut(const XdgPaths& paths, bool* iconRemoved = nullptr, QString* error = nullptr);

bool installAutostart(const XdgPaths& paths, const ExecutableInfo& executable,
                      int delaySeconds, bool disablePlugins,
                      bool* iconInstalled = nullptr, QString* error = nullptr);
bool disableAutostart(const XdgPaths& paths, bool* wroteOverride = nullptr,
                      bool* iconRemoved = nullptr, QString* error = nullptr);

bool installCtxpkgAssociation(const XdgPaths& paths, const ExecutableInfo& executable,
                              bool* iconInstalled = nullptr, QString* error = nullptr);
bool removeCtxpkgAssociation(const XdgPaths& paths, bool* iconRemoved = nullptr, QString* error = nullptr);

QVector<ExternalCommand> commandsForIconRefresh(const XdgPaths& paths);
QVector<ExternalCommand> commandsForAppDesktopRefresh(const XdgPaths& paths, bool refreshIcon);
QVector<ExternalCommand> commandsForDesktopShortcutTrust(const XdgPaths& paths, bool refreshIcon);
QVector<ExternalCommand> commandsForCtxpkgRefresh(const XdgPaths& paths, bool installing, bool refreshIcon);

EnvironmentInfo collectEnvironmentInfo(const QString& dataDir,
                                       const XdgPaths& paths = XdgPaths::defaultPaths(),
                                       const ExecutableInfo& executable = resolveExecutableInfo());

} // namespace LinuxDesktopIntegration

#endif // CLASSTOPLAND_NEXT_LINUXDESKTOPINTEGRATION_H
