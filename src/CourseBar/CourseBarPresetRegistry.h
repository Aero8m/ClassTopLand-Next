#pragma once

#include "../Core/Model/CourseBarConfig.h"

class CourseBarComponentRegistry;

namespace CourseBarPresetRegistry {
QList<CourseBarPreset> all(const CourseBarAppearanceSettings& settings, const CourseBarComponentRegistry* plugins);
QString currentName(const CourseBarAppearanceSettings& settings, const QList<CourseBarPreset>& presets);
}
