#pragma once

#include "../../Core/Model/CourseBarConfig.h"
#include "../../CourseBar/CourseBarStylePainter.h"
#include <ElaPushButton.h>
#include <ElaScrollPageArea.h>
#include <QList>
#include <QPointer>
#include <QRectF>
#include <QString>

class CourseBarComponentRegistry;
class QMimeData;
class QTimer;

namespace CourseBarDrag {
inline constexpr auto mimeType = "application/x-qabstractitemmodeldatalist";
QMimeData* mimeData(int index, const QString& scope);
int sourceIndex(const QMimeData* mime, const QString& scope);
}

class CourseBarPreview final : public ElaScrollPageArea
{
    Q_OBJECT
public:
    explicit CourseBarPreview(QWidget* parent);
    void setInteractive(bool enabled, const QString& dragScope = {});
    void setConfig(const CourseBarConfig& config, const CourseBarComponentRegistry* registry);
    void setSelectedComponent(int index);

    CourseBarAppearanceConfig style;
    int backdrop = 0;
    bool notification = false;
    bool lowContrast() const;

signals:
    void componentSelected(int index);
    void componentMoved(int from, int to);

protected:
    bool event(QEvent* event) override;
    void paintEvent(QPaintEvent*) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    struct CourseEntry {
        int x = 0;
        int leftEdge = 0;
        int rightEdge = 0;
        int textWidth = 0;
        QString text;
        bool active = false;
    };

    struct Segment {
        int configIndex = -1;
        QString tooltip;
        QString label;
        bool placeholder = false;
        int x = 0;
        int width = 0;
        QList<CourseEntry> courses;
    };

    struct HitRegion {
        int configIndex = -1;
        QRectF rect;
        QString tooltip;
        bool placeholder = false;
    };

    void rebuildSegments();
    void updateLayout();
    QRectF selectionBox(qsizetype index) const;
    void updateHover(const QPointF& pos);
    int hitTest(const QPointF& pos) const;
    int insertionAt(const QPointF& pos) const;
    void updateAutoScroll(const QPointF& pos);
    void stopAutoScroll();
    void drawBar(QPainter& painter, const QRectF& area, const CourseBarMetrics& m,
                 const QList<Segment>& segments, int barWidth, qreal scale,
                 qreal originX, qreal originY);

    bool interactive_ = false;
    QString dragScope_;
    CourseBarConfig config_;
    QPointer<const CourseBarComponentRegistry> registry_;
    CourseBarMetrics metrics_;
    QList<Segment> segments_;
    int barWidth_ = 1;
    QList<HitRegion> hitRegions_;
    QRectF barRect_;
    QRectF handleRect_;
    qreal scale_ = 1.0;
    qreal scrollOffset_ = 0.0;
    qreal maxScroll_ = 0.0;

    int selectedIndex_ = -1;
    int hoverIndex_ = -1;
    int pressedIndex_ = -1;
    int insertion_ = -1;
    QPoint pressPos_;
    QPointF lastDragPos_;
    bool dragging_ = false;
    bool suppressOverlay_ = false;
    int autoScrollDir_ = 0;
    QTimer* autoScrollTimer_ = nullptr;
};

class CourseBarPresetCard final : public ElaPushButton
{
public:
    CourseBarPresetCard(const CourseBarPreset& preset, QWidget* parent);
    CourseBarPreset preset;
protected:
    void paintEvent(QPaintEvent*) override;
};
