#include "ICourseBarComponent.h"

#include "../Core/ConfigManager/ConfigManager.h"
#include <QResizeEvent>

ICourseBarComponent::ICourseBarComponent(QWidget* parent)
    : QWidget(parent), metrics_(ConfigManager::instance().config().courseBarConfig)
{
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Ignored);
}

void ICourseBarComponent::applyMetrics(const CourseBarMetrics& metrics)
{
    const bool resized = !metrics_.sameLayout(metrics);
    if (!resized && metrics_.appearance.toJson() == metrics.appearance.toJson()) return;
    metrics_ = metrics;
    updateMetrics();
    if (resized) notifyPreferredSizeChanged();
}

void ICourseBarComponent::notifyPreferredSizeChanged()
{
    updateGeometry();
    emit preferredSizeChanged();
}

void ICourseBarComponent::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    if (height() > 0 && height() != metrics_.height) {
        auto updated = metrics_;
        updated.height = height();
        applyMetrics(updated);
    }
}
