#pragma once

#include "../../CourseBar/CourseBarStylePainter.h"
#include <ElaScrollPageArea.h>
#include <ElaPushButton.h>

class CourseBarPreview final : public ElaScrollPageArea
{
public:
    explicit CourseBarPreview(QWidget* parent);
    CourseBarAppearanceConfig style;
    int backdrop = 0;
    bool notification = false;
    bool lowContrast() const;
protected:
    void paintEvent(QPaintEvent*) override;
};

class CourseBarPresetCard final : public ElaPushButton
{
public:
    CourseBarPresetCard(const CourseBarPreset& preset, QWidget* parent);
    CourseBarPreset preset;
protected:
    void paintEvent(QPaintEvent*) override;
};
