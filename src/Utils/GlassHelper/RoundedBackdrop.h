#pragma once

#include <memory>

class QWidget;

// The Qt window paints the tint and content. This companion renders only
// the clipped backdrop, so that the compositor cannot cover the Qt pixels.
class RoundedBackdrop final
{
public:
    RoundedBackdrop();
    ~RoundedBackdrop();
    void sync(QWidget* bar, double radius, bool dockedRight);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    bool unavailable_ = false;
};
