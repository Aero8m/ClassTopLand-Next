#include "CourseBarPresetRegistry.h"
#include "CourseBarComponentRegistry.h"

namespace {
QList<CourseBarPreset> builtins()
{
    QList<CourseBarPreset> presets{{QStringLiteral("builtin/classic"), QStringLiteral("经典原版"), {}}};
    auto add = [&](const QString& id, const QString& name, CourseBarAppearanceConfig::Background bg,
                   const QString& text, int weight, CourseBarAppearanceConfig::Highlight highlight,
                   const QString& accent, int height) -> CourseBarAppearanceConfig& {
        CourseBarAppearanceConfig style;
        style.background = bg;
        style.text.color = style.text.activeColor = text;
        style.text.fontWeight = weight;
        style.highlight = highlight;
        style.progress = {true, accent, accent, 24, height, height / 2};
        style.handle = {text, 14};
        presets.append(CourseBarPreset{"builtin/" + id, name, style});
        return presets.last().appearance;
    };
    add("clear", QStringLiteral("清透玻璃"), {"acrylic", "#f6fcff", 52, 19},
        "#10283f", 500, {"#549cff", 32, 13}, "#0965cf", 3).border = {true, "#ffffff", 82, 1};
    add("space", QStringLiteral("深空玻璃"), {"acrylic", "#111c35", 78, 14},
        "#edf2ff", 500, {"#7279ff", 48, 10}, "#b3bcff", 4).border = {true, "#a2baff", 42, 1};
    add("minimal", QStringLiteral("极简悬浮"), {"transparent", "#ffffff", 0, 0},
        "#152137", 650, {"#ffffff", 0, 0}, "#075bd9", 3).text.activeColor = "#075bd9";
    add("cloud", QStringLiteral("云朵白"), {"solid", "#ffffff", 100, 12},
        "#263544", 400, {"#dbeeff", 100, 9}, "#2178dc", 3).border = {true, "#c8d5e2", 95, 1};
    add("midnight", QStringLiteral("午夜黑"), {"solid", "#101214", 100, 6},
        "#ffffff", 500, {"#153e48", 100, 4}, "#31eeff", 4);
    add("mint", QStringLiteral("薄荷绿"), {"solid", "#e0f5eb", 96, 17},
        "#103f35", 500, {"#68d8af", 54, 12}, "#007a5d", 4);
    add("sun", QStringLiteral("暖阳橙"), {"solid", "#fff3df", 98, 12},
        "#5b341d", 500, {"#ffb454", 60, 9}, "#c65000", 5);
    add("indigo", QStringLiteral("靛蓝胶囊"), {"solid", "#292665", 100, 25},
        "#ffffff", 600, {"#c7bcff", 100, 25}, "#7761e1", 4).text.activeColor = "#241e50";
    auto& contrast = add("contrast", QStringLiteral("高对比度"), {"solid", "#000000", 100, 0},
                         "#ffffff", 700, {"#ffeb00", 100, 0}, "#ffeb00", 6);
    contrast.text.activeColor = "#000000";
    contrast.text.fontSize = 22;
    contrast.progress.trackColor = "#000000";
    contrast.progress.trackOpacity = 100;
    contrast.progress.radius = 0;
    return presets;
}
}

QList<CourseBarPreset> CourseBarPresetRegistry::all(const CourseBarAppearanceSettings& settings,
                                                    const CourseBarComponentRegistry* plugins)
{
    static const auto defaults = builtins();
    auto result = defaults;
    if (plugins) result.append(plugins->pluginPresets());
    result.append(settings.customAppearancePresets);
    return result;
}

QString CourseBarPresetRegistry::currentName(const CourseBarAppearanceSettings& settings,
                                            const QList<CourseBarPreset>& presets)
{
    for (const auto& p : presets)
        if (p.id == settings.appearanceSource && p.appearance.toJson() == settings.appearance.toJson())
            return p.name;
    return QObject::tr("自定义");
}
