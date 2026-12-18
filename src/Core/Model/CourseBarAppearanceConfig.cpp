#include "CourseBarAppearanceConfig.h"
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>
#include <QUuid>

namespace {
bool fail(QString* error, const QString& message)
{
    if (error) *error = message;
    return false;
}

// One field list for encoding, applying partial presets and checking bounds.
template<class Style, class Visit>
void fields(Style& s, Visit visit)
{
    visit("background", "mode", s.background.mode);
    visit("background", "color", s.background.color);
    visit("background", "opacity", s.background.opacity, 0, 100);
    visit("background", "radius", s.background.radius, 0, 25);
    visit("border", "enabled", s.border.enabled);
    visit("border", "color", s.border.color);
    visit("border", "opacity", s.border.opacity, 0, 100);
    visit("border", "width", s.border.width, 0, 5);
    visit("text", "fontFamily", s.text.fontFamily);
    visit("text", "fontSize", s.text.fontSize, 12, 32);
    visit("text", "fontWeight", s.text.fontWeight, 100, 900);
    visit("text", "color", s.text.color);
    visit("text", "activeColor", s.text.activeColor);
    visit("highlight", "color", s.highlight.color);
    visit("highlight", "opacity", s.highlight.opacity, 0, 100);
    visit("highlight", "radius", s.highlight.radius, 0, 25);
    visit("progress", "enabled", s.progress.enabled);
    visit("progress", "color", s.progress.color);
    visit("progress", "trackColor", s.progress.trackColor);
    visit("progress", "trackOpacity", s.progress.trackOpacity, 0, 100);
    visit("progress", "height", s.progress.height, 1, 12);
    visit("progress", "radius", s.progress.radius, 0, 6);
    visit("handle", "color", s.handle.color);
    visit("handle", "opacity", s.handle.opacity, 0, 100);
    visit("notification", "showIcon", s.notification.showIcon);
    visit("notification", "iconSize", s.notification.iconSize, 12, 45);
    visit("notification", "fontSize", s.notification.fontSize, 12, 38);
    visit("notification", "color", s.notification.color);
    visit("notification", "textColor", s.notification.textColor);
}
}

QJsonObject CourseBarAppearanceConfig::toJson() const
{
    QJsonObject result;
    fields(*this, [&](const QString& group, const QString& key, const auto& field, int = 0, int = 0) {
        auto section = result.value(group).toObject();
        section.insert(key, field);
        result.insert(group, section);
    });
    return result;
}

bool CourseBarAppearanceConfig::parse(const QJsonValue& value, CourseBarAppearanceConfig& output, QString* error)
{
    if (!value.isObject()) return fail(error, QStringLiteral("appearance 必须是对象"));
    CourseBarAppearanceConfig candidate;
    auto remaining = value.toObject();
    QString problem;
    fields(candidate, [&](const QString& group, const QString& key, auto& field, int min = 0, int max = 0) {
        if (!problem.isEmpty() || !remaining.contains(group)) return;
        const QString path = QStringLiteral("appearance.%1.%2").arg(group, key);
        if (!remaining.value(group).isObject()) {
            problem = QStringLiteral("appearance.%1 必须是对象").arg(group);
            return;
        }
        auto section = remaining.value(group).toObject();
        const auto v = section.take(key);
        if (section.isEmpty()) remaining.remove(group);
        else remaining.insert(group, section);
        if (v.isUndefined()) return;
        using T = std::decay_t<decltype(field)>;
        if constexpr (std::is_same_v<T, bool>) {
            if (!v.isBool()) problem = path + QStringLiteral(" 必须是布尔值");
            else field = v.toBool();
        } else if constexpr (std::is_same_v<T, int>) {
            const int n = v.toInt(-1);
            if (n < min || n > max) problem = path + QStringLiteral(" 必须是 %1～%2 的整数").arg(min).arg(max);
            else field = n;
        } else {
            const QString str = v.toString();
            static const QRegularExpression color(QStringLiteral(R"(\A#[a-fA-F0-9]{6}\z)"));
            if (key == QLatin1StringView("mode")) {
                if (str != "acrylic" && str != "solid" && str != "transparent")
                    problem = path + QStringLiteral(" 仅支持 acrylic、solid、transparent");
            } else if (key == QLatin1StringView("fontFamily")) {
                if (str.trimmed().isEmpty() || str.size() > 128) problem = path + QStringLiteral(" 字体名称无效");
            } else if (group == "text" || key == "textColor") {
                if (!color.match(str).hasMatch()) problem = path + QStringLiteral(" 必须为固定颜色 #RRGGBB");
            } else if (str != "theme" && !color.match(str).hasMatch()) {
                problem = path + QStringLiteral(" 必须为 #RRGGBB 或 theme");
            }
            field = str;
        }
    });
    if (!problem.isEmpty()) return fail(error, problem);
    if (!remaining.isEmpty()) {
        auto it = remaining.constBegin();
        const auto keys = it.value().toObject().keys();
        return fail(error, QStringLiteral("未知字段 appearance.") + it.key() +
                    (keys.isEmpty() ? QString() : "." + keys.first()));
    }
    // Older styles derived notification size from the regular text.
    if (!value.toObject().value("notification").toObject().contains("fontSize"))
        candidate.notification.fontSize = qRound(candidate.text.fontSize * 1.2);
    output = candidate;
    return true;
}

QJsonArray CourseBarAppearanceSettings::presetsJson() const
{
    QJsonArray array;
    for (const auto& p : customAppearancePresets)
        array.append(QJsonObject{{"id", p.id}, {"name", p.name}, {"appearance", p.appearance.toJson()}});
    return array;
}

bool CourseBarAppearanceSettings::readAppearance(const QJsonObject& bar, const QString& savedTheme, QString* error)
{
    // Migrate only previously saved styles. Preserve the old accent as a
    // fixed RGB value unless it would be identical to the background.
    auto readStyle = [&](const QJsonValue& value, CourseBarAppearanceConfig& style) {
        if (!value.isObject()) return CourseBarAppearanceConfig::parse(value, style, error);
        auto object = value.toObject();
        auto fixText = [&](const QString& group, const QString& key, const QString& background) {
            auto section = object.value(group).toObject();
            if (section.value(key) != QStringLiteral("theme")) return;
            const int rgb = savedTheme.mid(1).toInt(nullptr, 16);
            const int brightness = 299 * (rgb >> 16) + 587 * ((rgb >> 8) & 255) + 114 * (rgb & 255);
            const auto contrast = brightness >= 128000 ? QStringLiteral("#000000") : QStringLiteral("#ffffff");
            const bool same = background == "theme" || background.compare(savedTheme, Qt::CaseInsensitive) == 0;
            section.insert(key, same ? contrast : savedTheme);
            object.insert(group, section);
        };
        const auto background = object.value("background").toObject().value("color").toString("#ffffff");
        const auto highlight = object.value("highlight").toObject();
        fixText("text", "color", background);
        fixText("text", "activeColor", highlight.value("opacity").toInt(30) >= 50
            ? highlight.value("color").toString("#c8c8c8") : background);
        fixText("notification", "textColor", object.value("notification").toObject().value("color").toString("theme"));
        return CourseBarAppearanceConfig::parse(object, style, error);
    };
    CourseBarAppearanceSettings result;
    if (bar.contains("appearance") &&
        !readStyle(bar.value("appearance"), result.appearance)) return false;
    if (bar.contains("appearanceSource")) {
        if (!bar.value("appearanceSource").isString()) return fail(error, QStringLiteral("appearanceSource 必须是字符串"));
        result.appearanceSource = bar.value("appearanceSource").toString();
    }
    const auto presets = bar.value("customAppearancePresets");
    if (!presets.isUndefined() && !presets.isArray()) return fail(error, QStringLiteral("customAppearancePresets 必须是数组"));
    for (const auto& value : presets.toArray()) {
        const auto p = value.toObject();
        CourseBarPreset preset{p.value("id").toString(), p.value("name").toString()};
        if (!readStyle(p.value("appearance"), preset.appearance)) return false;
        result.customAppearancePresets.append(preset);
    }
    if (!result.validateAppearance(error)) return false;
    *this = result;
    return true;
}

bool CourseBarAppearanceSettings::validateAppearance(QString* error) const
{
    CourseBarAppearanceConfig checked;
    if (!CourseBarAppearanceConfig::parse(appearance.toJson(), checked, error)) return false;
    QSet<QUuid> ids;
    for (const auto& p : customAppearancePresets) {
        const QUuid id(p.id);
        if (id.isNull() || ids.contains(id) || p.name.trimmed().isEmpty() || p.name.size() > 64)
            return fail(error, QStringLiteral("个人预设名称或 ID 无效或 ID 重复"));
        ids.insert(id);
        if (!CourseBarAppearanceConfig::parse(p.appearance.toJson(), checked, error)) return false;
    }
    return true;
}
