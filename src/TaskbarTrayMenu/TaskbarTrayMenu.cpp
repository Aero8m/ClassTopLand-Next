#include "TaskbarTrayMenu.h"
#include "../Core/Plugins/PluginManifest.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include "../Ui/UiWidgets.h"
#include "../Utils/LinuxWindow/LinuxWindowHelper.h"
#include <QJsonObject>

#include <ElaApplication.h>
#include <ElaIconButton.h>
#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaScrollPageArea.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaWidgetToolsDef.h>

#include <QAbstractButton>
#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDateTime>
#include <QDataStream>
#include <QDrag>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDragMoveEvent>
#include <QDropEvent>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHideEvent>
#include <QIODevice>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QParallelAnimationGroup>
#include <QPropertyAnimation>
#include <QRegion>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollBar>
#include <QShortcut>
#include <QTextDocument>
#include <QTimer>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <functional>

namespace {
constexpr int PanelWidth = 380;
constexpr int PanelHeight = 480;
constexpr int AnchorGap = 10;
constexpr int CornerRadius = 6;
constexpr int SlideDistance = 12;
constexpr int OpenDuration = 180;
constexpr int CloseDuration = 140;
constexpr int ShortcutCardHeight = 56;
constexpr int ShortcutCardInset = 1;
constexpr int ScheduleCardHeight = 56;
constexpr int ScheduleCardGap = 8;
constexpr int VisibleScheduleRows = 2;
constexpr auto TrayReorderMime = "application/x-classtopland-tray-item";

struct BuiltinShortcutSpec {
    const QString* id;
    ElaIconType::IconName icon;
    const char* title;
    const char* objectName;
    void (TaskbarTrayMenu::*signal)();
};

QList<BuiltinShortcutSpec> builtinShortcutSpecs()
{
    return {
        {&TrayMenuConfig::ShortcutSettings, ElaIconType::Gear, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "设置"), "settingsButton", &TaskbarTrayMenu::settingsRequested},
        // Keep "courseEditorButton" because OnboardingController and local checks look it up by objectName.
        {&TrayMenuConfig::ShortcutProfileEditor, ElaIconType::PenToSquare, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "档案编辑"), "courseEditorButton", &TaskbarTrayMenu::profileEditorRequested},
        {&TrayMenuConfig::ShortcutReschedule, ElaIconType::CalendarDays, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "调休"), "rescheduleButton", &TaskbarTrayMenu::rescheduleWindowRequested},
        {&TrayMenuConfig::ShortcutSwap, ElaIconType::ArrowRightArrowLeft, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "换课 / 代课"), "swapClassesButton", &TaskbarTrayMenu::swapWindowRequested},
        {&TrayMenuConfig::ShortcutPlugins, ElaIconType::PuzzlePiece, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "插件中心"), "pluginsButton", &TaskbarTrayMenu::pluginsRequested},
        {&TrayMenuConfig::ShortcutAgent, ElaIconType::Robot, QT_TRANSLATE_NOOP("TaskbarTrayMenu", "AI Agent"), "agentButton", &TaskbarTrayMenu::agentRequested},
    };
}

const BuiltinShortcutSpec* findBuiltinShortcut(const QString& id)
{
    static const QList<BuiltinShortcutSpec> specs = builtinShortcutSpecs();
    for (const auto& spec : specs) {
        if (*spec.id == id) return &spec;
    }
    return nullptr;
}

QString sectionDisplayName(const QString& id)
{
    if (id == TrayMenuConfig::SectionShortcuts) return TaskbarTrayMenu::tr("快捷方式");
    if (id == TrayMenuConfig::SectionPlugins) return TaskbarTrayMenu::tr("插件快捷方式");
    if (id == TrayMenuConfig::SectionSchedule) return TaskbarTrayMenu::tr("切换课程表");
    return id;
}

ElaIconType::IconName sectionDisplayIcon(const QString& id)
{
    if (id == TrayMenuConfig::SectionShortcuts) return ElaIconType::Grid2;
    if (id == TrayMenuConfig::SectionPlugins) return ElaIconType::PuzzlePiece;
    if (id == TrayMenuConfig::SectionSchedule) return ElaIconType::CalendarDays;
    return ElaIconType::Square;
}

// Clickable horizontal card for 1-column shortcut layout.
class ShortcutRowArea final : public ElaScrollPageArea
{
public:
    explicit ShortcutRowArea(QWidget* parent) : ElaScrollPageArea(parent)
    {
        setCursor(Qt::PointingHandCursor);
    }
    ElaIconButton* button = nullptr;

protected:
    void mouseReleaseEvent(QMouseEvent* event) override
    {
        if (event->button() == Qt::LeftButton && rect().contains(event->position().toPoint()) && button && button->isEnabled()) {
            button->click();
            event->accept();
            return;
        }
        ElaScrollPageArea::mouseReleaseEvent(event);
    }
};

ElaIconButton* shortcut(QWidget* parent, QGridLayout* cards, int index, int columns, TrayMenuDensity density,
                        ElaIconType::IconName icon, const QString& text, const QString& objectName,
                        const QPixmap& pix = {})
{
    columns = qBound(TrayMenuConfig::MinColumns, columns, TrayMenuConfig::MaxColumns);
    const bool compact = density == TrayMenuDensity::Compact;
    const bool smallScreen = parent->screen() && parent->screen()->availableGeometry().height() < 630;
    const int row = index / columns;
    const int col = index % columns;

    if (columns == 1) {
        const int rowHeight = compact ? 36 : 44;
        const int iconSize = compact ? 18 : 20;
        auto* card = new ShortcutRowArea(parent);
        card->setFixedHeight(rowHeight);
        card->setBorderRadius(8);
        auto* rowLayout = new QHBoxLayout(card);
        rowLayout->setContentsMargins(10, ShortcutCardInset, 12, ShortcutCardInset);
        rowLayout->setSpacing(10);
        auto* button = pix.isNull() ? new ElaIconButton(icon, iconSize, card) : new ElaIconButton(pix, card);
        button->setObjectName(objectName);
        button->setAccessibleName(text);
        button->setBorderRadius(6);
        button->setCursor(Qt::PointingHandCursor);
        button->setFixedSize(rowHeight - 8, rowHeight - 8);
        card->button = button;
        auto* label = new ElaText(text, compact ? 13 : 14, card);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(false);
        label->setText(label->fontMetrics().elidedText(text, Qt::ElideRight, 260));
        label->setToolTip(text);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        rowLayout->addWidget(button);
        rowLayout->addWidget(label, 1);
        cards->addWidget(card, row, col);
        return button;
    }

    int cardHeight = ShortcutCardHeight;
    int iconSize = 24;
    int labelSize = 13;
    int maxLabelWidth = 144;
    if (columns == 3) {
        cardHeight = compact ? 38 : (smallScreen ? 42 : 48);
        iconSize = compact ? 18 : 20;
        labelSize = 12;
        maxLabelWidth = 96;
    } else {
        cardHeight = compact ? 44 : (smallScreen ? ShortcutCardHeight - 8 : ShortcutCardHeight);
        iconSize = compact ? 20 : 24;
        labelSize = compact ? 12 : 13;
        maxLabelWidth = 144;
    }

    auto* cell = new QWidget(parent);
    auto* column = new QVBoxLayout(cell);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(compact ? 4 : 6);
    auto* card = new ElaScrollPageArea(cell);
    card->setFixedHeight(cardHeight);
    card->setBorderRadius(8);
    auto* cardLayout = new QHBoxLayout(card);
    cardLayout->setContentsMargins(ShortcutCardInset, ShortcutCardInset, ShortcutCardInset, ShortcutCardInset);
    auto* button = pix.isNull() ? new ElaIconButton(icon, iconSize, card) : new ElaIconButton(pix, card);
    button->setObjectName(objectName);
    button->setAccessibleName(text);
    button->setBorderRadius(8);
    button->setCursor(Qt::PointingHandCursor);
    button->setFixedHeight(cardHeight - 2 * ShortcutCardInset);
    button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    cardLayout->addWidget(button);
    auto* label = new ElaText(text, labelSize, cell);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(false);
    label->setText(label->fontMetrics().elidedText(text, Qt::ElideRight, maxLabelWidth));
    label->setToolTip(text);
    label->setAlignment(Qt::AlignCenter);
    column->addWidget(card);
    column->addWidget(label);
    cards->addWidget(cell, row, col);
    return button;
}

// A real button provides tab focus and accessible checked state, while custom
// painting keeps both lines elided and all colors in the Ela theme palette.
class ScheduleCard final : public QAbstractButton
{
public:
    explicit ScheduleCard(QWidget* parent) : QAbstractButton(parent)
    {
        setFixedHeight(ScheduleCardHeight);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        setCheckable(true);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    }

    void setContent(const QString& title, const QString& detail, bool current)
    {
        setText(title);
        detail_ = detail;
        setChecked(current);
        setAccessibleName(title);
        setAccessibleDescription(detail + (current ? tr("，当前课表") : QString()));
        setToolTip(title + QLatin1Char('\n') + detail);
        setProperty("detail", detail);
        update();
    }

    QSize sizeHint() const override { return {240, ScheduleCardHeight}; }
    QSize minimumSizeHint() const override { return {0, ScheduleCardHeight}; }

protected:
    // Checking is controlled by a successful save, never by a speculative click.
    void nextCheckState() override {}
    void keyPressEvent(QKeyEvent* event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
            if (!event->isAutoRepeat()) click();
            event->accept();
            return;
        }
        QAbstractButton::keyPressEvent(event);
    }
    void paintEvent(QPaintEvent*) override
    {
        const auto mode = eTheme->getThemeMode();
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF outline = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QColor background = ElaThemeColor(mode, BasicBase);
        if (isDown()) background = ElaThemeColor(mode, BasicPress);
        else if (underMouse()) background = ElaThemeColor(mode, BasicHover);
        painter.setBrush(background);
        painter.setPen(hasFocus() ? ElaThemeColor(mode, PrimaryNormal) : ElaThemeColor(mode, BasicBorder));
        painter.drawRoundedRect(outline, 8, 8);
        if (isChecked()) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(ElaThemeColor(mode, PrimaryNormal));
            painter.drawRoundedRect(QRectF(10, 12, 3, 32), 1.5, 1.5);
        }
        QFont titleFont = font();
        titleFont.setPixelSize(14);
        titleFont.setBold(true);
        painter.setFont(titleFont);
        const QString badge = tr("当前");
        const int badgeWidth = isChecked() ? QFontMetrics(titleFont).horizontalAdvance(badge) + 22 : 0;
        const QRect titleRect(22, 8, qMax(0, width() - 34 - badgeWidth), 20);
        painter.setPen(ElaThemeColor(mode, BasicText));
        painter.drawText(titleRect, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(titleFont).elidedText(text(), Qt::ElideRight, titleRect.width()));
        if (isChecked()) {
            const QColor accent = ElaThemeColor(mode, PrimaryNormal);
            painter.setPen(QPen(accent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            const int tickX = width() - 12 - badgeWidth;
            painter.drawPolyline(QPolygonF{QPointF(tickX, 17), QPointF(tickX + 4, 21), QPointF(tickX + 11, 13)});
            painter.setPen(accent);
            painter.drawText(QRect(width() - 12 - badgeWidth + 16, 8, badgeWidth - 16, 20),
                             Qt::AlignRight | Qt::AlignVCenter, badge);
        }
        QFont detailFont = font();
        detailFont.setPixelSize(12);
        painter.setFont(detailFont);
        painter.setPen(ElaThemeColor(mode, BasicDetailsText));
        const QRect detailRect(22, 31, qMax(0, width() - 34), 18);
        painter.drawText(detailRect, Qt::AlignLeft | Qt::AlignVCenter,
                         QFontMetrics(detailFont).elidedText(detail_, Qt::ElideRight, detailRect.width()));
    }

private:
    QString detail_;
};

QScrollArea* transparentScrollArea(QWidget* parent)
{
    auto* area = AppUi::transparentScrollArea(parent);
    area->setFocusPolicy(Qt::NoFocus);
    return area;
}

QPoint boundedPosition(QPoint position, const QRect& available, const QSize& size)
{
    position.setX(qBound(available.left(), position.x(), qMax(available.left(), available.right() - size.width() + 1)));
    position.setY(qBound(available.top(), position.y(), qMax(available.top(), available.bottom() - size.height() + 1)));
    return position;
}

QPixmap loadPluginPixmap(const QJsonObject& item, qreal dpr, int logicalSize)
{
    if (!item.contains("image")) return {};
    const QString path = item.value("image").toString();
    if (path.isEmpty()) return {};
    const int size = qRound(dpr * logicalSize);
    QPixmap image(path);
    if (image.isNull()) return {};
    image = image.scaled(size, size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image.setDevicePixelRatio(dpr);
    return image;
}

QString pluginButtonKey(const QJsonObject& item)
{
    return item.value("plugin").toString() + QLatin1Char('/') + item.value("id").toString();
}
} // namespace

namespace TrayMenuInternal {
struct ReorderItem {
    QString id;
    QString title;
    QString subtitle;
    ElaIconType::IconName icon = ElaIconType::Square;
    QPixmap pixmap;
    bool visible = true;
    bool dimmed = false;
};

class ReorderList final : public QWidget
{
public:
    ReorderList(const QString& scope, QScrollArea* outerScroll, QWidget* parent)
        : QWidget(parent), scope_(scope), outerScroll_(outerScroll)
    {
        setAcceptDrops(true);
        setAutoFillBackground(false);
        layout_ = new QVBoxLayout(this);
        layout_->setContentsMargins(0, 0, 0, 0);
        layout_->setSpacing(6);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    }

    std::function<void(int from, int to)> onMoved;
    std::function<void(int index)> onToggleVisible;

    void setItems(const QList<ReorderItem>& items)
    {
        while (auto* item = layout_->takeAt(0)) {
            if (auto* w = item->widget()) {
                w->hide();
                w->deleteLater();
            }
            delete item;
        }
        rows_.clear();
        insertion_ = -1;

        for (int i = 0; i < items.size(); ++i) {
            const auto& entry = items[i];
            auto* row = new RowWidget(this, i, items.size() > 1);
            row->setFixedHeight(entry.subtitle.isEmpty() ? 42 : 50);
            row->setBorderRadius(8);
            connect(eTheme, &ElaTheme::themeModeChanged, row, [row] { row->update(); });
            connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, row, [row] { row->update(); });

            auto* rowLayout = new QHBoxLayout(row);
            rowLayout->setContentsMargins(8, 4, 6, 4);
            rowLayout->setSpacing(6);

            auto* grip = new ElaIconButton(ElaIconType::GripDotsVertical, 14, 20, 24, row);
            grip->setBorderRadius(4);
            grip->setFocusPolicy(Qt::NoFocus);
            grip->setAttribute(Qt::WA_TransparentForMouseEvents);
            grip->setEnabled(items.size() > 1);
            rowLayout->addWidget(grip);

            auto* iconView = entry.pixmap.isNull()
                ? new ElaIconButton(entry.icon, 16, 24, 24, row)
                : new ElaIconButton(entry.pixmap, row);
            iconView->setFixedSize(24, 24);
            iconView->setBorderRadius(4);
            iconView->setFocusPolicy(Qt::NoFocus);
            iconView->setAttribute(Qt::WA_TransparentForMouseEvents);
            rowLayout->addWidget(iconView);

            auto* textColumn = new QVBoxLayout;
            textColumn->setContentsMargins(0, 0, 0, 0);
            textColumn->setSpacing(0);
            const QString displayTitle = entry.visible
                ? entry.title
                : tr("%1（已隐藏）").arg(entry.title);
            auto* titleLabel = new ElaText(displayTitle, 13, row);
            titleLabel->setTextFormat(Qt::PlainText);
            titleLabel->setWordWrap(false);
            titleLabel->setText(titleLabel->fontMetrics().elidedText(displayTitle, Qt::ElideRight, 150));
            titleLabel->setToolTip(entry.title);
            titleLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
            textColumn->addWidget(titleLabel);
            if (!entry.subtitle.isEmpty()) {
                auto* subLabel = AppUi::caption(entry.subtitle, row);
                subLabel->setWordWrap(false);
                subLabel->setText(subLabel->fontMetrics().elidedText(entry.subtitle, Qt::ElideRight, 150));
                subLabel->setAttribute(Qt::WA_TransparentForMouseEvents);
                textColumn->addWidget(subLabel);
            }
            rowLayout->addLayout(textColumn, 1);

            auto* up = new ElaIconButton(ElaIconType::ChevronUp, 14, 24, 24, row);
            up->setBorderRadius(4);
            up->setToolTip(tr("上移"));
            up->setAccessibleName(tr("上移 %1").arg(entry.title));
            up->setCursor(Qt::PointingHandCursor);
            up->setEnabled(i > 0);
            connect(up, &ElaIconButton::clicked, this, [this, i] {
                if (onMoved && i > 0) onMoved(i, i - 1);
            });

            auto* down = new ElaIconButton(ElaIconType::ChevronDown, 14, 24, 24, row);
            down->setBorderRadius(4);
            down->setToolTip(tr("下移"));
            down->setAccessibleName(tr("下移 %1").arg(entry.title));
            down->setCursor(Qt::PointingHandCursor);
            down->setEnabled(i + 1 < items.size());
            connect(down, &ElaIconButton::clicked, this, [this, i] {
                if (onMoved && i + 1 < rows_.size()) onMoved(i, i + 1);
            });

            auto* toggle = new ElaIconButton(entry.visible ? ElaIconType::Eye : ElaIconType::EyeSlash, 14, 24, 24, row);
            toggle->setBorderRadius(4);
            toggle->setToolTip(entry.visible ? tr("隐藏") : tr("显示"));
            toggle->setAccessibleName(entry.visible ? tr("隐藏 %1").arg(entry.title) : tr("显示 %1").arg(entry.title));
            toggle->setCursor(Qt::PointingHandCursor);
            toggle->setIsSelected(!entry.visible);
            connect(toggle, &ElaIconButton::clicked, this, [this, i] {
                if (onToggleVisible) onToggleVisible(i);
            });

            rowLayout->addWidget(up);
            rowLayout->addWidget(down);
            rowLayout->addWidget(toggle);

            if (!entry.visible || entry.dimmed) {
                iconView->setEnabled(false);
                titleLabel->setEnabled(false);
            }

            layout_->addWidget(row);
            rows_.append(row);
        }
        update();
    }

protected:
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (decodeDrag(event->mimeData()) < 0) {
            event->ignore();
            return;
        }
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }

    void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (decodeDrag(event->mimeData()) < 0) {
            event->ignore();
            return;
        }
        const QPoint pos = event->position().toPoint();
        insertion_ = insertionAt(pos.y());
        if (outerScroll_) {
            const QPoint inScroll = mapTo(outerScroll_->viewport(), pos);
            const int viewHeight = outerScroll_->viewport()->height();
            constexpr int edge = 28;
            if (inScroll.y() < edge)
                outerScroll_->verticalScrollBar()->setValue(outerScroll_->verticalScrollBar()->value() - 10);
            else if (inScroll.y() > viewHeight - edge)
                outerScroll_->verticalScrollBar()->setValue(outerScroll_->verticalScrollBar()->value() + 10);
        }
        update();
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }

    void dragLeaveEvent(QDragLeaveEvent* event) override
    {
        insertion_ = -1;
        update();
        QWidget::dragLeaveEvent(event);
    }

    void dropEvent(QDropEvent* event) override
    {
        const int from = decodeDrag(event->mimeData());
        const int insertPos = insertionAt(event->position().toPoint().y());
        insertion_ = -1;
        update();
        if (from < 0 || from >= rows_.size()) {
            event->ignore();
            return;
        }
        int to = insertPos > from ? insertPos - 1 : insertPos;
        to = qBound(0, to, static_cast<int>(rows_.size()) - 1);
        event->setDropAction(Qt::MoveAction);
        event->accept();
        if (to != from && onMoved) onMoved(from, to);
    }

    void paintEvent(QPaintEvent* event) override
    {
        QWidget::paintEvent(event);
        if (insertion_ < 0 || rows_.isEmpty()) return;
        int y = 0;
        if (insertion_ <= 0) {
            y = rows_.first()->geometry().top() - 2;
        } else if (insertion_ >= rows_.size()) {
            y = rows_.last()->geometry().bottom() + 2;
        } else {
            y = (rows_[insertion_ - 1]->geometry().bottom() + rows_[insertion_]->geometry().top()) / 2;
        }
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(ElaThemeColor(eTheme->getThemeMode(), PrimaryNormal));
        painter.drawRoundedRect(QRectF(4, y - 1.5, qMax(0, width() - 8), 3), 1.5, 1.5);
    }

private:
    class RowWidget final : public ElaScrollPageArea
    {
    public:
        RowWidget(ReorderList* list, int index, bool draggable)
            : ElaScrollPageArea(list), list_(list), index_(index), draggable_(draggable)
        {
            if (draggable_) setCursor(Qt::OpenHandCursor);
            AppUi::excludeFromTouchScrolling(this);
        }

    protected:
        void mousePressEvent(QMouseEvent* event) override
        {
            pressed_ = draggable_ && event->button() == Qt::LeftButton;
            if (pressed_)
                pressPos_ = event->pos();
            ElaScrollPageArea::mousePressEvent(event);
        }

        void mouseReleaseEvent(QMouseEvent* event) override
        {
            pressed_ = false;
            ElaScrollPageArea::mouseReleaseEvent(event);
        }

        void mouseMoveEvent(QMouseEvent* event) override
        {
            if (!pressed_ || !draggable_ || !(event->buttons() & Qt::LeftButton)) {
                ElaScrollPageArea::mouseMoveEvent(event);
                return;
            }
            if ((event->pos() - pressPos_).manhattanLength() < QApplication::startDragDistance()) {
                ElaScrollPageArea::mouseMoveEvent(event);
                return;
            }
            pressed_ = false;
            list_->startRowDrag(this, index_);
        }

    private:
        ReorderList* list_;
        int index_;
        bool draggable_;
        bool pressed_ = false;
        QPoint pressPos_;
    };

    void startRowDrag(QWidget* row, int index)
    {
        auto* mime = new QMimeData;
        QByteArray payload;
        QDataStream stream(&payload, QIODevice::WriteOnly);
        stream << scope_ << index;
        mime->setData(QString::fromLatin1(TrayReorderMime), payload);

        QDrag drag(this);
        drag.setMimeData(mime);
        const QPixmap snapshot = row->grab();
        drag.setPixmap(snapshot);
        drag.setHotSpot(QPoint(24, row->height() / 2));
        drag.exec(Qt::MoveAction);
        insertion_ = -1;
        update();
    }

    int decodeDrag(const QMimeData* mime) const
    {
        if (!mime || !mime->hasFormat(QString::fromLatin1(TrayReorderMime))) return -1;
        QByteArray payload = mime->data(QString::fromLatin1(TrayReorderMime));
        QDataStream stream(&payload, QIODevice::ReadOnly);
        QString scope;
        int index = -1;
        stream >> scope >> index;
        if (stream.status() != QDataStream::Ok || scope != scope_ || index < 0 || index >= rows_.size())
            return -1;
        return index;
    }

    int insertionAt(int y) const
    {
        for (int i = 0; i < rows_.size(); ++i) {
            if (y < rows_[i]->geometry().center().y()) return i;
        }
        return static_cast<int>(rows_.size());
    }

    QString scope_;
    QScrollArea* outerScroll_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
    QList<QWidget*> rows_;
    int insertion_ = -1;
};
} // namespace TrayMenuInternal

TaskbarTrayMenu::TaskbarTrayMenu(QWidget* parent)
    : ElaWidget(parent)
{
    setObjectName(QStringLiteral("TaskbarTrayMenu"));
    setWindowTitle(tr("ClassTopLand Next - 快捷面板"));
    setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    setAttribute(Qt::WA_TranslucentBackground);
    setStyleSheet(QStringLiteral("#TaskbarTrayMenu { background: transparent; }"));
    setWindowFlags(Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint);
    setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
    setIsDefaultClosed(false);
    setIsFixedSize(true);
    setAppBarHeight(36);
    setAttribute(Qt::WA_QuitOnClose, false);
    LinuxWindowHelper::prepareWindow(this, LinuxWindowHelper::Role::TrayPanel, QGuiApplication::primaryScreen());
    // This panel is a layered window (translucent and frameless), so its content
    // reaches the screen only through UpdateLayeredWindow. The DWM backdrop that
    // Mica applies to the window breaks those blits, which leaves the layered
    // surface without content and the panel invisible. Keep it out of the global
    // window display mode; the ElaWidget constructor registered it.
    eApp->syncWindowDisplayMode(this, false);
    initUI();

    visibilityAnimation_ = new QParallelAnimationGroup(this);
    visibilityAnimation_->setObjectName(QStringLiteral("visibilityAnimation"));
    positionAnimation_ = new QPropertyAnimation(this, "pos", visibilityAnimation_);
    opacityAnimation_ = new QPropertyAnimation(this, "windowOpacity", visibilityAnimation_);
    visibilityAnimation_->addAnimation(positionAnimation_);
    visibilityAnimation_->addAnimation(opacityAnimation_);
    connect(visibilityAnimation_, &QParallelAnimationGroup::finished, this, [this] {
        if (hiding_) hide();
    });
    layerSlideAnimation_ = new QVariantAnimation(this);
    layerSlideAnimation_->setObjectName(QStringLiteral("layerSlideAnimation"));
    connect(layerSlideAnimation_, &QVariantAnimation::valueChanged, this, [this](const QVariant& value) {
        if (LinuxWindowHelper::isLayerShellWindow(this)) {
            const int edge = value.toInt();
            const QMargins margins = trayEdges_.testFlag(Qt::TopEdge)
                                         ? QMargins(AnchorGap, edge, AnchorGap, AnchorGap)
                                         : QMargins(AnchorGap, AnchorGap, AnchorGap, edge);
            QScreen* target = trayScreen_ ? trayScreen_.data() : QGuiApplication::primaryScreen();
            LinuxWindowHelper::updateLayerPlacement(this, trayEdges_, margins, target);
        }
    });
    connect(layerSlideAnimation_, &QVariantAnimation::finished, this, [this] {
        if (hiding_) hide();
    });

    connect(this, &ElaWidget::closeButtonClicked, this, &TaskbarTrayMenu::hideMenu);
    connect(qApp, &QGuiApplication::focusWindowChanged, this, [this] { scheduleDismissal(); });
    connect(qApp, &QGuiApplication::screenRemoved, this, [this](QScreen* removed) {
        if (trayScreen_ == removed) {
            trayScreen_.clear();
            if (layerSlideAnimation_ && layerSlideAnimation_->state() == QAbstractAnimation::Running) {
                layerSlideAnimation_->stop();
                if (hiding_) hide();
            }
        }
    });
    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { update(); });
    auto* escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    connect(escape, &QShortcut::activated, this, &TaskbarTrayMenu::handleEscape);
}

void TaskbarTrayMenu::initUI()
{
    auto* mainLayout = new QVBoxLayout(this);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    mainLayout->setSpacing(0);
    mainLayout->setSizeConstraint(QLayout::SetNoConstraint);

    bodyScroll_ = transparentScrollArea(this);
    bodyScroll_->setObjectName(QStringLiteral("trayBodyScroll"));
    bodyContent_ = new QWidget;
    bodyContent_->setObjectName(QStringLiteral("trayBody"));
    bodyContent_->setAutoFillBackground(false);
    auto* bodyLayout = new QVBoxLayout(bodyContent_);
    bodyLayout->setContentsMargins(0, 0, 0, 0);
    bodyLayout->setSpacing(0);
    bodyLayout->setSizeConstraint(QLayout::SetMinimumSize);
    bodyScroll_->setWidget(bodyContent_);
    bodyContent_->setAutoFillBackground(false);
    mainLayout->addWidget(bodyScroll_, 1);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(18, 12, 18, 14);
    header->setSpacing(10);
    applicationIcon_ = new ElaText(bodyContent_);
    applicationIcon_->setFixedSize(28, 28);
    applicationIcon_->setPixmap(windowIcon().pixmap(QSize(28, 28), devicePixelRatioF()));
    auto* name = new ElaText(QStringLiteral("ClassTopLand Next"), bodyContent_);
    name->setTextStyle(ElaTextType::Subtitle);
    name->setTextPixelSize(18);
    name->setWordWrap(false);
    header->addWidget(applicationIcon_);
    header->addWidget(name, 1);
    bodyLayout->addLayout(header);

    sectionsLayout_ = new QVBoxLayout;
    sectionsLayout_->setContentsMargins(0, 0, 0, 0);
    sectionsLayout_->setSpacing(0);
    bodyLayout->addLayout(sectionsLayout_);

    // Built-in shortcuts section
    shortcutsGroup_ = new QWidget(bodyContent_);
    shortcutsGroup_->setObjectName(QStringLiteral("shortcutsSection"));
    shortcutsLayout_ = new QVBoxLayout(shortcutsGroup_);
    shortcutsLayout_->setContentsMargins(18, 0, 18, 16);
    shortcutsLayout_->setSpacing(10);
    auto* heading = new ElaText(tr("快捷方式"), shortcutsGroup_);
    heading->setTextStyle(ElaTextType::Subtitle);
    heading->setTextPixelSize(16);
    shortcutsLayout_->addWidget(heading);
    shortcutsGrid_ = new QGridLayout;
    shortcutsGrid_->setHorizontalSpacing(8);
    shortcutsGrid_->setVerticalSpacing(12);
    shortcutsLayout_->addLayout(shortcutsGrid_);

    // Plugin shortcuts section
    pluginGroup_ = new QWidget(bodyContent_);
    pluginGroup_->setObjectName(QStringLiteral("pluginsSection"));
    pluginLayout_ = new QVBoxLayout(pluginGroup_);
    pluginLayout_->setContentsMargins(18, 0, 18, 16);
    pluginLayout_->setSpacing(10);
    auto* pluginHeading = new ElaText(tr("插件快捷方式"), pluginGroup_);
    pluginHeading->setTextStyle(ElaTextType::Subtitle);
    pluginHeading->setTextPixelSize(16);
    pluginLayout_->addWidget(pluginHeading);
    pluginGrid_ = new QGridLayout;
    pluginGrid_->setHorizontalSpacing(8);
    pluginGrid_->setVerticalSpacing(12);
    pluginLayout_->addLayout(pluginGrid_);

    // Schedule switcher section
    scheduleGroup_ = new QWidget(bodyContent_);
    scheduleGroup_->setObjectName(QStringLiteral("scheduleSection"));
    scheduleGroupLayout_ = new QVBoxLayout(scheduleGroup_);
    scheduleGroupLayout_->setContentsMargins(18, 0, 18, 16);
    scheduleGroupLayout_->setSpacing(ScheduleCardGap);
    auto* switchHeading = new ElaText(tr("切换课程表"), scheduleGroup_);
    switchHeading->setTextStyle(ElaTextType::Subtitle);
    switchHeading->setTextPixelSize(16);
    scheduleGroupLayout_->addWidget(switchHeading);
    automaticCard_ = new ScheduleCard(scheduleGroup_);
    automaticCard_->setObjectName(QStringLiteral("automaticScheduleCard"));
    automaticCard_->setProperty("scheduleId", QString());
    updateAutomaticCard();
    connect(automaticCard_, &QAbstractButton::clicked, this, [this] { requestWeekSchedule({}); });

    scheduleScroll_ = transparentScrollArea(scheduleGroup_);
    scheduleScroll_->setObjectName(QStringLiteral("scheduleListScroll"));
    auto* listContent = new QWidget;
    listContent->setAutoFillBackground(false);
    scheduleLayout_ = new QGridLayout(listContent);
    scheduleLayout_->setContentsMargins(0, 0, 0, 0);
    scheduleLayout_->setSpacing(ScheduleCardGap);
    scheduleLayout_->setColumnStretch(0, 1);
    scheduleLayout_->setColumnStretch(1, 1);
    scheduleLayout_->setAlignment(Qt::AlignTop);
    scheduleLayout_->setSizeConstraint(QLayout::SetMinimumSize);
    scheduleScroll_->setWidget(listContent);
    listContent->setAutoFillBackground(false);
    scheduleLayout_->addWidget(automaticCard_, 0, 0);
    scheduleScroll_->setFixedHeight(ScheduleCardHeight);
    scheduleGroupLayout_->addWidget(scheduleScroll_);
    scheduleEmpty_ = AppUi::caption(tr("暂无周课表，请在档案编辑中添加"), scheduleGroup_);
    scheduleEmpty_->setObjectName(QStringLiteral("scheduleEmpty"));
    scheduleGroupLayout_->addWidget(scheduleEmpty_);
    scheduleMore_ = AppUi::caption(tr("更多课表可滚动 ↓"), scheduleGroup_);
    scheduleMore_->setAlignment(Qt::AlignRight);
    scheduleMore_->hide();
    scheduleGroupLayout_->addWidget(scheduleMore_);
    scheduleError_ = AppUi::errorText({}, scheduleGroup_);
    scheduleError_->setObjectName(QStringLiteral("scheduleError"));
    scheduleError_->hide();
    scheduleGroupLayout_->addWidget(scheduleError_);

    buildEditorUI();
    editorScroll_->hide();
    mainLayout->addWidget(editorScroll_, 1);

    buildLockUI();
    lockWidget_->hide();
    mainLayout->addWidget(lockWidget_, 1);

    // The panel paints this area's background inside its rounded outline.
    footer_ = new QWidget(this);
    footer_->setFixedHeight(52);
    footer_->setAutoFillBackground(false);
    auto* footerOuter = new QHBoxLayout(footer_);
    footerOuter->setContentsMargins(0, 0, 0, 0);
    footerOuter->setSpacing(0);

    normalFooter_ = new QWidget(footer_);
    normalFooter_->setObjectName(QStringLiteral("normalFooter"));
    normalFooter_->setAutoFillBackground(false);
    auto* footerLayout = new QHBoxLayout(normalFooter_);
    footerLayout->setContentsMargins(14, 8, 14, 8);
    footerLayout->setSpacing(8);
    footerLayout->addStretch();
    editLayoutButton_ = new ElaIconButton(ElaIconType::Pen, 16, ElaWidgetToolsSize::DefaultControlHeight, ElaWidgetToolsSize::DefaultControlHeight, normalFooter_);
    editLayoutButton_->setObjectName(QStringLiteral("editLayoutButton"));
    editLayoutButton_->setBorderRadius(6);
    editLayoutButton_->setToolTip(tr("编辑布局"));
    editLayoutButton_->setAccessibleName(editLayoutButton_->toolTip());
    editLayoutButton_->setCursor(Qt::PointingHandCursor);
    restartButton_ = new ElaIconButton(ElaIconType::ArrowRotateRight, 20, ElaWidgetToolsSize::DefaultControlHeight, ElaWidgetToolsSize::DefaultControlHeight, normalFooter_);
    restartButton_->setObjectName(QStringLiteral("restartButton"));
    restartButton_->setBorderRadius(6);
    restartButton_->setToolTip(tr("重启应用"));
    restartButton_->setAccessibleName(restartButton_->toolTip());
    restartButton_->setCursor(Qt::PointingHandCursor);
    quitButton_ = new ElaIconButton(ElaIconType::ArrowRightFromBracket, 20, ElaWidgetToolsSize::DefaultControlHeight, ElaWidgetToolsSize::DefaultControlHeight, normalFooter_);
    quitButton_->setObjectName(QStringLiteral("quitButton"));
    quitButton_->setBorderRadius(6);
    setUpdateOnQuit(false);
    quitButton_->setCursor(Qt::PointingHandCursor);
    footerLayout->addWidget(editLayoutButton_);
    footerLayout->addWidget(restartButton_);
    footerLayout->addWidget(quitButton_);
    footerOuter->addWidget(normalFooter_);

    editFooter_ = new QWidget(footer_);
    editFooter_->setObjectName(QStringLiteral("editFooter"));
    editFooter_->setAutoFillBackground(false);
    auto* editFooterLayout = new QHBoxLayout(editFooter_);
    editFooterLayout->setContentsMargins(14, 8, 14, 8);
    editFooterLayout->setSpacing(8);
    resetLayoutButton_ = AppUi::compactButton(tr("恢复默认"), editFooter_);
    resetLayoutButton_->setObjectName(QStringLiteral("resetLayoutButton"));
    cancelLayoutButton_ = AppUi::compactButton(tr("取消"), editFooter_);
    cancelLayoutButton_->setObjectName(QStringLiteral("cancelLayoutButton"));
    saveLayoutButton_ = AppUi::compactButton(tr("保存"), editFooter_, true);
    saveLayoutButton_->setObjectName(QStringLiteral("saveLayoutButton"));
    for (auto* btn : {resetLayoutButton_, cancelLayoutButton_, saveLayoutButton_}) {
        btn->setBorderRadius(6);
        btn->setFixedHeight(34);
    }
    editFooterLayout->addWidget(resetLayoutButton_);
    editFooterLayout->addStretch();
    editFooterLayout->addWidget(cancelLayoutButton_);
    editFooterLayout->addWidget(saveLayoutButton_);
    editFooter_->hide();
    footerOuter->addWidget(editFooter_);

    lockFooter_ = new QWidget(footer_);
    lockFooter_->setObjectName(QStringLiteral("lockFooter"));
    lockFooter_->setAutoFillBackground(false);
    auto* lockFooterLayout = new QHBoxLayout(lockFooter_);
    lockFooterLayout->setContentsMargins(14, 8, 14, 8);
    lockFooterLayout->setSpacing(8);
    lockCancelButton_ = AppUi::compactButton(tr("取消"), lockFooter_);
    lockCancelButton_->setObjectName(QStringLiteral("lockCancelButton"));
    lockUnlockButton_ = AppUi::compactButton(tr("解锁"), lockFooter_, true);
    lockUnlockButton_->setObjectName(QStringLiteral("lockUnlockButton"));
    for (auto* btn : {lockCancelButton_, lockUnlockButton_}) {
        btn->setBorderRadius(6);
        btn->setFixedHeight(34);
    }
    lockFooterLayout->addStretch();
    lockFooterLayout->addWidget(lockCancelButton_);
    lockFooterLayout->addWidget(lockUnlockButton_);
    lockFooter_->hide();
    footerOuter->addWidget(lockFooter_);

    mainLayout->addWidget(footer_);

    connect(editLayoutButton_, &ElaIconButton::clicked, this, &TaskbarTrayMenu::enterEditMode);
    connect(restartButton_, &ElaIconButton::clicked, this, &TaskbarTrayMenu::restartRequested);
    connect(quitButton_, &ElaIconButton::clicked, this, &TaskbarTrayMenu::quitRequested);
    connect(resetLayoutButton_, &ElaPushButton::clicked, this, &TaskbarTrayMenu::resetDraftToDefault);
    connect(cancelLayoutButton_, &ElaPushButton::clicked, this, [this] { exitEditMode(true); });
    connect(saveLayoutButton_, &ElaPushButton::clicked, this, [this] {
        editorError_->hide();
        editorNotice_->hide();
        emit trayMenuConfigSaveRequested(draftConfig_);
    });
    connect(lockCancelButton_, &ElaPushButton::clicked, this, &TaskbarTrayMenu::hideMenu);
    connect(lockUnlockButton_, &ElaPushButton::clicked, this, &TaskbarTrayMenu::handleUnlockSubmit);

    rebuildNormalView();
    setFixedSize(sizeHint());
}

void TaskbarTrayMenu::buildEditorUI()
{
    editorScroll_ = transparentScrollArea(this);
    editorScroll_->setObjectName(QStringLiteral("trayEditorScroll"));
    editorContent_ = new QWidget;
    editorContent_->setObjectName(QStringLiteral("trayEditorBody"));
    auto* editorLayout = new QVBoxLayout(editorContent_);
    editorLayout->setContentsMargins(18, 12, 18, 16);
    editorLayout->setSpacing(12);
    editorLayout->setSizeConstraint(QLayout::SetMinimumSize);
    editorScroll_->setWidget(editorContent_);
    // QScrollArea::setWidget enables autoFillBackground on the inner widget;
    // clear it afterward so the panel's themed WindowBase shows through.
    editorContent_->setAutoFillBackground(false);

    auto* title = new ElaText(tr("编辑快捷面板"), editorContent_);
    title->setTextStyle(ElaTextType::Subtitle);
    title->setTextPixelSize(18);
    editorLayout->addWidget(title);

    auto* subtitle = AppUi::caption(tr("拖拽或使用箭头调整顺序，点击眼睛切换显示。编辑按钮始终保留。"), editorContent_);
    subtitle->setWordWrap(true);
    editorLayout->addWidget(subtitle);

    editorError_ = AppUi::errorText({}, editorContent_);
    editorError_->setObjectName(QStringLiteral("trayEditorError"));
    editorError_->hide();
    editorLayout->addWidget(editorError_);

    editorNotice_ = AppUi::caption({}, editorContent_);
    editorNotice_->setObjectName(QStringLiteral("trayEditorNotice"));
    editorNotice_->setWordWrap(true);
    editorNotice_->hide();
    editorLayout->addWidget(editorNotice_);

    // Layout options card (columns + density)
    auto* optionsHeading = new ElaText(tr("布局样式"), editorContent_);
    optionsHeading->setTextStyle(ElaTextType::Subtitle);
    optionsHeading->setTextPixelSize(15);
    editorLayout->addWidget(optionsHeading);

    auto* optionsCard = new ElaScrollPageArea(editorContent_);
    AppUi::configureCard(optionsCard);
    optionsCard->setBorderRadius(8);
    connect(eTheme, &ElaTheme::themeModeChanged, optionsCard, [optionsCard] { optionsCard->update(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, optionsCard, [optionsCard] { optionsCard->update(); });
    auto* optionsGrid = new QGridLayout(optionsCard);
    optionsGrid->setSizeConstraint(QLayout::SetMinimumSize);
    optionsGrid->setContentsMargins(14, 12, 14, 12);
    optionsGrid->setHorizontalSpacing(8);
    optionsGrid->setVerticalSpacing(10);
    optionsGrid->setColumnMinimumWidth(0, 48);
    optionsGrid->setColumnStretch(0, 0);
    optionsGrid->setColumnStretch(1, 1);
    optionsGrid->setColumnStretch(2, 1);
    optionsGrid->setColumnStretch(3, 1);

    auto* colLabel = new ElaText(tr("列数"), optionsCard);
    colLabel->setTextPixelSize(13);
    optionsGrid->addWidget(colLabel, 0, 0, Qt::AlignLeft | Qt::AlignVCenter);
    const QList<QPair<int, QString>> colSpecs{{1, tr("单列")}, {2, tr("双列")}, {3, tr("三列")}};
    for (int i = 0; i < colSpecs.size(); ++i) {
        const auto& spec = colSpecs[i];
        auto* btn = AppUi::compactButton(spec.second, optionsCard);
        btn->setBorderRadius(6);
        btn->setMinimumWidth(0);
        btn->setFixedHeight(32);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setProperty("trayColumns", spec.first);
        connect(btn, &ElaPushButton::clicked, this, [this, cols = spec.first] {
            draftConfig_.shortcutColumns = cols;
            editorNotice_->hide();
            refreshLayoutOptionStyles();
        });
        optionsGrid->addWidget(btn, 0, i + 1);
        columnButtons_.append(btn);
    }

    auto* densityLabel = new ElaText(tr("紧凑度"), optionsCard);
    densityLabel->setTextPixelSize(13);
    optionsGrid->addWidget(densityLabel, 1, 0, Qt::AlignLeft | Qt::AlignVCenter);
    const QList<QPair<TrayMenuDensity, QString>> densitySpecs{
        {TrayMenuDensity::Normal, tr("标准")},
        {TrayMenuDensity::Compact, tr("紧凑")}
    };
    for (int i = 0; i < densitySpecs.size(); ++i) {
        const auto& spec = densitySpecs[i];
        auto* btn = AppUi::compactButton(spec.second, optionsCard);
        btn->setBorderRadius(6);
        btn->setMinimumWidth(0);
        btn->setFixedHeight(32);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        btn->setProperty("trayDensity", static_cast<int>(spec.first));
        connect(btn, &ElaPushButton::clicked, this, [this, d = spec.first] {
            draftConfig_.density = d;
            editorNotice_->hide();
            refreshLayoutOptionStyles();
        });
        optionsGrid->addWidget(btn, 1, i + 1);
        densityButtons_.append(btn);
    }
    editorLayout->addWidget(optionsCard);

    // Sections reorder list
    auto* sectionsHeading = new ElaText(tr("分区顺序与显示"), editorContent_);
    sectionsHeading->setTextStyle(ElaTextType::Subtitle);
    sectionsHeading->setTextPixelSize(15);
    editorLayout->addWidget(sectionsHeading);
    sectionEditorList_ = new TrayMenuInternal::ReorderList(QStringLiteral("sections"), editorScroll_, editorContent_);
    sectionEditorList_->setObjectName(QStringLiteral("sectionEditorList"));
    sectionEditorList_->onMoved = [this](int from, int to) { moveSection(from, to); };
    sectionEditorList_->onToggleVisible = [this](int index) { toggleSectionVisible(index); };
    editorLayout->addWidget(sectionEditorList_);

    // Built-in shortcuts reorder list
    auto* shortcutsHeading = new ElaText(tr("内置快捷方式"), editorContent_);
    shortcutsHeading->setTextStyle(ElaTextType::Subtitle);
    shortcutsHeading->setTextPixelSize(15);
    editorLayout->addWidget(shortcutsHeading);
    shortcutsHiddenHint_ = AppUi::caption(tr("「快捷方式」分区当前已隐藏，此处修改将在重新显示分区后生效。"), editorContent_);
    shortcutsHiddenHint_->setWordWrap(true);
    shortcutsHiddenHint_->hide();
    editorLayout->addWidget(shortcutsHiddenHint_);
    shortcutEditorList_ = new TrayMenuInternal::ReorderList(QStringLiteral("shortcuts"), editorScroll_, editorContent_);
    shortcutEditorList_->setObjectName(QStringLiteral("shortcutEditorList"));
    shortcutEditorList_->onMoved = [this](int from, int to) { moveShortcut(from, to); };
    shortcutEditorList_->onToggleVisible = [this](int index) { toggleShortcutVisible(index); };
    editorLayout->addWidget(shortcutEditorList_);

    // Plugin shortcuts reorder list
    pluginEditorCard_ = new QWidget(editorContent_);
    auto* pluginEditorLayout = new QVBoxLayout(pluginEditorCard_);
    pluginEditorLayout->setContentsMargins(0, 0, 0, 0);
    pluginEditorLayout->setSpacing(10);
    auto* pluginHeading = new ElaText(tr("插件快捷方式"), pluginEditorCard_);
    pluginHeading->setTextStyle(ElaTextType::Subtitle);
    pluginHeading->setTextPixelSize(15);
    pluginEditorLayout->addWidget(pluginHeading);
    pluginsHiddenHint_ = AppUi::caption(tr("「插件快捷方式」分区当前已隐藏，此处修改将在重新显示分区后生效。"), pluginEditorCard_);
    pluginsHiddenHint_->setWordWrap(true);
    pluginsHiddenHint_->hide();
    pluginEditorLayout->addWidget(pluginsHiddenHint_);
    pluginEditorList_ = new TrayMenuInternal::ReorderList(QStringLiteral("plugins"), editorScroll_, pluginEditorCard_);
    pluginEditorList_->setObjectName(QStringLiteral("pluginEditorList"));
    pluginEditorList_->onMoved = [this](int from, int to) { movePluginButton(from, to); };
    pluginEditorList_->onToggleVisible = [this](int index) { togglePluginButtonVisible(index); };
    pluginEditorLayout->addWidget(pluginEditorList_);
    editorLayout->addWidget(pluginEditorCard_);
    editorLayout->addStretch();
}

void TaskbarTrayMenu::buildLockUI()
{
    lockWidget_ = new QWidget(this);
    lockWidget_->setObjectName(QStringLiteral("trayLockBody"));
    lockWidget_->setAutoFillBackground(false);
    auto* lockLayout = new QVBoxLayout(lockWidget_);
    lockLayout->setContentsMargins(18, 12, 18, 18);
    lockLayout->setSpacing(10);

    auto* header = new QHBoxLayout;
    header->setContentsMargins(0, 0, 0, 4);
    header->setSpacing(10);
    lockApplicationIcon_ = new ElaText(lockWidget_);
    lockApplicationIcon_->setFixedSize(28, 28);
    lockApplicationIcon_->setPixmap(windowIcon().pixmap(QSize(28, 28), devicePixelRatioF()));
    auto* name = new ElaText(QStringLiteral("ClassTopLand Next"), lockWidget_);
    name->setTextStyle(ElaTextType::Subtitle);
    name->setTextPixelSize(18);
    name->setWordWrap(false);
    header->addWidget(lockApplicationIcon_);
    header->addWidget(name, 1);
    lockLayout->addLayout(header);

    auto* titleRow = new QHBoxLayout;
    titleRow->setContentsMargins(0, 4, 0, 0);
    titleRow->setSpacing(8);
    auto* lockBadge = new ElaIconButton(ElaIconType::Lock, 16, 28, 28, lockWidget_);
    lockBadge->setBorderRadius(6);
    lockBadge->setFocusPolicy(Qt::NoFocus);
    lockBadge->setAttribute(Qt::WA_TransparentForMouseEvents);
    auto* heading = new ElaText(tr("快捷面板已锁定"), lockWidget_);
    heading->setTextStyle(ElaTextType::Subtitle);
    heading->setTextPixelSize(16);
    titleRow->addWidget(lockBadge);
    titleRow->addWidget(heading, 1);
    lockLayout->addLayout(titleRow);

    auto* description = AppUi::caption(tr("已启用密码保护，请输入密码以解锁快捷面板。"), lockWidget_);
    description->setWordWrap(true);
    lockLayout->addWidget(description);

    lockPasswordEdit_ = new ElaLineEdit(lockWidget_);
    lockPasswordEdit_->setObjectName(QStringLiteral("trayLockPasswordEdit"));
    lockPasswordEdit_->setAccessibleName(tr("密码"));
    lockPasswordEdit_->setEchoMode(QLineEdit::Password);
    lockPasswordEdit_->setPlaceholderText(tr("请输入密码"));
    lockPasswordEdit_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    lockLayout->addWidget(lockPasswordEdit_);

    lockError_ = AppUi::errorText({}, lockWidget_);
    lockError_->setObjectName(QStringLiteral("trayLockError"));
    lockError_->hide();
    lockLayout->addWidget(lockError_);
    lockLayout->addStretch();

    connect(lockPasswordEdit_, &QLineEdit::returnPressed, this, &TaskbarTrayMenu::handleUnlockSubmit);
    connect(lockPasswordEdit_, &QLineEdit::textEdited, this, [this] {
        if (lockError_->isVisible()) {
            lockError_->clear();
            lockError_->hide();
            if (locked_ && isVisible()) updateLockedPanelGeometry();
        }
    });
}

void TaskbarTrayMenu::setTrayMenuConfig(const TrayMenuConfig& config)
{
    if (trayConfig_ == config) return;
    trayConfig_ = config;
    trayConfig_.shortcutColumns = qBound(TrayMenuConfig::MinColumns, trayConfig_.shortcutColumns, TrayMenuConfig::MaxColumns);
    trayConfig_.sections = TrayMenuConfig::normalizedEntries(trayConfig_.sections, TrayMenuConfig::knownSectionIds(), false);
    trayConfig_.shortcuts = TrayMenuConfig::normalizedEntries(trayConfig_.shortcuts, TrayMenuConfig::knownShortcutIds(), false);
    if (!editing_) rebuildNormalView();
}

void TaskbarTrayMenu::confirmLayoutSaved(const TrayMenuConfig& config)
{
    trayConfig_ = config;
    trayConfig_.shortcutColumns = qBound(TrayMenuConfig::MinColumns, trayConfig_.shortcutColumns, TrayMenuConfig::MaxColumns);
    trayConfig_.sections = TrayMenuConfig::normalizedEntries(trayConfig_.sections, TrayMenuConfig::knownSectionIds(), false);
    trayConfig_.shortcuts = TrayMenuConfig::normalizedEntries(trayConfig_.shortcuts, TrayMenuConfig::knownShortcutIds(), false);
    rebuildNormalView();
    exitEditMode(true);
}

void TaskbarTrayMenu::showLayoutSaveError(const QString& message)
{
    if (!editing_) return;
    editorNotice_->hide();
    editorError_->setText(tr("保存失败：%1").arg(message));
    editorError_->show();
    editorContent_->layout()->invalidate();
    editorContent_->layout()->activate();
    editorScroll_->ensureWidgetVisible(editorError_);
}

void TaskbarTrayMenu::rebuildNormalView()
{
    rebuildBuiltinShortcuts();
    rebuildPluginShortcuts();
    rebuildSections();
    rebuildTabOrder();
    if (bodyContent_ && bodyContent_->layout()) {
        bodyContent_->layout()->invalidate();
        bodyContent_->layout()->activate();
    }
}

void TaskbarTrayMenu::rebuildBuiltinShortcuts()
{
    while (auto* item = shortcutsGrid_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->setObjectName({});
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    const int columns = qBound(TrayMenuConfig::MinColumns, trayConfig_.shortcutColumns, TrayMenuConfig::MaxColumns);
    const bool compact = trayConfig_.density == TrayMenuDensity::Compact;
    for (int col = 0; col < 3; ++col)
        shortcutsGrid_->setColumnStretch(col, col < columns ? 1 : 0);
    shortcutsGrid_->setHorizontalSpacing(columns == 3 ? 6 : 8);
    shortcutsGrid_->setVerticalSpacing(columns == 1 ? (compact ? 6 : 8) : (compact ? 8 : 12));
    shortcutsLayout_->setContentsMargins(18, 0, 18, compact ? 12 : 16);
    shortcutsLayout_->setSpacing(compact ? 8 : 10);

    const auto entries = TrayMenuConfig::normalizedEntries(trayConfig_.shortcuts, TrayMenuConfig::knownShortcutIds(), false);
    int index = 0;
    for (const auto& entry : entries) {
        if (!entry.visible) continue;
        const auto* spec = findBuiltinShortcut(entry.id);
        if (!spec) continue;
        auto* btn = shortcut(shortcutsGroup_, shortcutsGrid_, index++, columns, trayConfig_.density,
                             spec->icon, tr(spec->title), QString::fromLatin1(spec->objectName));
        connect(btn, &ElaIconButton::clicked, this, spec->signal);
    }
}

void TaskbarTrayMenu::rebuildPluginShortcuts()
{
    while (auto* item = pluginGrid_->takeAt(0)) {
        if (auto* w = item->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete item;
    }

    const int columns = qBound(TrayMenuConfig::MinColumns, trayConfig_.shortcutColumns, TrayMenuConfig::MaxColumns);
    const bool compact = trayConfig_.density == TrayMenuDensity::Compact;
    for (int col = 0; col < 3; ++col)
        pluginGrid_->setColumnStretch(col, col < columns ? 1 : 0);
    pluginGrid_->setHorizontalSpacing(columns == 3 ? 6 : 8);
    pluginGrid_->setVerticalSpacing(columns == 1 ? (compact ? 6 : 8) : (compact ? 8 : 12));
    pluginLayout_->setContentsMargins(18, 0, 18, compact ? 12 : 16);
    pluginLayout_->setSpacing(compact ? 8 : 10);

    QHash<QString, QJsonObject> byKey;
    QStringList runtimeIds;
    for (const auto& value : pluginButtons_) {
        const auto item = value.toObject();
        const QString key = pluginButtonKey(item);
        byKey.insert(key, item);
        runtimeIds.append(key);
    }

    const auto ordered = TrayMenuConfig::normalizedEntries(trayConfig_.pluginButtons, runtimeIds, true);
    int index = 0;
    const int iconPx = columns == 1 ? (compact ? 18 : 20) : (columns == 3 ? (compact ? 18 : 20) : (compact ? 20 : 24));
    for (const auto& entry : ordered) {
        if (!entry.visible || !byKey.contains(entry.id)) continue;
        const auto item = byKey.value(entry.id);
        const auto plugin = item.value("plugin").toString();
        const auto id = item.value("id").toString();
        const auto name = item.value("name").toString();
        const auto icon = Plugins::parseElaIconName(item.value("icon").toString()).value_or(ElaIconType::PuzzlePiece);
        const QPixmap image = loadPluginPixmap(item, devicePixelRatioF(), iconPx);
        auto* button = shortcut(pluginGroup_, pluginGrid_, index++, columns, trayConfig_.density, icon, name, entry.id, image);
        auto tip = item.value("owner").toString() + QStringLiteral(" · ") + name;
        if (item.contains("tooltip")) tip += QLatin1Char('\n') + item.value("tooltip").toString();
        button->setToolTip(Qt::convertFromPlainText(tip));
        button->setAccessibleDescription(tip);
        button->setIsSelected(item.value("checked").toBool());
        button->setEnabled(item.value("enabled").toBool(true));
        const auto generation = item.value("generation").toString().toULongLong();
        const bool keep = !item.value("closePanelOnClick").toBool(true);
        connect(button, &ElaIconButton::clicked, this, [this, plugin, id, generation, keep] {
            emit pluginButtonRequested(plugin, id, generation, keep);
        });
    }
}

void TaskbarTrayMenu::rebuildSections()
{
    while (auto* item = sectionsLayout_->takeAt(0))
        delete item;

    const auto sections = TrayMenuConfig::normalizedEntries(trayConfig_.sections, TrayMenuConfig::knownSectionIds(), false);
    for (const auto& entry : sections) {
        QWidget* section = nullptr;
        bool hasContent = true;
        if (entry.id == TrayMenuConfig::SectionShortcuts) {
            section = shortcutsGroup_;
            hasContent = shortcutsGrid_->count() > 0;
        } else if (entry.id == TrayMenuConfig::SectionPlugins) {
            section = pluginGroup_;
            hasContent = pluginGrid_->count() > 0;
        } else if (entry.id == TrayMenuConfig::SectionSchedule) {
            section = scheduleGroup_;
            hasContent = true;
        }
        if (!section) continue;
        sectionsLayout_->addWidget(section);
        section->setVisible(entry.visible && hasContent);
    }
}

void TaskbarTrayMenu::rebuildTabOrder()
{
    if (locked_) {
        if (lockPasswordEdit_ && lockCancelButton_)
            QWidget::setTabOrder(lockPasswordEdit_, lockCancelButton_);
        if (lockCancelButton_ && lockUnlockButton_)
            QWidget::setTabOrder(lockCancelButton_, lockUnlockButton_);
        return;
    }
    QList<QWidget*> focusChain;
    const auto sections = TrayMenuConfig::normalizedEntries(trayConfig_.sections, TrayMenuConfig::knownSectionIds(), false);
    for (const auto& entry : sections) {
        if (!entry.visible) continue;
        if (entry.id == TrayMenuConfig::SectionShortcuts) {
            for (int i = 0; i < shortcutsGrid_->count(); ++i) {
                if (auto* w = shortcutsGrid_->itemAt(i)->widget())
                    if (auto* btn = w->findChild<ElaIconButton*>()) focusChain.append(btn);
            }
        } else if (entry.id == TrayMenuConfig::SectionPlugins) {
            for (int i = 0; i < pluginGrid_->count(); ++i) {
                if (auto* w = pluginGrid_->itemAt(i)->widget())
                    if (auto* btn = w->findChild<ElaIconButton*>()) focusChain.append(btn);
            }
        } else if (entry.id == TrayMenuConfig::SectionSchedule) {
            if (automaticCard_) focusChain.append(automaticCard_);
            for (auto* card : scheduleCards_)
                if (card) focusChain.append(card);
        }
    }
    if (editLayoutButton_) focusChain.append(editLayoutButton_);
    if (restartButton_) focusChain.append(restartButton_);
    if (quitButton_) focusChain.append(quitButton_);

    for (int i = 1; i < focusChain.size(); ++i)
        QWidget::setTabOrder(focusChain[i - 1], focusChain[i]);
}

void TaskbarTrayMenu::enterEditMode()
{
    if (onboardingActive_ || editing_ || locked_) return;
    editing_ = true;
    draftConfig_ = trayConfig_;
    ensureDraftPluginEntries();
    editorError_->hide();
    editorNotice_->hide();
    refreshEditorUI();
    bodyScroll_->hide();
    editorScroll_->show();
    normalFooter_->hide();
    editFooter_->show();
    editorScroll_->verticalScrollBar()->setValue(0);
    update();
}

void TaskbarTrayMenu::exitEditMode(bool discardDraft)
{
    if (!editing_) return;
    editing_ = false;
    if (discardDraft) draftConfig_ = trayConfig_;
    editorError_->hide();
    editorNotice_->hide();
    editorScroll_->hide();
    bodyScroll_->show();
    editFooter_->hide();
    normalFooter_->show();
    rebuildNormalView();
    update();
    scheduleDismissal();
}

void TaskbarTrayMenu::refreshEditorUI()
{
    refreshLayoutOptionStyles();
    refreshEditorLists();
}

void TaskbarTrayMenu::refreshLayoutOptionStyles()
{
    auto applyToggleStyle = [](ElaPushButton* btn, bool active) {
        AppUi::configureActionButton(btn, active);
        btn->setBorderRadius(6);
        btn->setMinimumWidth(0);
        btn->setFixedHeight(32);
        btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    };
    for (auto* btn : columnButtons_)
        applyToggleStyle(btn, btn->property("trayColumns").toInt() == draftConfig_.shortcutColumns);
    for (auto* btn : densityButtons_)
        applyToggleStyle(btn, btn->property("trayDensity").toInt() == static_cast<int>(draftConfig_.density));
}

void TaskbarTrayMenu::ensureDraftPluginEntries()
{
    QStringList runtimeIds;
    for (const auto& value : pluginButtons_)
        runtimeIds.append(pluginButtonKey(value.toObject()));
    draftConfig_.pluginButtons = TrayMenuConfig::normalizedEntries(draftConfig_.pluginButtons, runtimeIds, true);
}

void TaskbarTrayMenu::refreshEditorLists()
{
    draftConfig_.sections = TrayMenuConfig::normalizedEntries(draftConfig_.sections, TrayMenuConfig::knownSectionIds(), false);
    draftConfig_.shortcuts = TrayMenuConfig::normalizedEntries(draftConfig_.shortcuts, TrayMenuConfig::knownShortcutIds(), false);

    bool shortcutsSectionVisible = true;
    bool pluginsSectionVisible = true;
    QList<TrayMenuInternal::ReorderItem> sectionItems;
    for (const auto& entry : draftConfig_.sections) {
        if (entry.id == TrayMenuConfig::SectionShortcuts) shortcutsSectionVisible = entry.visible;
        if (entry.id == TrayMenuConfig::SectionPlugins) pluginsSectionVisible = entry.visible;
        sectionItems.append({entry.id, sectionDisplayName(entry.id), {}, sectionDisplayIcon(entry.id), {}, entry.visible, false});
    }
    sectionEditorList_->setItems(sectionItems);

    shortcutsHiddenHint_->setVisible(!shortcutsSectionVisible);
    QList<TrayMenuInternal::ReorderItem> shortcutItems;
    for (const auto& entry : draftConfig_.shortcuts) {
        const auto* spec = findBuiltinShortcut(entry.id);
        if (!spec) continue;
        shortcutItems.append({entry.id, tr(spec->title), {}, spec->icon, {}, entry.visible, !shortcutsSectionVisible});
    }
    shortcutEditorList_->setItems(shortcutItems);

    QHash<QString, QJsonObject> byKey;
    for (const auto& value : pluginButtons_) {
        const auto obj = value.toObject();
        byKey.insert(pluginButtonKey(obj), obj);
    }

    ensureDraftPluginEntries();
    QList<TrayMenuInternal::ReorderItem> pluginItems;
    for (const auto& entry : draftConfig_.pluginButtons) {
        if (!byKey.contains(entry.id)) continue;
        const auto obj = byKey.value(entry.id);
        const auto name = obj.value("name").toString();
        const auto owner = obj.value("owner").toString();
        const auto icon = Plugins::parseElaIconName(obj.value("icon").toString()).value_or(ElaIconType::PuzzlePiece);
        const QPixmap image = loadPluginPixmap(obj, devicePixelRatioF(), 16);
        pluginItems.append({entry.id, name, owner, icon, image, entry.visible, !pluginsSectionVisible});
    }
    pluginEditorCard_->setVisible(!pluginItems.isEmpty());
    pluginsHiddenHint_->setVisible(!pluginsSectionVisible && !pluginItems.isEmpty());
    pluginEditorList_->setItems(pluginItems);

    if (editorContent_ && editorContent_->layout()) {
        editorContent_->layout()->invalidate();
        editorContent_->layout()->activate();
    }
}

void TaskbarTrayMenu::moveSection(int from, int to)
{
    if (from < 0 || to < 0 || from >= draftConfig_.sections.size() || to >= draftConfig_.sections.size() || from == to)
        return;
    draftConfig_.sections.move(from, to);
    editorNotice_->hide();
    refreshEditorLists();
}

void TaskbarTrayMenu::toggleSectionVisible(int index)
{
    if (index < 0 || index >= draftConfig_.sections.size()) return;
    draftConfig_.sections[index].visible = !draftConfig_.sections[index].visible;
    editorNotice_->hide();
    refreshEditorLists();
}

void TaskbarTrayMenu::moveShortcut(int from, int to)
{
    if (from < 0 || to < 0 || from >= draftConfig_.shortcuts.size() || to >= draftConfig_.shortcuts.size() || from == to)
        return;
    draftConfig_.shortcuts.move(from, to);
    editorNotice_->hide();
    refreshEditorLists();
}

void TaskbarTrayMenu::toggleShortcutVisible(int index)
{
    if (index < 0 || index >= draftConfig_.shortcuts.size()) return;
    draftConfig_.shortcuts[index].visible = !draftConfig_.shortcuts[index].visible;
    editorNotice_->hide();
    refreshEditorLists();
}

void TaskbarTrayMenu::movePluginButton(int fromRuntimeIndex, int toRuntimeIndex)
{
    if (fromRuntimeIndex == toRuntimeIndex) return;
    QSet<QString> runtimeSet;
    for (const auto& value : pluginButtons_)
        runtimeSet.insert(pluginButtonKey(value.toObject()));

    ensureDraftPluginEntries();
    QList<int> mappedIndices;
    for (int i = 0; i < draftConfig_.pluginButtons.size(); ++i) {
        if (runtimeSet.contains(draftConfig_.pluginButtons[i].id))
            mappedIndices.append(i);
    }
    if (fromRuntimeIndex < 0 || toRuntimeIndex < 0 ||
        fromRuntimeIndex >= mappedIndices.size() || toRuntimeIndex >= mappedIndices.size())
        return;

    const int fullFrom = mappedIndices[fromRuntimeIndex];
    const int fullTo = mappedIndices[toRuntimeIndex];
    draftConfig_.pluginButtons.move(fullFrom, fullTo);
    editorNotice_->hide();
    refreshEditorLists();
}

void TaskbarTrayMenu::togglePluginButtonVisible(int runtimeIndex)
{
    QSet<QString> runtimeSet;
    for (const auto& value : pluginButtons_)
        runtimeSet.insert(pluginButtonKey(value.toObject()));

    ensureDraftPluginEntries();
    int seen = 0;
    for (auto& entry : draftConfig_.pluginButtons) {
        if (!runtimeSet.contains(entry.id)) continue;
        if (seen == runtimeIndex) {
            entry.visible = !entry.visible;
            editorNotice_->hide();
            refreshEditorLists();
            return;
        }
        ++seen;
    }
}

void TaskbarTrayMenu::resetDraftToDefault()
{
    draftConfig_ = TrayMenuConfig{};
    ensureDraftPluginEntries();
    editorError_->hide();
    editorNotice_->setText(tr("已恢复默认布局，点击「保存」生效。"));
    editorNotice_->show();
    refreshEditorUI();
}

void TaskbarTrayMenu::handleEscape()
{
    if (editing_) exitEditMode(true);
    else hideMenu();
}

void TaskbarTrayMenu::setPluginButtons(const QJsonArray& buttons)
{
    if (pluginButtons_ == buttons) return;
    pluginButtons_ = buttons;
    rebuildPluginShortcuts();
    rebuildSections();
    rebuildTabOrder();
    if (editing_) refreshEditorLists();
    bodyContent_->layout()->invalidate();
    bodyContent_->layout()->activate();
}

QPoint TaskbarTrayMenu::positionForAnchor(const QRect& trayGeometry, const QSize& size,
                                           const QRect& available, QPoint* offset) const
{
    if (!trayGeometry.isValid() && !LinuxWindowHelper::isCursorPositionReliable()) {
        QScreen* screen = QGuiApplication::screenAt(available.center());
        if (!screen) screen = QGuiApplication::primaryScreen();
        const QPoint position = LinuxWindowHelper::defaultScreenPosition(size, screen, AnchorGap);
        if (offset) {
            const Qt::Edges edges = LinuxWindowHelper::detectKdePanelEdge(screen);
            *offset = QPoint(0, edges.testFlag(Qt::TopEdge) ? -SlideDistance : SlideDistance);
        }
        return position;
    }
    const QPoint anchor = trayGeometry.isValid() ? trayGeometry.center() : QCursor::pos();
    const QRect anchorRect = trayGeometry.isValid() ? trayGeometry : QRect(anchor, QSize(1, 1));
    QPoint position(anchorRect.right() - size.width(), anchorRect.top() - size.height() - AnchorGap);
    if (anchorRect.right() < available.left()) {
        position = QPoint(anchorRect.right() + AnchorGap, anchor.y() - size.height() / 2);
    } else if (anchorRect.left() > available.right()) {
        position = QPoint(anchorRect.left() - size.width() - AnchorGap, anchor.y() - size.height() / 2);
    } else if (position.y() < available.top()) {
        position.setY(anchorRect.bottom() + AnchorGap);
    }
    position = boundedPosition(position, available, size);
    if (offset) {
        if (anchorRect.right() < available.left()) {
            *offset = QPoint(-SlideDistance, 0);
        } else if (anchorRect.left() > available.right()) {
            *offset = QPoint(SlideDistance, 0);
        } else {
            *offset = QPoint(0, anchor.y() < position.y() ? -SlideDistance : SlideDistance);
        }
    }
    return position;
}

QSize TaskbarTrayMenu::lockedPanelSize(const QRect& available) const
{
    int contentHeight = 190;
    if (lockWidget_ && lockWidget_->layout()) {
        lockWidget_->layout()->invalidate();
        lockWidget_->layout()->activate();
        contentHeight = lockWidget_->layout()->hasHeightForWidth()
            ? lockWidget_->layout()->totalHeightForWidth(PanelWidth)
            : lockWidget_->layout()->totalSizeHint().height();
    }
    const int topInset = contentsMargins().top() > 0 ? contentsMargins().top() : 36;
    const int footerHeight = footer_ ? footer_->height() : 52;
    const int totalHeight = qMax(268, topInset + contentHeight + footerHeight);
    const int heightLimit = qMax(1, available.height() - SlideDistance);
    return QSize(PanelWidth, totalHeight).boundedTo(QSize(available.width(), heightLimit));
}

void TaskbarTrayMenu::updateLockedPanelGeometry()
{
    QScreen* screen = nullptr;
    if (lastTrayGeometry_.isValid())
        screen = QGuiApplication::screenAt(lastTrayGeometry_.center());
    else if (LinuxWindowHelper::isCursorPositionReliable())
        screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;
    const QRect available = screen->availableGeometry();
    const QSize targetSize = lockedPanelSize(available);
    setFixedSize(targetSize);
    if (LinuxWindowHelper::isLayerShellWindow(this)) {
        trayScreen_ = screen;
        trayEdges_ = LinuxWindowHelper::detectKdePanelEdge(screen);
        LinuxWindowHelper::updateLayerPlacement(
            this, trayEdges_, QMargins(AnchorGap, AnchorGap, AnchorGap, AnchorGap), trayScreen_);
        return;
    }
    move(positionForAnchor(lastTrayGeometry_, targetSize, available, &animationOffset_));
}

void TaskbarTrayMenu::setUnlockValidator(std::function<QString(const QString&)> validator)
{
    unlockValidator_ = std::move(validator);
}

void TaskbarTrayMenu::resetLockInputs()
{
    if (lockPasswordEdit_) lockPasswordEdit_->clear();
    if (lockError_) {
        lockError_->clear();
        lockError_->hide();
    }
}

void TaskbarTrayMenu::clearLock()
{
    if (!locked_) return;
    const bool wasVisible = isVisible() && !hiding_;
    locked_ = false;
    resetLockInputs();
    if (lockWidget_) lockWidget_->hide();
    if (lockFooter_) lockFooter_->hide();
    if (editorScroll_) editorScroll_->hide();
    if (editFooter_) editFooter_->hide();
    if (bodyScroll_) bodyScroll_->show();
    if (normalFooter_) normalFooter_->show();
    rebuildTabOrder();
    if (wasVisible) {
        QScreen* screen = nullptr;
        if (lastTrayGeometry_.isValid())
            screen = QGuiApplication::screenAt(lastTrayGeometry_.center());
        else if (LinuxWindowHelper::isCursorPositionReliable())
            screen = QGuiApplication::screenAt(QCursor::pos());
        if (!screen) screen = QGuiApplication::primaryScreen();
        if (screen) {
            const QRect available = screen->availableGeometry();
            const QSize targetSize = panelSize(available);
            setFixedSize(targetSize);
            if (!LinuxWindowHelper::isLayerShellWindow(this))
                move(positionForAnchor(lastTrayGeometry_, targetSize, available, &animationOffset_));
        }
        update();
    }
}

void TaskbarTrayMenu::showLockedMenu(const QRect& trayGeometry)
{
    lastTrayGeometry_ = trayGeometry;
    ++presentationRevision_;
    if (isVisible() && !hiding_ && locked_) {
        raise();
        activateWindow();
        if (lockPasswordEdit_) lockPasswordEdit_->setFocus(Qt::ActiveWindowFocusReason);
        return;
    }
    if (editing_) exitEditMode(true);
    locked_ = true;
    resetLockInputs();
    bodyScroll_->hide();
    editorScroll_->hide();
    normalFooter_->hide();
    editFooter_->hide();
    lockWidget_->show();
    lockFooter_->show();
    rebuildTabOrder();

    QScreen* screen = nullptr;
    if (trayGeometry.isValid())
        screen = QGuiApplication::screenAt(trayGeometry.center());
    else if (LinuxWindowHelper::isCursorPositionReliable())
        screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;

    const QRect available = screen->availableGeometry();
    const QSize targetSize = lockedPanelSize(available);
    setFixedSize(targetSize);
    visibilityAnimation_->stop();
    if (layerSlideAnimation_) layerSlideAnimation_->stop();
    hiding_ = false;
    if (LinuxWindowHelper::isLayerShellWindow(this)) {
        trayScreen_ = screen;
        trayEdges_ = LinuxWindowHelper::detectKdePanelEdge(screen);
        const QMargins rest(AnchorGap, AnchorGap, AnchorGap, AnchorGap);
        const QMargins hidden = trayEdges_.testFlag(Qt::TopEdge)
                                    ? QMargins(AnchorGap, 0, AnchorGap, AnchorGap)
                                    : QMargins(AnchorGap, AnchorGap, AnchorGap, 0);
        LinuxWindowHelper::updateLayerPlacement(this, trayEdges_, isVisible() ? rest : hidden, trayScreen_);
        show();
        raise();
        activateWindow();
        layerSlideAnimation_->setDuration(OpenDuration);
        layerSlideAnimation_->setEasingCurve(QEasingCurve::OutCubic);
        layerSlideAnimation_->setStartValue(isVisible() ? AnchorGap : 0);
        layerSlideAnimation_->setEndValue(AnchorGap);
        layerSlideAnimation_->start();
    } else {
        const QPoint position = positionForAnchor(trayGeometry, targetSize, available, &animationOffset_);
        if (!isVisible()) {
            QPoint start = boundedPosition(position + animationOffset_, available, size());
            if (start == position) start = boundedPosition(position - animationOffset_, available, size());
            animationOffset_ = start - position;
            move(start);
            if (!LinuxWindowHelper::isWayland()) setWindowOpacity(0.0);
        }
        show();
        raise();
        activateWindow();
        startTransition(position, 1.0, OpenDuration);
    }
    QTimer::singleShot(0, lockPasswordEdit_, [this] {
        if (locked_ && isVisible() && lockPasswordEdit_) {
            lockPasswordEdit_->setFocus(Qt::ActiveWindowFocusReason);
            lockPasswordEdit_->selectAll();
        }
    });
}

void TaskbarTrayMenu::handleUnlockSubmit()
{
    if (!locked_) return;
    const QString input = lockPasswordEdit_->text();
    const QString error = unlockValidator_ ? unlockValidator_(input) : tr("密码验证器未就绪");
    if (!error.isEmpty()) {
        lockError_->setText(error);
        lockError_->show();
        updateLockedPanelGeometry();
        lockPasswordEdit_->setFocus(Qt::ActiveWindowFocusReason);
        lockPasswordEdit_->selectAll();
        return;
    }
    clearLock();
    emit unlocked();
    ++presentationRevision_;
    visibilityAnimation_->stop();
    if (layerSlideAnimation_) layerSlideAnimation_->stop();
    hiding_ = false;
    if (!LinuxWindowHelper::isWayland()) setWindowOpacity(1.0);
    QScreen* screen = nullptr;
    if (lastTrayGeometry_.isValid())
        screen = QGuiApplication::screenAt(lastTrayGeometry_.center());
    else if (LinuxWindowHelper::isCursorPositionReliable())
        screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (screen) {
        const QRect available = screen->availableGeometry();
        const QSize targetSize = panelSize(available);
        setFixedSize(targetSize);
        if (LinuxWindowHelper::isLayerShellWindow(this)) {
            trayScreen_ = screen;
            trayEdges_ = LinuxWindowHelper::detectKdePanelEdge(screen);
            LinuxWindowHelper::updateLayerPlacement(
                this, trayEdges_, QMargins(AnchorGap, AnchorGap, AnchorGap, AnchorGap), trayScreen_);
        } else {
            move(positionForAnchor(lastTrayGeometry_, targetSize, available, &animationOffset_));
        }
    }
    update();
    raise();
    activateWindow();
}

void TaskbarTrayMenu::showMenu(const QRect& trayGeometry)
{
    lastTrayGeometry_ = trayGeometry;
    ++presentationRevision_;
    if (locked_) {
        showLockedMenu(trayGeometry);
        return;
    }
    if (isVisible() && !hiding_) {
        raise();
        activateWindow();
        return;
    }
    QScreen* screen = nullptr;
    if (trayGeometry.isValid())
        screen = QGuiApplication::screenAt(trayGeometry.center());
    else if (LinuxWindowHelper::isCursorPositionReliable())
        screen = QGuiApplication::screenAt(QCursor::pos());
    if (!screen) screen = QGuiApplication::primaryScreen();
    if (!screen) return;

    const QRect available = screen->availableGeometry();
    setFixedSize(panelSize(available));
    visibilityAnimation_->stop();
    if (layerSlideAnimation_) layerSlideAnimation_->stop();
    hiding_ = false;
    if (LinuxWindowHelper::isLayerShellWindow(this)) {
        trayScreen_ = screen;
        trayEdges_ = LinuxWindowHelper::detectKdePanelEdge(screen);
        const QMargins rest(AnchorGap, AnchorGap, AnchorGap, AnchorGap);
        const QMargins hidden = trayEdges_.testFlag(Qt::TopEdge)
                                    ? QMargins(AnchorGap, 0, AnchorGap, AnchorGap)
                                    : QMargins(AnchorGap, AnchorGap, AnchorGap, 0);
        LinuxWindowHelper::updateLayerPlacement(this, trayEdges_, hidden, trayScreen_);
        show();
        raise();
        activateWindow();
        layerSlideAnimation_->setDuration(OpenDuration);
        layerSlideAnimation_->setEasingCurve(QEasingCurve::OutCubic);
        layerSlideAnimation_->setStartValue(0);
        layerSlideAnimation_->setEndValue(AnchorGap);
        layerSlideAnimation_->start();
        return;
    }
    const QPoint position = positionForAnchor(trayGeometry, size(), available, &animationOffset_);
    if (!isVisible()) {
        QPoint start = boundedPosition(position + animationOffset_, available, size());
        // A boundary must not collapse the slide into a zero-distance animation.
        if (start == position) start = boundedPosition(position - animationOffset_, available, size());
        animationOffset_ = start - position;
        move(start);
        if (!LinuxWindowHelper::isWayland()) setWindowOpacity(0.0);
    }
    show();
    raise();
    activateWindow();
    startTransition(position, 1.0, OpenDuration);
}

QSize TaskbarTrayMenu::panelSize(const QRect& available) const
{
    const int heightLimit = qMax(1, available.height() - SlideDistance);
    // Only the available screen bounds may shrink the panel. All dynamic content scrolls inside it.
    return sizeHint().boundedTo(QSize(available.width(), heightLimit));
}

QSize TaskbarTrayMenu::sizeHint() const
{
    return {PanelWidth, PanelHeight};
}

void TaskbarTrayMenu::updateAutomaticCard()
{
    QString detail = tr("按当天日期匹配课表");
    if (!courseViewsEnabled_ || selectedScheduleId_.isEmpty()) {
        if (!scheduleStatus_.isEmpty()) detail = scheduleStatus_;
    }
    static_cast<ScheduleCard*>(automaticCard_)->setContent(tr("自动匹配"), detail, selectedScheduleId_.isEmpty());
}

void TaskbarTrayMenu::requestWeekSchedule(const QString& id)
{
    if (id == selectedScheduleId_) return;
    scheduleError_->hide();
    emit weekScheduleRequested(id);
}

void TaskbarTrayMenu::setScheduleChoices(const QList<ScheduleChoice>& choices, const QString& selectedId)
{
    bool sameIds = choices.size() == scheduleCards_.size();
    if (sameIds) {
        for (int i = 0; i < choices.size(); ++i)
            if (choices[i].id != scheduleCards_[i]->property("scheduleId").toString()) { sameIds = false; break; }
    }
    QString focusId;
    const bool hadListFocus = focusWidget() && scheduleScroll_->isAncestorOf(focusWidget());
    if (hadListFocus) focusId = focusWidget()->property("scheduleId").toString();
    const int scrollPosition = scheduleScroll_->verticalScrollBar()->value();
    if (!sameIds) {
        qDeleteAll(scheduleCards_);
        scheduleCards_.clear();
        for (int i = 0; i < choices.size(); ++i) {
            const auto& choice = choices[i];
            auto* card = new ScheduleCard(scheduleScroll_->widget());
            card->setObjectName(QStringLiteral("weekScheduleCard"));
            card->setProperty("scheduleId", choice.id);
            connect(card, &QAbstractButton::clicked, this, [this, id = choice.id] { requestWeekSchedule(id); });
            const int cell = i + 1; // The automatic card occupies the first cell.
            scheduleLayout_->addWidget(card, cell / 2, cell % 2);
            scheduleCards_.append(card);
        }
    }
    if (selectedScheduleId_ != selectedId) scheduleError_->hide();
    selectedScheduleId_ = selectedId;
    for (int i = 0; i < choices.size(); ++i) {
        static_cast<ScheduleCard*>(scheduleCards_[i])->setContent(choices[i].name, choices[i].detail,
                                                              choices[i].id == selectedId);
    }
    rebuildTabOrder();
    const int rows = (static_cast<int>(choices.size()) + 2) / 2;
    const int visibleRows = qMin(VisibleScheduleRows, rows);
    scheduleScroll_->setFixedHeight(visibleRows * ScheduleCardHeight + (visibleRows - 1) * ScheduleCardGap);
    scheduleEmpty_->setVisible(choices.isEmpty());
    scheduleMore_->setVisible(rows > VisibleScheduleRows);
    updateAutomaticCard();
    bodyContent_->layout()->invalidate();
    bodyContent_->layout()->activate();
    if (!sameIds) {
        scheduleScroll_->verticalScrollBar()->setValue(scrollPosition);
        if (hadListFocus) {
            QAbstractButton* target = automaticCard_;
            for (auto* card : scheduleCards_) if (card->property("scheduleId").toString() == focusId) target = card;
            target->setFocus(Qt::OtherFocusReason);
        }
    }
}

void TaskbarTrayMenu::setScheduleStatus(const QString& status, bool courseViewsEnabled)
{
    scheduleStatus_ = status;
    courseViewsEnabled_ = courseViewsEnabled;
    updateAutomaticCard();
}

void TaskbarTrayMenu::showScheduleError(const QString& message)
{
    scheduleError_->setText(message);
    scheduleError_->show();
    bodyContent_->layout()->invalidate();
    bodyContent_->layout()->activate();
    bodyScroll_->ensureWidgetVisible(scheduleError_);
}

void TaskbarTrayMenu::hideMenu()
{
    if (!isVisible() || hiding_) return;
    ++presentationRevision_;
    hiding_ = true;
    auto* currentScreen = screen() ? screen() : QApplication::primaryScreen();
    if (!currentScreen) {
        visibilityAnimation_->stop();
        hiding_ = false;
        hide();
        return;
    }
    if (LinuxWindowHelper::isLayerShellWindow(this) && layerSlideAnimation_) {
        visibilityAnimation_->stop();
        layerSlideAnimation_->stop();
        layerSlideAnimation_->setDuration(CloseDuration);
        layerSlideAnimation_->setEasingCurve(QEasingCurve::InCubic);
        layerSlideAnimation_->setStartValue(AnchorGap);
        layerSlideAnimation_->setEndValue(0);
        layerSlideAnimation_->start();
        return;
    }
    const QRect available = currentScreen->availableGeometry();
    const QPoint position = boundedPosition(pos() + animationOffset_, available, size());
    startTransition(position, 0.0, CloseDuration);
}

void TaskbarTrayMenu::setUpdateOnQuit(bool ready)
{
    const QString action = ready ? tr("退出并安装更新") : tr("退出应用");
    quitButton_->setToolTip(action);
    quitButton_->setAccessibleName(action);
}

void TaskbarTrayMenu::startTransition(const QPoint& position, qreal opacity, int duration)
{
    visibilityAnimation_->stop();
    const auto easing = hiding_ ? QEasingCurve::InCubic : QEasingCurve::OutCubic;
    positionAnimation_->setDuration(duration);
    positionAnimation_->setStartValue(pos());
    positionAnimation_->setEndValue(position);
    positionAnimation_->setEasingCurve(easing);
    if (!LinuxWindowHelper::isWayland()) {
        opacityAnimation_->setDuration(duration);
        opacityAnimation_->setStartValue(windowOpacity());
        opacityAnimation_->setEndValue(opacity);
        opacityAnimation_->setEasingCurve(easing);
        if (visibilityAnimation_->indexOfAnimation(opacityAnimation_) < 0)
            visibilityAnimation_->addAnimation(opacityAnimation_);
    } else if (visibilityAnimation_->indexOfAnimation(opacityAnimation_) >= 0) {
        visibilityAnimation_->removeAnimation(opacityAnimation_);
    }
    visibilityAnimation_->start();
}

void TaskbarTrayMenu::setOnboardingActive(bool active)
{
    onboardingActive_ = active;
    if (editLayoutButton_) editLayoutButton_->setEnabled(!active);
    if (active) {
        if (editing_) exitEditMode(true);
        if (auto* button = findChild<ElaIconButton*>(QStringLiteral("courseEditorButton")))
            bodyScroll_->ensureWidgetVisible(button);
    } else {
        scheduleDismissal();
    }
}

bool TaskbarTrayMenu::wasRecentlyDismissedByDeactivate(int windowMs) const
{
    return lastDeactivateHideMs_ > 0 &&
           (QDateTime::currentMSecsSinceEpoch() - lastDeactivateHideMs_) < windowMs;
}

void TaskbarTrayMenu::scheduleDismissal()
{
    if (!isVisible() || editing_) return;
    const quint64 revision = presentationRevision_;
    QTimer::singleShot(0, this, [this, revision] {
        if (!onboardingActive_ && !editing_ && revision == presentationRevision_ && isVisible() && !isActiveWindow()) {
            lastDeactivateHideMs_ = QDateTime::currentMSecsSinceEpoch();
            hideMenu();
        }
    });
}

bool TaskbarTrayMenu::event(QEvent* event)
{
    const bool result = ElaWidget::event(event);
    if (event->type() == QEvent::WindowDeactivate) {
        scheduleDismissal();
    } else if (event->type() == QEvent::DevicePixelRatioChange) {
        if (applicationIcon_)
            applicationIcon_->setPixmap(windowIcon().pixmap(applicationIcon_->size(), devicePixelRatioF()));
        if (lockApplicationIcon_)
            lockApplicationIcon_->setPixmap(windowIcon().pixmap(lockApplicationIcon_->size(), devicePixelRatioF()));
    }
    return result;
}

void TaskbarTrayMenu::closeEvent(QCloseEvent* event)
{
    event->ignore();
    hideMenu();
}

void TaskbarTrayMenu::hideEvent(QHideEvent* event)
{
    if (visibilityAnimation_) visibilityAnimation_->stop();
    if (layerSlideAnimation_) layerSlideAnimation_->stop();
    hiding_ = false;
    ++presentationRevision_;
    if (editing_) exitEditMode(true);
    if (locked_) resetLockInputs();
    if (!LinuxWindowHelper::isWayland()) setWindowOpacity(1.0);
    ElaWidget::hideEvent(event);
}

void TaskbarTrayMenu::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event);
    const auto theme = eTheme->getThemeMode();
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    QPainterPath outline;
    outline.addRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), CornerRadius, CornerRadius);
    painter.fillPath(outline, ElaThemeColor(theme, WindowBase));
    painter.setClipPath(outline);
    if (footer_) {
        painter.fillRect(footer_->geometry(), ElaThemeColor(theme, BasicBaseAlpha));
        painter.setPen(ElaThemeColor(theme, BasicBorder));
        painter.drawLine(footer_->geometry().topLeft(), footer_->geometry().topRight());
    }
    painter.setClipping(false);
    painter.setPen(ElaThemeColor(theme, PopupBorder));
    painter.drawPath(outline);
}

void TaskbarTrayMenu::resizeEvent(QResizeEvent* event)
{
    ElaWidget::resizeEvent(event);
    LinuxWindowHelper::applyRoundedMaskIfUncomposited(this, CornerRadius);
    // Clip the titlebar's close-button hover and Windows 10 border at the top corners.
    // Keep the top-level window unmasked so its translucent edges stay antialiased.
    if (auto* appBar = findChild<ElaAppBar*>()) {
        QPainterPath outline;
        outline.addRoundedRect(QRectF(rect()), CornerRadius, CornerRadius);
        const QRegion roundedRegion(outline.toFillPolygon().toPolygon());
        appBar->setMask(roundedRegion.translated(-appBar->pos()).intersected(appBar->rect()));
    }
}
