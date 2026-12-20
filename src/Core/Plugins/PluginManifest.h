#pragma once
#include <ElaWidgetToolsDef.h>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <QHash>
#include <QStringList>
#include <optional>
class QUrl;

namespace Plugins
{
constexpr int MaxMessageBytes = 256 * 1024;
constexpr int MaxPlugins = 16;
QJsonObject error(const QString &code, const QString &message);
inline bool supportsApi(int version) { return version == 2 || version == 3; }
bool validId(const QString &id);
bool within(const QString &root, const QString &path);
QString origin(const QUrl &url);
std::optional<ElaIconType::IconName> parseElaIconName(const QString &text);
struct PermissionEntry
{
    QString description;
    QStringList details;
};
QList<PermissionEntry> permissionEntries(const QJsonObject &permissions);
QString permissionDescription(const QJsonObject &permissions);
QString resolvePackageIconImage(const QString &directory, const QString &relativePath, QString *error);
struct Manifest
{
    int apiVersion = 2;
    QString id, name, version, directory, entry, description, failure;
    ElaIconType::IconName sidebarIcon = ElaIconType::PuzzlePiece;
    QString iconPath;
    ElaIconType::IconName iconName = ElaIconType::PuzzlePiece;
    QJsonObject permissions, contributions;
    QByteArray fingerprint;
    QHash<QString, QByteArray> fileHashes;
    QJsonArray uiDiagnostics;
    bool valid() const
    {
        return failure.isEmpty();
    }
    static Manifest read(const QString &directory);
};
} // namespace Plugins
