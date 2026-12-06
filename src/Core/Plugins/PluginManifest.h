#pragma once
#include <ElaWidgetToolsDef.h>
#include <QJsonObject>
#include <QJsonArray>
#include <QString>
#include <optional>
class QUrl;

namespace Plugins
{
constexpr int MaxMessageBytes = 256 * 1024;
constexpr int MaxPlugins = 16;
QJsonObject error(const QString &code, const QString &message);
bool validId(const QString &id);
bool within(const QString &root, const QString &path);
QString origin(const QUrl &url);
std::optional<ElaIconType::IconName> parseElaIconName(const QString &text);
QString permissionDescription(const QJsonObject &permissions);
struct Manifest
{
    QString id, name, version, directory, entry, description, failure;
    ElaIconType::IconName sidebarIcon = ElaIconType::PuzzlePiece;
    QString iconPath;
    ElaIconType::IconName iconName = ElaIconType::PuzzlePiece;
    QJsonObject permissions, contributions;
    QByteArray fingerprint;
    QJsonArray uiDiagnostics;
    bool valid() const
    {
        return failure.isEmpty();
    }
    static Manifest read(const QString &directory);
};
} // namespace Plugins
