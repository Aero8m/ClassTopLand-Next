#include "PluginManifest.h"
#include "../Model/CourseBarAppearanceConfig.h"
#include "PluginQuickPanelRegistry.h"
#include "PluginWindowProperties.h"
#include "PluginContracts.h"
#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMetaEnum>
#include <QRegularExpression>
#include <QSet>
#include <QUrl>
#include <functional>
#include <optional>
#include <utility>

namespace Plugins
{
QJsonObject error(const QString &code, const QString &message)
{
    return {{QStringLiteral("code"), code}, {QStringLiteral("message"), message}};
}
QList<PermissionEntry> permissionEntries(const QJsonObject &permissions)
{
    QList<PermissionEntry> entries;
    const auto courses = permissions.value(QStringLiteral("courses")).toString();
    if (courses == QStringLiteral("read"))
        entries.append({QStringLiteral("读取课程信息（当前课程、课表与上下课状态）"), {}});
    else if (!courses.isEmpty())
        entries.append({QStringLiteral("课程信息权限：%1").arg(courses), {}});

    const auto profiles = permissions.value(QStringLiteral("profiles")).toString();
    if (profiles == QStringLiteral("read-current"))
        entries.append({QStringLiteral("读取当前课程档案（科目、时间线与周课表）"), {}});
    else if (profiles == QStringLiteral("write-current"))
        entries.append({QStringLiteral("修改并保存当前课程档案（科目、时间线与周课表）"), {}});
    else if (!profiles.isEmpty())
        entries.append({QStringLiteral("课程档案权限：%1").arg(profiles), {}});

    const auto settings = permissions.value(QStringLiteral("settings")).toString();
    if (settings == QStringLiteral("read") || settings == QStringLiteral("read-config"))
        entries.append({QStringLiteral("读取应用普通设置"), {}});
    else if (settings == QStringLiteral("write") || settings == QStringLiteral("write-config"))
        entries.append({QStringLiteral("修改并保存应用普通设置"), {}});
    else if (!settings.isEmpty())
        entries.append({QStringLiteral("应用设置权限：%1").arg(settings), {}});

    const auto restricted = permissions.value(QStringLiteral("restrictedSettings")).toString();
    if (restricted == QStringLiteral("read"))
        entries.append({QStringLiteral("读取插件管理与受限系统配置"), {}});
    else if (restricted == QStringLiteral("write"))
        entries.append({QStringLiteral("修改宿主受限管理设置，并可为其他插件授权或撤权（高敏感权限，生效后无需再次确认）"), {}});
    else if (!restricted.isEmpty())
        entries.append({QStringLiteral("受限设置权限：%1").arg(restricted), {}});

    if (permissions.value(QStringLiteral("audio")).toBool())
        entries.append({QStringLiteral("播放声音及语音朗读"), {}});

    if (permissions.value(QStringLiteral("onlineTts")).toBool())
        entries.append({QStringLiteral("使用在线语音及缓存，允许将朗读文字发给微软"), {}});

    if (permissions.value(QStringLiteral("notifications")).toBool())
        entries.append({QStringLiteral("发送桌面系统通知"), {}});

    if (permissions.contains(QStringLiteral("network")))
    {
        const auto network = permissions.value(QStringLiteral("network"));
        const auto originsVal = network.toObject().value(QStringLiteral("origins")).toArray();
        QStringList origins;
        for (const auto &item : originsVal)
        {
            const auto origin = item.toString();
            if (!origin.isEmpty())
                origins << origin;
        }
        if (!origins.isEmpty())
            entries.append({QStringLiteral("访问网络域名："), std::move(origins)});
    }

    static const QSet<QString> knownKeys{
        QStringLiteral("courses"), QStringLiteral("profiles"), QStringLiteral("settings"),
        QStringLiteral("restrictedSettings"), QStringLiteral("notifications"), QStringLiteral("audio"), QStringLiteral("onlineTts"), QStringLiteral("network")};
    for (auto it = permissions.constBegin(); it != permissions.constEnd(); ++it)
    {
        if (knownKeys.contains(it.key()))
            continue;
        const auto compact = it.value().isString()
            ? it.value().toString()
            : QString::fromUtf8(QJsonDocument(QJsonArray{it.value()}).toJson(QJsonDocument::Compact)).trimmed();
        entries.append({QStringLiteral("其他权限（%1）：%2").arg(it.key(), compact), {}});
    }
    return entries;
}

QString permissionDescription(const QJsonObject &permissions)
{
    const auto entries = permissionEntries(permissions);
    if (entries.isEmpty())
        return QStringLiteral("无额外权限");
    QStringList lines;
    for (const auto &entry : entries)
    {
        lines << QStringLiteral("• ") + entry.description;
        for (const auto &detail : entry.details)
            lines << QStringLiteral("  - ") + detail;
    }
    return lines.join(QLatin1Char('\n'));
}
bool validId(const QString &id)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-z][a-z0-9-]*(?:\\.[a-z][a-z0-9-]*)+\\z"));
    static const QRegularExpression reserved(QStringLiteral("\\A(?:con|prn|aux|nul|com[0-9]|lpt[0-9])\\z"));
    if (id.size() > 128 || !pattern.match(id).hasMatch())
        return false;
    for (const auto &part : id.split('.'))
        if (reserved.match(part).hasMatch())
            return false;
    return true;
}
bool within(const QString &root, const QString &path)
{
    const auto base = QFileInfo(root).canonicalFilePath();
    const auto target = QFileInfo(path).canonicalFilePath();
    return !base.isEmpty() && !target.isEmpty() &&
           target.startsWith(base + QLatin1Char('/'),
#ifdef Q_OS_WIN
                             Qt::CaseInsensitive
#else
                             Qt::CaseSensitive
#endif
           );
}
QString origin(const QUrl &url)
{
    if (!url.isValid() || url.host().isEmpty() || !url.userInfo().isEmpty() ||
        (url.scheme() != QStringLiteral("https") && url.scheme() != QStringLiteral("http")))
        return {};
    QUrl base;
    base.setScheme(url.scheme().toLower());
    base.setHost(url.host().toLower());
    const int port = url.port(url.scheme() == QStringLiteral("https") ? 443 : 80);
    if (port != (url.scheme() == QStringLiteral("https") ? 443 : 80))
        base.setPort(port);
    return base.toString(QUrl::RemovePath | QUrl::RemoveQuery | QUrl::RemoveFragment);
}
namespace
{
bool isIdentifierToken(const QString &text)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z][A-Za-z0-9]{0,127}\\z"));
    return pattern.match(text).hasMatch();
}

} // namespace
QString resolvePackageIconImage(const QString &directory, const QString &relativePath, QString *error)
{
    if (relativePath.isEmpty() || relativePath.size() > 256 || QDir::isAbsolutePath(relativePath) ||
        relativePath.startsWith(QLatin1Char('/')) || relativePath.startsWith(QLatin1Char('\\')) ||
        relativePath.contains(QLatin1Char(':')))
    {
        if (error)
            *error = QStringLiteral("icon 必须使用包内相对图片路径，例如 assets/icon.png");
        return {};
    }
    for (const QChar ch : relativePath)
    {
        if (ch.unicode() < 0x20)
        {
            if (error)
                *error = QStringLiteral("icon 图片路径包含无效字符");
            return {};
        }
    }
    const QString candidate = QDir(directory).filePath(relativePath);
    const QFileInfo info(candidate);
    if (info.isSymLink() || info.isJunction() || !within(directory, candidate) || !info.isFile())
    {
        if (error)
            *error = isIdentifierToken(relativePath)
                         ? QStringLiteral("icon 必须为有效的 ElaIconType 图标名称或包内图片相对路径，例如 Clock 或 assets/icon.png")
                         : QStringLiteral("icon 图片文件不存在或路径越界");
        return {};
    }
    constexpr qint64 maxIconBytes = 1024 * 1024;
    if (info.size() <= 0 || info.size() > maxIconBytes)
    {
        if (error)
            *error = QStringLiteral("icon 图片文件为空或超过 1 MiB");
        return {};
    }
    const QString canonical = info.canonicalFilePath();
    QImageReader reader(canonical);
    reader.setDecideFormatFromContent(true);
    reader.setAutoTransform(true);
    static const QSet<QByteArray> allowedFormats = {
        QByteArrayLiteral("png"), QByteArrayLiteral("jpg"), QByteArrayLiteral("jpeg"),
        QByteArrayLiteral("ico"), QByteArrayLiteral("bmp"), QByteArrayLiteral("webp")};
    const QByteArray format = reader.format().toLower();
    if (!allowedFormats.contains(format) || !reader.canRead())
    {
        if (error)
            *error = QStringLiteral("icon 仅支持有效的 PNG、JPG、ICO、BMP 或 WebP 图片");
        return {};
    }
    constexpr int maxDimension = 2048;
    const QSize declaredSize = reader.size();
    if (declaredSize.isValid() &&
        (declaredSize.width() <= 0 || declaredSize.height() <= 0 ||
         declaredSize.width() > maxDimension || declaredSize.height() > maxDimension))
    {
        if (error)
            *error = QStringLiteral("icon 图片尺寸不能超过 2048×2048");
        return {};
    }
    const QImage image = reader.read();
    if (image.isNull() || image.width() <= 0 || image.height() <= 0 ||
        image.width() > maxDimension || image.height() > maxDimension)
    {
        if (error)
            *error = QStringLiteral("icon 图片无法解码或尺寸无效");
        return {};
    }
    return canonical;
}
std::optional<ElaIconType::IconName> parseElaIconName(const QString &text)
{
    if (!isIdentifierToken(text))
        return std::nullopt;
    bool known = false;
    const int code = QMetaEnum::fromType<ElaIconType::IconName>().keyToValue(text.toUtf8().constData(), &known);
    if (!known)
        return std::nullopt;
    return static_cast<ElaIconType::IconName>(code);
}
Manifest Manifest::read(const QString &directory)
{
    Manifest m;
    m.directory = QFileInfo(directory).canonicalFilePath();
    m.name = QFileInfo(directory).fileName();
    auto bad = [&](const QString &why)
    {
        m.failure = why;
        return m;
    };
    const auto path = QDir(directory).filePath(QStringLiteral("manifest.json"));
    if (!within(directory, path))
        return bad(QStringLiteral("清单不存在或路径越界"));
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 64 * 1024)
        return bad(QStringLiteral("清单无法读取或超过 64 KiB"));
    const auto bytes = file.readAll();
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(bytes, &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return bad(QStringLiteral("清单不是有效 JSON 对象"));
    const auto value = doc.object();
    m.id = value.value(QStringLiteral("id")).toString();
    m.name = value.value(QStringLiteral("name")).toString();
    m.version = value.value(QStringLiteral("version")).toString();
    m.description = value.value(QStringLiteral("description")).toString();
    m.permissions = value.value(QStringLiteral("permissions")).toObject();
    m.contributions = value.value(QStringLiteral("contributions")).toObject();
    static const QRegularExpression versionPattern(
        QStringLiteral("\\A[0-9]+\\.[0-9]+\\.[0-9]+(?:-[a-zA-Z0-9.-]+)?\\z"));
    if (!validId(m.id) || m.name.trimmed().isEmpty() || m.name.size() > 128 ||
        !versionPattern.match(m.version).hasMatch())
        return bad(QStringLiteral("插件 ID、名称或版本无效"));
    m.apiVersion = value.value(QStringLiteral("apiVersion")).toInt();
    if (value.value(QStringLiteral("manifestVersion")) != QJsonValue(3) ||
        !supportsApi(m.apiVersion))
        return bad(QStringLiteral("需要升级：仅支持插件 manifestVersion=3、apiVersion=2 或 3；有页面的插件必须声明 contributions.mainPage"));
    const bool hasSidebarIcon = value.contains(QStringLiteral("sidebarIcon"));
    if (hasSidebarIcon)
    {
        const auto sidebar = value.value(QStringLiteral("sidebarIcon"));
        const auto parsed = sidebar.isString() ? parseElaIconName(sidebar.toString()) : std::nullopt;
        if (!parsed)
            return bad(QStringLiteral("sidebarIcon 必须为有效的 ElaIconType 图标名称，例如 Clock 或 ArrowsRotate"));
        m.sidebarIcon = *parsed;
    }
    if (value.contains(QStringLiteral("icon")))
    {
        const auto icon = value.value(QStringLiteral("icon"));
        const auto text = icon.toString();
        if (!icon.isString() || text.trimmed().isEmpty() || text.size() > 256)
            return bad(QStringLiteral("icon 必须为有效的 ElaIconType 图标名称或包内图片相对路径"));
        if (const auto parsed = parseElaIconName(text))
        {
            m.iconName = (*parsed == ElaIconType::None) ? ElaIconType::PuzzlePiece : *parsed;
            if (!hasSidebarIcon)
                m.sidebarIcon = *parsed;
        }
        else
        {
            QString imageError;
            const auto resolved = resolvePackageIconImage(m.directory, text, &imageError);
            if (resolved.isEmpty())
                return bad(imageError);
            m.iconPath = resolved;
        }
    }
    if ((!value.value(QStringLiteral("permissions")).isUndefined() &&
         !value.value(QStringLiteral("permissions")).isObject()) ||
        (!value.value(QStringLiteral("contributions")).isUndefined() &&
         !value.value(QStringLiteral("contributions")).isObject()))
        return bad(QStringLiteral("权限或贡献必须是对象"));
    for (auto it = m.permissions.begin(); it != m.permissions.end(); ++it)
    {
        const auto key = it.key();
        if (key == QStringLiteral("courses") && it.value() == QJsonValue(QStringLiteral("read")))
            continue;
        if (key == QStringLiteral("profiles") && (it.value() == QJsonValue(QStringLiteral("read-current")) ||
                                                  it.value() == QJsonValue(QStringLiteral("write-current"))))
            continue;
        if (key == QStringLiteral("settings") && it.value().isString() &&
            QStringList{QStringLiteral("read"), QStringLiteral("write"), QStringLiteral("read-config"),
                        QStringLiteral("write-config")}.contains(it.value().toString()))
            continue;
        if (key == QStringLiteral("restrictedSettings") && (it.value() == QJsonValue(QStringLiteral("read")) ||
                                                           it.value() == QJsonValue(QStringLiteral("write"))))
            continue;
        if (key == QStringLiteral("onlineTts") && it.value().isBool()) {
            if (it.value().toBool() && !m.permissions.value(QStringLiteral("audio")).toBool())
                return bad(QStringLiteral("onlineTts 需要同时声明 audio 权限"));
            continue;
        }
        if ((key == QStringLiteral("notifications") || key == QStringLiteral("audio")) && it.value().isBool())
            continue;
        if (key == QStringLiteral("network") && it.value().isObject())
        {
            const auto origins = it.value().toObject().value(QStringLiteral("origins"));
            if (!origins.isArray() || origins.toArray().size() > 32)
                return bad(QStringLiteral("network.origins 无效"));
            for (const auto &item : origins.toArray())
                if (!item.isString() || origin(QUrl(item.toString())) != item.toString())
                    return bad(QStringLiteral("网络授权必须使用规范化 origin"));
            continue;
        }
        return bad(QStringLiteral("未知或无效权限：%1").arg(key));
    }
    static const QRegularExpression localId(QStringLiteral("\\A[a-zA-Z][a-zA-Z0-9_-]{0,63}\\z"));
    for (auto it = m.contributions.begin(); it != m.contributions.end(); ++it)
    {
        if (it.key() == QStringLiteral("mainPage"))
            continue;
        QStringList kinds{QStringLiteral("pages"), QStringLiteral("courseBarComponents"), QStringLiteral("actions")};
        if (m.apiVersion == 3)
            kinds << QStringLiteral("courseBarPresets") << QStringLiteral("windows") << QStringLiteral("quickPanelButtons");
        if (!kinds.contains(it.key()) ||
            !it.value().isArray() || it.value().toArray().size() > 32)
            return bad(QStringLiteral("无效的贡献列表"));
        QSet<QString> ids;
        for (const auto &item : it.value().toArray())
        {
            const auto object = item.toObject();
            const auto id = object.value(QStringLiteral("id")).toString();
            if (!item.isObject() || !localId.match(id).hasMatch() || ids.contains(id) ||
                object.value(QStringLiteral("name")).toString().trimmed().isEmpty())
                return bad(QStringLiteral("贡献 ID 或名称无效／重复"));
            if (it.key() == QStringLiteral("courseBarPresets"))
            {
                for (const auto& key : object.keys())
                    if (!QStringList{"id", "name", "appearance"}.contains(key))
                        return bad(id + QStringLiteral(": 未知预设字段 ") + key);
                CourseBarAppearanceConfig style;
                QString reason;
                if (!CourseBarAppearanceConfig::parse(object.value("appearance"), style, &reason))
                    return bad(id + QStringLiteral(": ") + reason);
            }
            else if (it.key() == QStringLiteral("quickPanelButtons"))
            {
                const auto failure = PluginQuickPanelRegistry::validate(m, object);
                if (!failure.isEmpty()) return bad(id + QStringLiteral(": ") + failure);
            }
            else if (it.key() == QStringLiteral("windows"))
            {
                for (const auto &key : object.keys())
                    if (!QStringList{"id", "name", "ui", "options"}.contains(key))
                        return bad(id + QStringLiteral(": 未知窗口字段 ") + key);
                const auto file = object.value(QStringLiteral("ui")).toString();
                if (file.isEmpty() || QDir::isAbsolutePath(file) ||
                    (object.contains(QStringLiteral("options")) && !object.value(QStringLiteral("options")).isObject()))
                    return bad(id + QStringLiteral(": 窗口需要包内 ui 和有效的 options"));
                const auto failure = PluginWindowProperties::validate(object.value(QStringLiteral("options")).toObject(), directory);
                if (!failure.isEmpty()) return bad(id + QStringLiteral(": ") + failure);
                const auto prepared = prepareUi(QDir(directory).filePath(file), directory, UiKind::Window);
                if (!prepared.error.isEmpty()) return bad(id + QStringLiteral(": ") + prepared.error);
                for (const auto &diagnostic : prepared.diagnostics) m.uiDiagnostics.append(diagnostic);
            }
            else if (it.key() == QStringLiteral("actions")) {
                if (object.contains("automation")) {
                    if (object.value("inputSchema").toObject().value("type").toString() != "object")
                        return bad(QStringLiteral("自动化扩展的输入须为对象"));
                    const auto role = object.value("automation").toString();
                    if (role != "trigger" && role != "condition" && role != "action" && role != "variable")
                        return bad(QStringLiteral("无效的自动化扩展类型"));
                    if ((role == "trigger" || role == "condition") && object.value("outputSchema").toObject().value("type") != QStringLiteral("boolean"))
                        return bad(QStringLiteral("自动化触发器和条件须返回布尔值"));
                }
                if (object.value(QStringLiteral("description")).toString().trimmed().isEmpty()) return bad(QStringLiteral("动作缺少说明"));
                for (const auto &schema : {QStringLiteral("inputSchema"), QStringLiteral("outputSchema")}) {
                    const auto error = validateSchema(object.value(schema).toObject());
                    if (!error.isEmpty()) return bad(id + QStringLiteral(": ") + error);
                }
                if(object.contains(QStringLiteral("timeoutMs")) && (!object.value(QStringLiteral("timeoutMs")).isDouble() || object.value(QStringLiteral("timeoutMs")).toDouble()!=object.value(QStringLiteral("timeoutMs")).toInt() || object.value(QStringLiteral("timeoutMs")).toInt()<100 || object.value(QStringLiteral("timeoutMs")).toInt()>60000)) return bad(QStringLiteral("timeoutMs 必须为 100～60000 的整数"));
                if (!object.value(QStringLiteral("requiredPermissions")).isArray()) return bad(QStringLiteral("动作必须声明 requiredPermissions"));
                for (const auto &permission : object.value(QStringLiteral("requiredPermissions")).toArray())
                    if (!permission.isString() || !m.permissions.contains(permission.toString())) return bad(QStringLiteral("动作引用了未声明权限"));
            } else {
                if (it.key() == QStringLiteral("pages") && !QStringList{QStringLiteral("function"), QStringLiteral("settings")}.contains(object.value(QStringLiteral("purpose")).toString()))
                    return bad(QStringLiteral("页面 purpose 必须为 function 或 settings"));
                const bool page = it.key() == QStringLiteral("pages");
                if (object.contains(QStringLiteral("layoutPreset")) && (!page || !object.value(QStringLiteral("layoutPreset")).isString() ||
                    object.value(QStringLiteral("layoutPreset")).toString() != (object.value(QStringLiteral("purpose")) == QStringLiteral("settings") ? QStringLiteral("settings") : QStringLiteral("content"))))
                    return bad(id + QStringLiteral(": layoutPreset 与页面用途不匹配"));
                if (object.contains(QStringLiteral("settingsLayoutPreset")) && (page || !object.contains(QStringLiteral("settingsUi")) ||
                    object.value(QStringLiteral("settingsLayoutPreset")) != QStringLiteral("settings")))
                    return bad(id + QStringLiteral(": settingsLayoutPreset 仅支持带 settingsUi 的 settings 版式"));
                for (const auto &key : {QStringLiteral("ui"), QStringLiteral("settingsUi")}) {
                    if (key == QStringLiteral("settingsUi") && !object.contains(key)) continue;
                    const auto ui = object.value(key).toString();
                    if (QDir::isAbsolutePath(ui)) return bad(id + QStringLiteral(": UI 必须使用包内相对路径"));
                    const auto prepared = prepareUi(QDir(directory).filePath(ui), directory,
                        it.key() == QStringLiteral("courseBarComponents") && key == QStringLiteral("ui")
                            ? UiKind::Component : key == QStringLiteral("settingsUi") ? UiKind::ComponentSettings : UiKind::Page,
                        object.value(key == QStringLiteral("settingsUi") ? QStringLiteral("settingsLayoutPreset") : QStringLiteral("layoutPreset")).toString());
                    if (!prepared.error.isEmpty()) return bad(id + QStringLiteral(": ") + prepared.error);
                    for (const auto &diagnostic : prepared.diagnostics) m.uiDiagnostics.append(diagnostic);
                }
                if (object.contains(QStringLiteral("displayPolicy")) && !QStringList{QStringLiteral("expandedOnly"), QStringLiteral("whenAvailable")}.contains(object.value(QStringLiteral("displayPolicy")).toString()))
                    return bad(QStringLiteral("无效的 displayPolicy"));
            }
            ids.insert(id);
        }
    }
    const auto pages = m.contributions.value(QStringLiteral("pages")).toArray();
    const auto mainPage = m.contributions.value(QStringLiteral("mainPage"));
    if (pages.isEmpty())
    {
        if (!mainPage.isUndefined())
            return bad(QStringLiteral("无页面插件不得声明 contributions.mainPage"));
    }
    else
    {
        bool found = false;
        for (const auto &page : pages)
            if (page.toObject().value(QStringLiteral("id")) == mainPage)
                found = true;
        if (!mainPage.isString() || !found)
            return bad(QStringLiteral("contributions.mainPage 必须引用 pages 中唯一的主页面 ID"));
    }
    const auto entry = value.value(QStringLiteral("entry")).toString();
    if (!QDir::isRelativePath(entry) || entry.contains(QLatin1Char(':')) ||
        entry.contains(QLatin1Char('\\')) || entry.split(QLatin1Char('/')).contains(QStringLiteral("..")))
        return bad(QStringLiteral("入口必须位于包内"));
    m.entry = QFileInfo(QDir(directory).filePath(entry)).canonicalFilePath();
    if (entry.isEmpty() || !within(directory, m.entry) || !QFileInfo(m.entry).isFile() ||
        QFileInfo(m.entry).size() > 2 * 1024 * 1024)
        return bad(QStringLiteral("入口不存在、越界或超过 2 MiB"));
    const QDir package(m.directory);
    QDirIterator files(m.directory, QDir::Files | QDir::Hidden | QDir::System | QDir::NoSymLinks,
                       QDirIterator::Subdirectories);
    QStringList paths;
    qint64 size = 0;
    while (files.hasNext()) {
        const auto filename = files.next();
        if (!within(m.directory, filename) || paths.size() >= 512 ||
            (size += files.fileInfo().size()) > 16 * 1024 * 1024)
            return bad(QStringLiteral("插件包路径越界或超过大小限制"));
        paths.append(package.relativeFilePath(filename));
    }
    paths.sort();
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &path : std::as_const(paths)) {
        QFile file(package.filePath(path));
        if (!file.open(QIODevice::ReadOnly)) return bad(file.errorString());
        QCryptographicHash content(QCryptographicHash::Sha256);
        if (!content.addData(&file)) return bad(file.errorString());
        hash.addData(path.toUtf8());
        hash.addData(QByteArrayView("\0", 1));
        hash.addData(content.result());
        m.fileHashes.insert(path, content.result());
    }
    m.fingerprint = hash.result().toHex();
    return m;
}
} // namespace Plugins
