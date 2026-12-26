#pragma once

#include <QString>

class CourseBarComponentRegistry;
class QWidget;

namespace CourseBarAppearanceEditor {
void open(QWidget* parent, CourseBarComponentRegistry* registry);
QString currentAppearanceName(const CourseBarComponentRegistry* registry);
}
