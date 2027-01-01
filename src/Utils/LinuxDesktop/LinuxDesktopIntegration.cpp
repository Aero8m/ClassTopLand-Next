#include "LinuxDesktopIntegration.h"

#include "../LinuxWindow/LinuxWindowHelper.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMap>
#include <QPainter>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>
#include <algorithm>
#include <optional>

namespace LinuxDesktopIntegration
{
namespace
{
constexpr char kDesktopFileName[] = "classtopland-next.desktop";
constexpr char kCtxpkgHandlerFileName[] = "classtopland-next-ctxpkg.desktop";
constexpr char kCtxpkgMimeFileName[] = "classtopland-next-ctxpkg.xml";
constexpr char kCtxpkgMimeType[] = "application/x-classtopland-ctxpkg";
constexpr char kIconName[] = "classtopland-next";
constexpr char kIconFileName[] = "classtopland-next.png";
constexpr char kAutostartDelayFlag[] = "--autostart-delay";
constexpr char kDisablePluginsFlag[] = "--disable-plugins";
constexpr char kInstallPluginFlag[] = "--install-plugin";

constexpr QFileDevice::Permissions kRegularFilePerms =
    QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadGroup | QFileDevice::ReadOther;
constexpr QFileDevice::Permissions kExecutableFilePerms =
    kRegularFilePerms | QFileDevice::ExeOwner | QFileDevice::ExeGroup | QFileDevice::ExeOther;

bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

QString normalizeDir(const QString& path)
{
    const QString cleaned = QDir::cleanPath(path);
    return cleaned.isEmpty() ? QString() : QDir(cleaned).absolutePath();
}

void appendUniqueDir(QStringList& out, const QString& raw, const QString& exclude)
{
    const QString normalized = normalizeDir(raw);
    if (normalized.isEmpty() || normalized == exclude || out.contains(normalized))
        return;
    out.append(normalized);
}

QString findSystemEntry(const QStringList& dirs, const QString& fileName)
{
    for (const QString& dir : dirs) {
        const QString candidate = QDir(dir).filePath(fileName);
        if (QFileInfo::exists(candidate))
            return candidate;
    }
    return {};
}

bool isReservedExecChar(QChar ch)
{
    static const QString kReserved = QStringLiteral("\"'\\><~|&;$*?()#`");
    return ch.isSpace() || kReserved.contains(ch);
}

bool writeBytesAtomically(const QString& path, const QByteArray& bytes,
                          QFileDevice::Permissions perms, QString* error)
{
    const QFileInfo target(path);
    if (target.isSymLink()) {
        return fail(error, QStringLiteral("目标路径是符号链接，已拒绝覆盖：%1").arg(path));
    }
    if (target.exists() && !target.isFile()) {
        return fail(error, QStringLiteral("目标路径不是普通文件：%1").arg(path));
    }
    const QString parentDir = target.absolutePath();
    if (!QDir().mkpath(parentDir)) {
        return fail(error, QStringLiteral("无法创建目录：%1").arg(parentDir));
    }
    QSaveFile file(path);
    file.setDirectWriteFallback(false);
    if (!file.open(QIODevice::WriteOnly)) {
        return fail(error, QStringLiteral("无法写入文件 %1：%2").arg(path, file.errorString()));
    }
    if (file.write(bytes) != bytes.size()) {
        const QString err = file.errorString();
        file.cancelWriting();
        return fail(error, QStringLiteral("写入文件失败 %1：%2").arg(path, err));
    }
    if (!file.commit()) {
        return fail(error, QStringLiteral("提交文件失败 %1：%2").arg(path, file.errorString()));
    }
    if (!QFile::setPermissions(path, perms)) {
        return fail(error, QStringLiteral("文件已写入，但设置权限失败：%1").arg(path));
    }
    return true;
}

bool writeUtf8Atomically(const QString& path, const QString& content,
                         QFileDevice::Permissions perms, QString* error)
{
    return writeBytesAtomically(path, content.toUtf8(), perms, error);
}

bool removeRegularFileIfPresent(const QString& path, bool* removed, QString* error)
{
    if (removed) *removed = false;
    const QFileInfo info(path);
    if (info.isSymLink()) {
        return fail(error, QStringLiteral("目标路径是符号链接，已拒绝删除：%1").arg(path));
    }
    if (!info.exists())
        return true;
    if (!info.isFile()) {
        return fail(error, QStringLiteral("目标路径不是普通文件，已拒绝删除：%1").arg(path));
    }
    if (!QFile::remove(path)) {
        return fail(error, QStringLiteral("无法删除文件：%1").arg(path));
    }
    if (removed) *removed = true;
    return true;
}

std::optional<QMap<QString, QString>> readDesktopEntryGroup(const QString& path, QString* error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        if (error) *error = QStringLiteral("无法读取文件：%1").arg(file.errorString());
        return std::nullopt;
    }
    const QString text = QString::fromUtf8(file.readAll());
    if (file.error() != QFileDevice::NoError) {
        if (error) *error = QStringLiteral("读取文件出错：%1").arg(file.errorString());
        return std::nullopt;
    }

    QMap<QString, QString> entries;
    bool inDesktopEntry = false;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (QString line : lines) {
        if (line.endsWith(QLatin1Char('\r')))
            line.chop(1);
        const QString trimmed = line.trimmed();
        if (trimmed.isEmpty() || trimmed.startsWith(QLatin1Char('#')))
            continue;
        if (trimmed.startsWith(QLatin1Char('[')) && trimmed.endsWith(QLatin1Char(']'))) {
            if (inDesktopEntry)
                break;
            inDesktopEntry = (trimmed == QLatin1String("[Desktop Entry]"));
            continue;
        }
        if (!inDesktopEntry)
            continue;
        const qsizetype eq = line.indexOf(QLatin1Char('='));
        if (eq <= 0)
            continue;
        const QString key = line.left(eq).trimmed();
        const QString rawValue = line.mid(eq + 1);
        // Preserve leading spaces only when escaped as \s; strip unescaped separator whitespace.
        entries.insert(key, rawValue.trimmed());
    }
    return entries;
}

bool parseDesktopBool(const QString& value, bool defaultValue = false)
{
    const QString lower = value.trimmed().toLower();
    if (lower == QLatin1String("true")) return true;
    if (lower == QLatin1String("false")) return false;
    return defaultValue;
}

bool pathsMatchExecutable(const QString& execTarget, const QString& tryExec, const ExecutableInfo& executable)
{
    if (execTarget.isEmpty() || executable.path.isEmpty())
        return false;
    if (execTarget != executable.path)
        return false;
    if (!tryExec.isEmpty() && tryExec != executable.path)
        return false;
    const QFileInfo info(execTarget);
    return info.exists() && info.isFile();
}

bool buildIconPngBytes(QByteArray& outBytes, QString* error)
{
    QImage source(QStringLiteral(":/res/images/icon.png"));
    if (source.isNull()) {
        return fail(error, QStringLiteral("无法读取内置应用图标资源 :/res/images/icon.png"));
    }
    source = source.convertToFormat(QImage::Format_RGBA8888);
    const QImage scaled = source.scaled(256, 256, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QImage canvas(256, 256, QImage::Format_RGBA8888);
    canvas.fill(Qt::transparent);
    QPainter painter(&canvas);
    painter.drawImage((256 - scaled.width()) / 2, (256 - scaled.height()) / 2, scaled);
    painter.end();

    QBuffer buffer(&outBytes);
    if (!buffer.open(QIODevice::WriteOnly) || !canvas.save(&buffer, "PNG")) {
        return fail(error, QStringLiteral("无法编码 256x256 PNG 应用图标"));
    }
    return true;
}

bool ensureIconInstalled(const XdgPaths& paths, bool* iconInstalled, QString* error)
{
    if (iconInstalled) *iconInstalled = false;
    const QFileInfo info(paths.iconPath());
    if (info.isSymLink()) {
        return fail(error, QStringLiteral("图标路径是符号链接，已拒绝覆盖：%1").arg(paths.iconPath()));
    }
    if (info.exists() && info.isFile())
        return true;
    if (!installIcon(paths, error))
        return false;
    if (iconInstalled) *iconInstalled = true;
    return true;
}

bool desktopFileReferencesIcon(const QString& path, const QString& iconPath)
{
    const QFileInfo info(path);
    if (info.isSymLink() || !info.exists() || !info.isFile())
        return false;
    const auto entries = readDesktopEntryGroup(path, nullptr);
    if (!entries)
        return false;
    if (parseDesktopBool(entries->value(QStringLiteral("Hidden"))))
        return false;
    const QString iconValue = unescapeDesktopString(entries->value(QStringLiteral("Icon")));
    return iconValue == QLatin1String(kIconName) || (!iconPath.isEmpty() && iconValue == iconPath);
}

QString resolveIconFieldValue(const QString& iconPath)
{
    return iconPath.isEmpty() ? QString::fromLatin1(kIconName) : escapeDesktopString(iconPath);
}

bool iconValueNeedsUpdate(const QString& unescapedIconValue, const QString& expectedIconPath)
{
    if (expectedIconPath.isEmpty())
        return false;
    if (unescapedIconValue != expectedIconPath)
        return true;
    const QFileInfo iconInfo(expectedIconPath);
    return iconInfo.isSymLink() || !iconInfo.exists() || !iconInfo.isFile();
}

void appendKdeCacheRefreshIfAvailable(QVector<ExternalCommand>& commands)
{
    if (QStandardPaths::findExecutable(QStringLiteral("kbuildsycoca6")).isEmpty())
        return;
    commands.append({
        QStringLiteral("kbuildsycoca6"),
        {},
        QStringLiteral("刷新 KDE 应用服务缓存")
    });
}

QString commonDesktopHeader(const QString& name, const QString& genericName, const QString& comment)
{
    QString out;
    out += QStringLiteral("[Desktop Entry]\n");
    out += QStringLiteral("Type=Application\n");
    out += QStringLiteral("Name=%1\n").arg(escapeDesktopString(name));
    if (!genericName.isEmpty())
        out += QStringLiteral("GenericName=%1\n").arg(escapeDesktopString(genericName));
    if (!comment.isEmpty())
        out += QStringLiteral("Comment=%1\n").arg(escapeDesktopString(comment));
    return out;
}

QString shellQuote(const QString& arg)
{
    if (arg.isEmpty())
        return QStringLiteral("''");
    bool safe = true;
    for (const QChar ch : arg) {
        if (!ch.isLetterOrNumber() && !QStringLiteral("._-/+@:=,").contains(ch)) {
            safe = false;
            break;
        }
    }
    if (safe)
        return arg;
    QString escaped = arg;
    escaped.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

QString detectDesktopEnvironment()
{
    const QString current = qEnvironmentVariable("XDG_CURRENT_DESKTOP").trimmed();
    if (!current.isEmpty())
        return current;
    const QString session = qEnvironmentVariable("DESKTOP_SESSION").trimmed();
    if (!session.isEmpty())
        return session;
    return QStringLiteral("未知");
}

QString backendDisplayName(LinuxWindowHelper::Backend backend)
{
    switch (backend) {
    case LinuxWindowHelper::Backend::X11:
        return QStringLiteral("X11 (xcb)");
    case LinuxWindowHelper::Backend::WaylandLayerShell:
        return QStringLiteral("Wayland (LayerShellQt)");
    case LinuxWindowHelper::Backend::WaylandGeneric:
        return QStringLiteral("Wayland (通用，未启用 LayerShellQt)");
    case LinuxWindowHelper::Backend::None:
        break;
    }
    return QStringLiteral("未知");
}

struct SnapshotBackup
{
    bool existed = false;
    QByteArray bytes;
    QFileDevice::Permissions perms = kRegularFilePerms;
};

bool captureExistingFile(const QString& path, SnapshotBackup& backup, QString* error)
{
    const QFileInfo info(path);
    if (info.isSymLink())
        return fail(error, QStringLiteral("目标路径是符号链接，已拒绝覆盖：%1").arg(path));
    if (!info.exists()) {
        backup.existed = false;
        return true;
    }
    if (!info.isFile())
        return fail(error, QStringLiteral("目标路径不是普通文件：%1").arg(path));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return fail(error, QStringLiteral("无法读取已有文件 %1：%2").arg(path, file.errorString()));
    backup.existed = true;
    backup.bytes = file.readAll();
    backup.perms = info.permissions();
    return file.error() == QFileDevice::NoError
        ? true
        : fail(error, QStringLiteral("读取已有文件失败 %1：%2").arg(path, file.errorString()));
}

void restoreBackup(const QString& path, const SnapshotBackup& backup)
{
    if (!backup.existed) {
        QFile::remove(path);
        return;
    }
    writeBytesAtomically(path, backup.bytes, backup.perms, nullptr);
}
} // namespace

XdgPaths XdgPaths::defaultPaths()
{
    XdgPaths paths;
    paths.configHome = QStandardPaths::writableLocation(QStandardPaths::ConfigLocation);
    if (paths.configHome.isEmpty()) {
        const QString env = qEnvironmentVariable("XDG_CONFIG_HOME");
        paths.configHome = env.isEmpty() ? QDir::home().filePath(QStringLiteral(".config")) : env;
    }
    paths.configHome = normalizeDir(paths.configHome);

    paths.dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
    if (paths.dataHome.isEmpty()) {
        const QString env = qEnvironmentVariable("XDG_DATA_HOME");
        paths.dataHome = env.isEmpty() ? QDir::home().filePath(QStringLiteral(".local/share")) : env;
    }
    paths.dataHome = normalizeDir(paths.dataHome);

    paths.desktopDir = QStandardPaths::writableLocation(QStandardPaths::DesktopLocation);
    if (paths.desktopDir.isEmpty())
        paths.desktopDir = QDir::home().filePath(QStringLiteral("Desktop"));
    paths.desktopDir = normalizeDir(paths.desktopDir);

    const QString userApps = normalizeDir(paths.applicationsDir());
    for (const QString& dir : QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation))
        appendUniqueDir(paths.systemApplicationDirs, dir, userApps);

    const QString userAutostart = normalizeDir(paths.autostartDir());
    for (const QString& cfgDir : QStandardPaths::standardLocations(QStandardPaths::GenericConfigLocation))
        appendUniqueDir(paths.systemAutostartDirs, QDir(cfgDir).filePath(QStringLiteral("autostart")), userAutostart);

    return paths;
}

QString XdgPaths::applicationsDir() const
{
    return QDir(dataHome).filePath(QStringLiteral("applications"));
}

QString XdgPaths::autostartDir() const
{
    return QDir(configHome).filePath(QStringLiteral("autostart"));
}

QString XdgPaths::iconsHicolorDir() const
{
    return QDir(dataHome).filePath(QStringLiteral("icons/hicolor"));
}

QString XdgPaths::mimeDir() const
{
    return QDir(dataHome).filePath(QStringLiteral("mime"));
}

QString XdgPaths::mimePackagesDir() const
{
    return QDir(mimeDir()).filePath(QStringLiteral("packages"));
}

QString XdgPaths::appDesktopPath() const
{
    return QDir(applicationsDir()).filePath(QString::fromLatin1(kDesktopFileName));
}

QString XdgPaths::desktopShortcutPath() const
{
    return QDir(desktopDir).filePath(QString::fromLatin1(kDesktopFileName));
}

QString XdgPaths::autostartPath() const
{
    return QDir(autostartDir()).filePath(QString::fromLatin1(kDesktopFileName));
}

QString XdgPaths::iconPath() const
{
    return QDir(iconsHicolorDir()).filePath(QStringLiteral("256x256/apps/%1").arg(QString::fromLatin1(kIconFileName)));
}

QString XdgPaths::mimePackagePath() const
{
    return QDir(mimePackagesDir()).filePath(QString::fromLatin1(kCtxpkgMimeFileName));
}

QString XdgPaths::ctxpkgHandlerDesktopPath() const
{
    return QDir(applicationsDir()).filePath(QString::fromLatin1(kCtxpkgHandlerFileName));
}

ExecutableInfo resolveExecutableInfo()
{
    ExecutableInfo info;
    const QString appImage = qEnvironmentVariable("APPIMAGE").trimmed();
    if (!appImage.isEmpty()) {
        const QFileInfo appImageInfo(appImage);
        if (appImageInfo.exists() && appImageInfo.isFile()) {
            info.path = appImageInfo.absoluteFilePath();
            info.isAppImage = true;
            info.exists = true;
            info.isExecutable = appImageInfo.isExecutable();
        }
    }
    if (info.path.isEmpty()) {
        info.path = QCoreApplication::applicationFilePath();
        const QFileInfo binaryInfo(info.path);
        info.exists = binaryInfo.exists() && binaryInfo.isFile();
        info.isExecutable = binaryInfo.isExecutable();
    }
    info.isTemporaryPath = info.path.startsWith(QStringLiteral("/tmp/"))
        || info.path.startsWith(QStringLiteral("/var/tmp/"));
    return info;
}

QString escapeDesktopString(const QString& value)
{
    QString out;
    out.reserve(value.size() + 8);
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar ch = value.at(i);
        if (ch == QLatin1Char('\\')) out += QStringLiteral("\\\\");
        else if (ch == QLatin1Char('\n')) out += QStringLiteral("\\n");
        else if (ch == QLatin1Char('\r')) out += QStringLiteral("\\r");
        else if (ch == QLatin1Char('\t')) out += QStringLiteral("\\t");
        else if (i == 0 && ch == QLatin1Char(' ')) out += QStringLiteral("\\s");
        else out += ch;
    }
    return out;
}

QString unescapeDesktopString(const QString& value)
{
    QString out;
    out.reserve(value.size());
    for (qsizetype i = 0; i < value.size(); ++i) {
        const QChar ch = value.at(i);
        if (ch == QLatin1Char('\\') && i + 1 < value.size()) {
            const QChar next = value.at(++i);
            if (next == QLatin1Char('s')) out += QLatin1Char(' ');
            else if (next == QLatin1Char('n')) out += QLatin1Char('\n');
            else if (next == QLatin1Char('r')) out += QLatin1Char('\r');
            else if (next == QLatin1Char('t')) out += QLatin1Char('\t');
            else if (next == QLatin1Char('\\')) out += QLatin1Char('\\');
            else {
                out += QLatin1Char('\\');
                out += next;
            }
        } else {
            out += ch;
        }
    }
    return out;
}

QString quoteExecArg(const QString& arg)
{
    bool needsQuotes = arg.isEmpty();
    if (!needsQuotes) {
        for (const QChar ch : arg) {
            if (isReservedExecChar(ch)) {
                needsQuotes = true;
                break;
            }
        }
    }
    QString escaped;
    escaped.reserve(arg.size() + 4);
    for (const QChar ch : arg) {
        if (ch == QLatin1Char('%')) {
            // Literal '%' must be doubled in Desktop Entry Exec values.
            escaped += QStringLiteral("%%");
        } else if (needsQuotes && (ch == QLatin1Char('"') || ch == QLatin1Char('`')
                                   || ch == QLatin1Char('$') || ch == QLatin1Char('\\'))) {
            escaped += QLatin1Char('\\');
            escaped += ch;
        } else {
            escaped += ch;
        }
    }
    return needsQuotes ? (QLatin1Char('"') + escaped + QLatin1Char('"')) : escaped;
}

QString buildExecLine(const QString& execPath, const QStringList& args, const QString& fieldCode)
{
    QStringList parts;
    parts.append(quoteExecArg(execPath));
    for (const QString& arg : args)
        parts.append(quoteExecArg(arg));
    if (!fieldCode.isEmpty())
        parts.append(fieldCode);
    return parts.join(QLatin1Char(' '));
}

QStringList tokenizeExecLine(const QString& unescapedExecLine)
{
    QStringList tokens;
    QString current;
    bool inToken = false;
    bool inDoubleQuotes = false;

    for (qsizetype i = 0; i < unescapedExecLine.size(); ++i) {
        const QChar ch = unescapedExecLine.at(i);
        if (inDoubleQuotes) {
            if (ch == QLatin1Char('"')) {
                inDoubleQuotes = false;
            } else if (ch == QLatin1Char('\\') && i + 1 < unescapedExecLine.size()) {
                current += unescapedExecLine.at(++i);
            } else if (ch == QLatin1Char('%') && i + 1 < unescapedExecLine.size()
                       && unescapedExecLine.at(i + 1) == QLatin1Char('%')) {
                current += QLatin1Char('%');
                ++i;
            } else {
                current += ch;
            }
            continue;
        }

        if (ch.isSpace()) {
            if (inToken) {
                tokens.append(current);
                current.clear();
                inToken = false;
            }
            continue;
        }

        inToken = true;
        if (ch == QLatin1Char('"')) {
            inDoubleQuotes = true;
        } else if (ch == QLatin1Char('\\') && i + 1 < unescapedExecLine.size()) {
            current += unescapedExecLine.at(++i);
        } else if (ch == QLatin1Char('%') && i + 1 < unescapedExecLine.size()
                   && unescapedExecLine.at(i + 1) == QLatin1Char('%')) {
            current += QLatin1Char('%');
            ++i;
        } else {
            current += ch;
        }
    }
    if (inToken)
        tokens.append(current);
    return tokens;
}

QString buildShellCommandLine(const QString& execPath, const QStringList& args)
{
    QStringList parts;
    parts.append(shellQuote(execPath));
    for (const QString& arg : args)
        parts.append(shellQuote(arg));
    return parts.join(QLatin1Char(' '));
}

QString buildAppDesktopContent(const ExecutableInfo& executable, const QString& iconPath)
{
    const QString execLine = buildExecLine(executable.path);
    QString out = commonDesktopHeader(
        QStringLiteral("ClassTopLand Next"),
        QStringLiteral("Desktop Course Schedule"),
        QStringLiteral("基于 Qt 6 和 ElaWidgetTools-Plus 的桌面课程显示组件"));
    out += QStringLiteral("TryExec=%1\n").arg(escapeDesktopString(executable.path));
    out += QStringLiteral("Exec=%1\n").arg(escapeDesktopString(execLine));
    out += QStringLiteral("Icon=%1\n").arg(resolveIconFieldValue(iconPath));
    out += QStringLiteral("Terminal=false\n");
    out += QStringLiteral("Categories=Utility;\n");
    out += QStringLiteral("StartupNotify=false\n");
    out += QStringLiteral("StartupWMClass=ClassTopLand-Next\n");
    return out;
}

QString buildDesktopShortcutContent(const ExecutableInfo& executable, const QString& iconPath)
{
    return buildAppDesktopContent(executable, iconPath);
}

QString buildAutostartContent(const ExecutableInfo& executable, int delaySeconds, bool disablePlugins,
                              const QString& iconPath)
{
    const int clampedDelay = std::clamp(delaySeconds, 0, MaxAutostartDelaySeconds);
    QStringList args;
    if (clampedDelay > 0) {
        args.append(QString::fromLatin1(kAutostartDelayFlag));
        args.append(QString::number(clampedDelay));
    }
    if (disablePlugins)
        args.append(QString::fromLatin1(kDisablePluginsFlag));

    const QString execLine = buildExecLine(executable.path, args);
    QString out = commonDesktopHeader(
        QStringLiteral("ClassTopLand Next"),
        QStringLiteral("Desktop Course Schedule"),
        QStringLiteral("基于 Qt 6 和 ElaWidgetTools-Plus 的桌面课程显示组件"));
    out += QStringLiteral("TryExec=%1\n").arg(escapeDesktopString(executable.path));
    out += QStringLiteral("Exec=%1\n").arg(escapeDesktopString(execLine));
    out += QStringLiteral("Icon=%1\n").arg(resolveIconFieldValue(iconPath));
    out += QStringLiteral("Terminal=false\n");
    out += QStringLiteral("Hidden=false\n");
    out += QStringLiteral("X-GNOME-Autostart-enabled=true\n");
    out += QStringLiteral("StartupNotify=false\n");
    out += QStringLiteral("StartupWMClass=ClassTopLand-Next\n");
    return out;
}

QString buildAutostartDisableOverrideContent()
{
    QString out;
    out += QStringLiteral("[Desktop Entry]\n");
    out += QStringLiteral("Type=Application\n");
    out += QStringLiteral("Name=ClassTopLand Next\n");
    out += QStringLiteral("Hidden=true\n");
    return out;
}

QString buildCtxpkgMimeXml()
{
    return QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
        "  <mime-type type=\"%1\">\n"
        "    <comment>ClassTopLand Next Plugin Package</comment>\n"
        "    <comment xml:lang=\"zh_CN\">ClassTopLand Next 插件包</comment>\n"
        "    <sub-class-of type=\"application/zip\"/>\n"
        "    <glob pattern=\"*.ctxpkg\"/>\n"
        "    <icon name=\"%2\"/>\n"
        "  </mime-type>\n"
        "</mime-info>\n")
        .arg(QString::fromLatin1(kCtxpkgMimeType), QString::fromLatin1(kIconName));
}

QString buildCtxpkgHandlerDesktopContent(const ExecutableInfo& executable, const QString& iconPath)
{
    const QString execLine = buildExecLine(
        executable.path, {QString::fromLatin1(kInstallPluginFlag)}, QStringLiteral("%f"));
    QString out = commonDesktopHeader(
        QStringLiteral("ClassTopLand Next Plugin Installer"),
        {},
        QStringLiteral("安装 ClassTopLand Next 插件包 (.ctxpkg)"));
    out += QStringLiteral("Name[zh_CN]=ClassTopLand Next 插件安装器\n");
    out += QStringLiteral("TryExec=%1\n").arg(escapeDesktopString(executable.path));
    out += QStringLiteral("Exec=%1\n").arg(escapeDesktopString(execLine));
    out += QStringLiteral("Icon=%1\n").arg(resolveIconFieldValue(iconPath));
    out += QStringLiteral("Terminal=false\n");
    out += QStringLiteral("NoDisplay=true\n");
    out += QStringLiteral("MimeType=%1;\n").arg(QString::fromLatin1(kCtxpkgMimeType));
    out += QStringLiteral("StartupNotify=false\n");
    return out;
}

static EntryState inspectDesktopEntry(const QString& path, const QStringList& systemDirs,
                                      const ExecutableInfo& executable, const QString& expectedIconPath)
{
    EntryState state;
    state.path = path;
    state.systemEntryPath = findSystemEntry(systemDirs, QString::fromLatin1(kDesktopFileName));
    state.hasSystemEntry = !state.systemEntryPath.isEmpty();

    const QFileInfo info(path);
    if (info.isSymLink()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("目标路径是符号链接：%1").arg(path);
        return state;
    }
    if (!info.exists()) {
        state.status = EntryStatus::Missing;
        return state;
    }
    if (!info.isFile()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("目标路径不是普通文件：%1").arg(path);
        return state;
    }
    state.hasExecutableBit = info.isExecutable();

    QString readError;
    const auto entries = readDesktopEntryGroup(path, &readError);
    if (!entries) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = readError;
        return state;
    }
    if (parseDesktopBool(entries->value(QStringLiteral("Hidden")))) {
        state.status = EntryStatus::DisabledByFile;
        return state;
    }
    const QString unescapedExec = unescapeDesktopString(entries->value(QStringLiteral("Exec")));
    const QString tryExec = unescapeDesktopString(entries->value(QStringLiteral("TryExec")));
    const QString iconValue = unescapeDesktopString(entries->value(QStringLiteral("Icon")));
    const QStringList tokens = tokenizeExecLine(unescapedExec);
    state.execLine = unescapedExec;
    state.execTarget = tokens.isEmpty() ? QString() : tokens.first();
    state.iconNeedsUpdate = iconValueNeedsUpdate(iconValue, expectedIconPath);
    state.status = pathsMatchExecutable(state.execTarget, tryExec, executable)
        ? EntryStatus::Active
        : EntryStatus::OutdatedPath;
    return state;
}

static AutostartState inspectAutostart(const XdgPaths& paths, const ExecutableInfo& executable)
{
    AutostartState state;
    state.path = paths.autostartPath();
    state.systemEntryPath = findSystemEntry(paths.systemAutostartDirs, QString::fromLatin1(kDesktopFileName));
    state.hasSystemEntry = !state.systemEntryPath.isEmpty();

    const QFileInfo info(state.path);
    if (info.isSymLink()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("自启动文件是符号链接：%1").arg(state.path);
        return state;
    }
    if (!info.exists()) {
        state.status = EntryStatus::Missing;
        return state;
    }
    if (!info.isFile()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("自启动路径不是普通文件：%1").arg(state.path);
        return state;
    }
    state.hasExecutableBit = info.isExecutable();

    QString readError;
    const auto entries = readDesktopEntryGroup(state.path, &readError);
    if (!entries) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = readError;
        return state;
    }

    state.hiddenFlag = parseDesktopBool(entries->value(QStringLiteral("Hidden")));
    state.gnomeDisabledFlag = entries->contains(QStringLiteral("X-GNOME-Autostart-enabled"))
        && !parseDesktopBool(entries->value(QStringLiteral("X-GNOME-Autostart-enabled")), true);

    const QString unescapedExec = unescapeDesktopString(entries->value(QStringLiteral("Exec")));
    const QString tryExec = unescapeDesktopString(entries->value(QStringLiteral("TryExec")));
    const QString iconValue = unescapeDesktopString(entries->value(QStringLiteral("Icon")));
    const QStringList tokens = tokenizeExecLine(unescapedExec);
    state.execLine = unescapedExec;
    state.execTarget = tokens.isEmpty() ? QString() : tokens.first();
    state.disablePlugins = tokens.contains(QString::fromLatin1(kDisablePluginsFlag));
    state.iconNeedsUpdate = iconValueNeedsUpdate(iconValue, paths.iconPath());

    bool foundDelayFlag = false;
    for (qsizetype i = 1; i + 1 < tokens.size(); ++i) {
        if (tokens.at(i) == QLatin1String(kAutostartDelayFlag)) {
            bool ok = false;
            const int parsed = tokens.at(i + 1).toInt(&ok);
            if (ok && parsed >= 0) {
                state.delaySeconds = std::clamp(parsed, 0, MaxAutostartDelaySeconds);
                foundDelayFlag = true;
            }
            break;
        }
    }
    if (!foundDelayFlag && entries->contains(QStringLiteral("X-GNOME-Autostart-Delay"))) {
        bool ok = false;
        const int legacyDelay = entries->value(QStringLiteral("X-GNOME-Autostart-Delay")).toInt(&ok);
        if (ok && legacyDelay > 0) {
            state.delaySeconds = std::clamp(legacyDelay, 0, MaxAutostartDelaySeconds);
            state.usesLegacyGnomeDelay = true;
        }
    }

    if (state.hiddenFlag || state.gnomeDisabledFlag) {
        state.status = EntryStatus::DisabledByFile;
        return state;
    }
    state.status = pathsMatchExecutable(state.execTarget, tryExec, executable)
        ? EntryStatus::Active
        : EntryStatus::OutdatedPath;
    return state;
}

static EntryState inspectCtxpkgAssociation(const XdgPaths& paths, const ExecutableInfo& executable)
{
    EntryState state;
    state.path = paths.ctxpkgHandlerDesktopPath();
    const QString xmlPath = paths.mimePackagePath();

    const QFileInfo xmlInfo(xmlPath);
    const QFileInfo desktopInfo(state.path);
    if (xmlInfo.isSymLink() || desktopInfo.isSymLink()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("关联文件是符号链接，请手动检查后重试");
        return state;
    }
    if (!xmlInfo.exists() && !desktopInfo.exists()) {
        state.status = EntryStatus::Missing;
        return state;
    }
    if (!xmlInfo.exists() || !desktopInfo.exists()) {
        state.status = EntryStatus::OutdatedPath;
        state.errorMessage = QStringLiteral("关联文件不完整");
        return state;
    }
    if (!xmlInfo.isFile() || !desktopInfo.isFile()) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = QStringLiteral("关联路径不是普通文件");
        return state;
    }

    QFile xmlFile(xmlPath);
    if (!xmlFile.open(QIODevice::ReadOnly | QIODevice::Text)) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = xmlFile.errorString();
        return state;
    }
    const QString xmlText = QString::fromUtf8(xmlFile.readAll());
    const bool xmlValid = xmlText.contains(QString::fromLatin1(kCtxpkgMimeType))
        && xmlText.contains(QStringLiteral("*.ctxpkg"));

    QString readError;
    const auto entries = readDesktopEntryGroup(state.path, &readError);
    if (!entries) {
        state.status = EntryStatus::SymlinkOrError;
        state.errorMessage = readError;
        return state;
    }
    const QString unescapedExec = unescapeDesktopString(entries->value(QStringLiteral("Exec")));
    const QString tryExec = unescapeDesktopString(entries->value(QStringLiteral("TryExec")));
    const QString iconValue = unescapeDesktopString(entries->value(QStringLiteral("Icon")));
    const QStringList tokens = tokenizeExecLine(unescapedExec);
    state.execLine = unescapedExec;
    state.execTarget = tokens.isEmpty() ? QString() : tokens.first();
    state.iconNeedsUpdate = iconValueNeedsUpdate(iconValue, paths.iconPath());

    const bool hasInstallFlag = tokens.contains(QString::fromLatin1(kInstallPluginFlag));
    const bool hasFileCode = tokens.contains(QStringLiteral("%f")) || tokens.contains(QStringLiteral("%F"));
    const bool pathOk = pathsMatchExecutable(state.execTarget, tryExec, executable);
    state.status = (xmlValid && hasInstallFlag && hasFileCode && pathOk)
        ? EntryStatus::Active
        : EntryStatus::OutdatedPath;
    return state;
}

IntegrationSnapshot inspect(const XdgPaths& paths, const ExecutableInfo& executable)
{
    IntegrationSnapshot snapshot;
    snapshot.paths = paths;
    snapshot.executable = executable;
    const QString expectedIconPath = paths.iconPath();
    snapshot.appDesktop = inspectDesktopEntry(paths.appDesktopPath(), paths.systemApplicationDirs, executable, expectedIconPath);
    snapshot.desktopShortcut = inspectDesktopEntry(paths.desktopShortcutPath(), {}, executable, expectedIconPath);
    snapshot.autostart = inspectAutostart(paths, executable);
    snapshot.ctxpkgAssociation = inspectCtxpkgAssociation(paths, executable);

    const QFileInfo iconInfo(paths.iconPath());
    snapshot.icon.path = paths.iconPath();
    snapshot.icon.isSymlink = iconInfo.isSymLink();
    snapshot.icon.exists = iconInfo.exists() && iconInfo.isFile();
    if (snapshot.icon.isSymlink)
        snapshot.icon.errorMessage = QStringLiteral("图标路径是符号链接：%1").arg(snapshot.icon.path);

    snapshot.tools.updateDesktopDatabase = !QStandardPaths::findExecutable(QStringLiteral("update-desktop-database")).isEmpty();
    snapshot.tools.updateMimeDatabase = !QStandardPaths::findExecutable(QStringLiteral("update-mime-database")).isEmpty();
    snapshot.tools.gtkUpdateIconCache = !QStandardPaths::findExecutable(QStringLiteral("gtk-update-icon-cache")).isEmpty();
    snapshot.tools.xdgMime = !QStandardPaths::findExecutable(QStringLiteral("xdg-mime")).isEmpty();
    snapshot.tools.gio = !QStandardPaths::findExecutable(QStringLiteral("gio")).isEmpty();
    return snapshot;
}

bool installIcon(const XdgPaths& paths, QString* error)
{
    QByteArray pngBytes;
    if (!buildIconPngBytes(pngBytes, error))
        return false;
    return writeBytesAtomically(paths.iconPath(), pngBytes, kRegularFilePerms, error);
}

bool removeIconIfUnused(const XdgPaths& paths, bool* removed, QString* error)
{
    if (removed) *removed = false;
    const QString iconPath = paths.iconPath();
    const bool stillUsed = desktopFileReferencesIcon(paths.appDesktopPath(), iconPath)
        || desktopFileReferencesIcon(paths.desktopShortcutPath(), iconPath)
        || desktopFileReferencesIcon(paths.autostartPath(), iconPath)
        || desktopFileReferencesIcon(paths.ctxpkgHandlerDesktopPath(), iconPath);
    if (stillUsed)
        return true;
    return removeRegularFileIfPresent(iconPath, removed, error);
}

bool installAppDesktop(const XdgPaths& paths, const ExecutableInfo& executable,
                       bool* iconInstalled, QString* error)
{
    if (executable.path.isEmpty())
        return fail(error, QStringLiteral("无法解析当前可执行文件路径"));
    if (!ensureIconInstalled(paths, iconInstalled, error))
        return false;
    return writeUtf8Atomically(paths.appDesktopPath(),
                               buildAppDesktopContent(executable, paths.iconPath()),
                               kRegularFilePerms, error);
}

bool removeAppDesktop(const XdgPaths& paths, bool* iconRemoved, QString* error)
{
    if (iconRemoved) *iconRemoved = false;
    if (!removeRegularFileIfPresent(paths.appDesktopPath(), nullptr, error))
        return false;
    removeIconIfUnused(paths, iconRemoved, nullptr);
    return true;
}

bool installDesktopShortcut(const XdgPaths& paths, const ExecutableInfo& executable,
                            bool* iconInstalled, QString* error)
{
    if (executable.path.isEmpty())
        return fail(error, QStringLiteral("无法解析当前可执行文件路径"));
    if (!ensureIconInstalled(paths, iconInstalled, error))
        return false;
    return writeUtf8Atomically(paths.desktopShortcutPath(),
                               buildDesktopShortcutContent(executable, paths.iconPath()),
                               kExecutableFilePerms, error);
}

bool removeDesktopShortcut(const XdgPaths& paths, bool* iconRemoved, QString* error)
{
    if (iconRemoved) *iconRemoved = false;
    if (!removeRegularFileIfPresent(paths.desktopShortcutPath(), nullptr, error))
        return false;
    removeIconIfUnused(paths, iconRemoved, nullptr);
    return true;
}

bool installAutostart(const XdgPaths& paths, const ExecutableInfo& executable,
                      int delaySeconds, bool disablePlugins,
                      bool* iconInstalled, QString* error)
{
    if (executable.path.isEmpty())
        return fail(error, QStringLiteral("无法解析当前可执行文件路径"));
    if (!ensureIconInstalled(paths, iconInstalled, error))
        return false;
    return writeUtf8Atomically(paths.autostartPath(),
                               buildAutostartContent(executable, delaySeconds, disablePlugins, paths.iconPath()),
                               kRegularFilePerms, error);
}

bool disableAutostart(const XdgPaths& paths, bool* wroteOverride, bool* iconRemoved, QString* error)
{
    if (wroteOverride) *wroteOverride = false;
    if (iconRemoved) *iconRemoved = false;
    const bool hasSystemAutostart =
        !findSystemEntry(paths.systemAutostartDirs, QString::fromLatin1(kDesktopFileName)).isEmpty();
    if (hasSystemAutostart) {
        if (!writeUtf8Atomically(paths.autostartPath(), buildAutostartDisableOverrideContent(),
                                 kRegularFilePerms, error))
            return false;
        if (wroteOverride) *wroteOverride = true;
        removeIconIfUnused(paths, iconRemoved, nullptr);
        return true;
    }
    if (!removeRegularFileIfPresent(paths.autostartPath(), nullptr, error))
        return false;
    removeIconIfUnused(paths, iconRemoved, nullptr);
    return true;
}

bool installCtxpkgAssociation(const XdgPaths& paths, const ExecutableInfo& executable,
                              bool* iconInstalled, QString* error)
{
    if (executable.path.isEmpty())
        return fail(error, QStringLiteral("无法解析当前可执行文件路径"));
    if (!ensureIconInstalled(paths, iconInstalled, error))
        return false;

    const QString xmlPath = paths.mimePackagePath();
    SnapshotBackup xmlBackup;
    if (!captureExistingFile(xmlPath, xmlBackup, error))
        return false;

    if (!writeUtf8Atomically(xmlPath, buildCtxpkgMimeXml(), kRegularFilePerms, error))
        return false;

    if (!writeUtf8Atomically(paths.ctxpkgHandlerDesktopPath(),
                             buildCtxpkgHandlerDesktopContent(executable, paths.iconPath()),
                             kRegularFilePerms, error)) {
        restoreBackup(xmlPath, xmlBackup);
        return false;
    }
    return true;
}

bool removeCtxpkgAssociation(const XdgPaths& paths, bool* iconRemoved, QString* error)
{
    if (iconRemoved) *iconRemoved = false;
    QString firstError;
    if (!removeRegularFileIfPresent(paths.ctxpkgHandlerDesktopPath(), nullptr, &firstError)) {
        if (error) *error = firstError;
        return false;
    }
    if (!removeRegularFileIfPresent(paths.mimePackagePath(), nullptr, error))
        return false;
    removeIconIfUnused(paths, iconRemoved, nullptr);
    return true;
}

QVector<ExternalCommand> commandsForIconRefresh(const XdgPaths& paths)
{
    QVector<ExternalCommand> commands = {{
        QStringLiteral("gtk-update-icon-cache"),
        {QStringLiteral("-f"), QStringLiteral("-t"), paths.iconsHicolorDir()},
        QStringLiteral("刷新用户图标缓存")
    }};
    appendKdeCacheRefreshIfAvailable(commands);
    return commands;
}

QVector<ExternalCommand> commandsForAppDesktopRefresh(const XdgPaths& paths, bool refreshIcon)
{
    QVector<ExternalCommand> commands;
    if (refreshIcon) {
        commands.append({
            QStringLiteral("gtk-update-icon-cache"),
            {QStringLiteral("-f"), QStringLiteral("-t"), paths.iconsHicolorDir()},
            QStringLiteral("刷新用户图标缓存")
        });
    }
    commands.append({
        QStringLiteral("update-desktop-database"),
        {paths.applicationsDir()},
        QStringLiteral("刷新应用菜单数据库")
    });
    appendKdeCacheRefreshIfAvailable(commands);
    return commands;
}

QVector<ExternalCommand> commandsForDesktopShortcutTrust(const XdgPaths& paths, bool refreshIcon)
{
    QVector<ExternalCommand> commands;
    if (refreshIcon) {
        commands.append({
            QStringLiteral("gtk-update-icon-cache"),
            {QStringLiteral("-f"), QStringLiteral("-t"), paths.iconsHicolorDir()},
            QStringLiteral("刷新用户图标缓存")
        });
    }
    commands.append({
        QStringLiteral("gio"),
        {QStringLiteral("set"), paths.desktopShortcutPath(),
         QStringLiteral("metadata::trusted"), QStringLiteral("true")},
        QStringLiteral("标记桌面快捷方式为受信任")
    });
    return commands;
}

QVector<ExternalCommand> commandsForCtxpkgRefresh(const XdgPaths& paths, bool installing, bool refreshIcon)
{
    QVector<ExternalCommand> commands;
    if (refreshIcon) {
        commands.append({
            QStringLiteral("gtk-update-icon-cache"),
            {QStringLiteral("-f"), QStringLiteral("-t"), paths.iconsHicolorDir()},
            QStringLiteral("刷新用户图标缓存")
        });
    }
    commands.append({
        QStringLiteral("update-mime-database"),
        {paths.mimeDir()},
        QStringLiteral("刷新 MIME 类型数据库")
    });
    commands.append({
        QStringLiteral("update-desktop-database"),
        {paths.applicationsDir()},
        QStringLiteral("刷新应用菜单数据库")
    });
    if (installing) {
        commands.append({
            QStringLiteral("xdg-mime"),
            {QStringLiteral("default"), QString::fromLatin1(kCtxpkgHandlerFileName),
             QString::fromLatin1(kCtxpkgMimeType)},
            QStringLiteral("设置 .ctxpkg 默认打开方式")
        });
    }
    appendKdeCacheRefreshIfAvailable(commands);
    return commands;
}

EnvironmentInfo collectEnvironmentInfo(const QString& dataDir,
                                       const XdgPaths& paths,
                                       const ExecutableInfo& executable)
{
    EnvironmentInfo info;
    const auto backend = LinuxWindowHelper::detectBackend();
    info.backendName = backendDisplayName(backend);
    info.desktopEnvironment = detectDesktopEnvironment();
    info.sessionType = qEnvironmentVariable("XDG_SESSION_TYPE").trimmed();
    if (info.sessionType.isEmpty())
        info.sessionType = QStringLiteral("未设置");
    if (LinuxWindowHelper::isX11()) {
        info.compositingStatus = LinuxWindowHelper::isCompositingActive()
            ? QStringLiteral("已启用")
            : QStringLiteral("未启用（使用轮廓掩码回退）");
    } else if (LinuxWindowHelper::isWayland()) {
        info.compositingStatus = QStringLiteral("由合成器管理");
    } else {
        info.compositingStatus = QStringLiteral("未知");
    }
    info.osName = QStringLiteral("%1 (%2)").arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
    info.qtVersion = QString::fromLatin1(qVersion());
    info.dataDir = dataDir;
    info.executable = executable;
    info.paths = paths;
    return info;
}

QString EnvironmentInfo::toClipboardText() const
{
    const QString packageType = executable.isAppImage
        ? QStringLiteral("AppImage")
        : QStringLiteral("普通可执行文件");
    return QStringLiteral(
               "操作系统: %1\n"
               "Qt 版本: %2\n"
               "显示后端: %3\n"
               "会话类型: %4\n"
               "桌面环境: %5\n"
               "窗口合成: %6\n"
               "启动方式: %7\n"
               "可执行文件: %8\n"
               "应用数据目录: %9\n"
               "XDG_CONFIG_HOME: %10\n"
               "XDG_DATA_HOME: %11\n"
               "桌面目录: %12")
        .arg(osName, qtVersion, backendName, sessionType, desktopEnvironment, compositingStatus,
             packageType, executable.path, dataDir, paths.configHome, paths.dataHome, paths.desktopDir);
}

} // namespace LinuxDesktopIntegration
