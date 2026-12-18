#pragma once

#include <QJsonObject>
#include <QList>
#include <QString>

struct CourseBarAppearanceConfig
{
    struct Background {
        QString mode = QStringLiteral("acrylic"), color = QStringLiteral("#ffffff");
        int opacity = 40, radius = 0;
    } background;
    struct Border {
        bool enabled = false;
        QString color = QStringLiteral("#ffffff");
        int opacity = 60, width = 1;
    } border;
    struct Text {
        QString fontFamily = QStringLiteral("Microsoft YaHei UI");
        int fontSize = 20, fontWeight = 400;
        QString color = QStringLiteral("#000000"), activeColor = QStringLiteral("#000000");
    } text;
    struct Highlight {
        QString color = QStringLiteral("#c8c8c8");
        int opacity = 30, radius = 0;
    } highlight;
    struct Progress {
        bool enabled = true;
        QString color = QStringLiteral("theme"), trackColor = QStringLiteral("theme");
        int trackOpacity = 45, height = 4, radius = 0;
    } progress;
    struct Handle {
        QString color = QStringLiteral("#c8c8c8");
        int opacity = 50;
    } handle;
    struct Notification {
        bool showIcon = true;
        int iconSize = 35, fontSize = 24;
        QString color = QStringLiteral("theme"), textColor = QStringLiteral("#ffffff");
    } notification;

    QJsonObject toJson() const;
    static bool parse(const QJsonValue& value, CourseBarAppearanceConfig& output, QString* error);
};

struct CourseBarPreset
{
    QString id, name;
    CourseBarAppearanceConfig appearance;
    QString provider;
};

struct CourseBarAppearanceSettings
{
    CourseBarAppearanceConfig appearance;
    QString appearanceSource = QStringLiteral("builtin/classic");
    QList<CourseBarPreset> customAppearancePresets;
    QJsonArray presetsJson() const;
    bool readAppearance(const QJsonObject& bar, const QString& savedTheme, QString* error);
    bool validateAppearance(QString* error) const;
};
