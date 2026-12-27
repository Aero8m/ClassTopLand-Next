#include "UiWidgets.h"
#include "../Core/ThemeManager/ThemeManager.h"
#include <ElaApplication.h>
#include <ElaLineEdit.h>
#include <ElaComboBox.h>
#include <ElaMessageBar.h>
#include <ElaPushButton.h>
#include <ElaRollerPicker.h>
#include <ElaScrollPage.h>
#include <ElaScrollArea.h>
#include <ElaScrollPageArea.h>
#include <ElaTableView.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaWidgetToolsDef.h>
#include <ElaWindow.h>
#include <QFrame>
#include <QHeaderView>
#include <QApplication>
#include <QAbstractScrollArea>
#include <QAbstractItemView>
#include <QMouseEvent>
#include <QPainter>
#include <QPointer>
#include <QScrollBar>
#include <QScrollPrepareEvent>
#include <QScroller>
#include <QScrollerProperties>
#include <QHBoxLayout>
#include <QStandardItemModel>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QVBoxLayout>
#include <memory>
#include <utility>

namespace AppUi {
LazyPages::LazyPages(ElaWindow* window) : QObject(window), window_(window)
{
    connect(window_, &ElaWindow::navigationNodeClicked, this,
            [this](ElaNavigationType::NavigationNodeType, const QString& key) {
        for (auto& page : pages_) {
            if (page.host->property("ElaPageKey").toString() != key) continue;
            // The incoming page must have its children before Ela captures it for the transition.
            ensure(page);
            break;
        }
    });
}

void LazyPages::add(const QString& id, const QString& title, ElaIconType::IconName icon,
                    std::function<QWidget*(QWidget*)> create, const QString& expanderKey)
{
    auto* host = new QWidget(window_);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    pages_.insert(id, {host, std::move(create)});
    host->installEventFilter(this);
    if (expanderKey.isEmpty())
        window_->addPageNode(title, host, icon);
    else
        window_->addPageNode(title, host, expanderKey, icon);
}

QWidget* LazyPages::ensure(Page& page)
{
    if (page.create) {
        auto create = std::exchange(page.create, {});
        page.content = create(page.host);
        page.host->layout()->addWidget(page.content);
        page.content->ensurePolished();
        if (page.host->isVisible()) {
            page.content->show();
            settleLayout(page.host);
        }
    }
    return page.content;
}

QWidget* LazyPages::showPage(const QString& id)
{
    auto it = pages_.find(id);
    if (it == pages_.end()) return nullptr;
    auto* content = ensure(*it);
    const auto key = it->host->property("ElaPageKey").toString();
    if (!window_->isVisible()) {
        // Skip Popup transition while hidden so page 0 is not flashed or built unnecessarily.
        const auto previous = window_->getStackSwitchMode();
        window_->setStackSwitchMode(ElaWindowType::None);
        window_->navigation(key);
        window_->setStackSwitchMode(previous);
    } else {
        window_->navigation(key);
    }
    return content;
}

QString LazyPages::currentPage() const
{
    const auto key = window_->getCurrentNavigationPageKey();
    for (auto it = pages_.cbegin(); it != pages_.cend(); ++it)
        if (it->host->property("ElaPageKey").toString() == key) return it.key();
    return {};
}

bool LazyPages::eventFilter(QObject* object, QEvent* event)
{
    if (event->type() == QEvent::Show) {
        for (auto& page : pages_) {
            if (page.host != object) continue;
            const bool created = static_cast<bool>(page.create);
            ensure(page);
            if (!created && !page.host->property("ElaPageTransitionRestore").toBool())
                settleLayout(page.host);
            break;
        }
    }
    return false;
}

namespace {
constexpr auto touchDirections = "appUiTouchScrollDirections";
constexpr auto touchExcluded = "appUiTouchScrollExcluded";

bool hasScrollRange(QAbstractScrollArea* area)
{
    const auto axes = Qt::Orientations(area->property(touchDirections).toInt());
    return (axes.testFlag(Qt::Horizontal) && area->horizontalScrollBar()->maximum() > area->horizontalScrollBar()->minimum())
        || (axes.testFlag(Qt::Vertical) && area->verticalScrollBar()->maximum() > area->verticalScrollBar()->minimum());
}

// Scope the application filter to registered scroll areas. Buffer synthesized
// mouse presses until a tap completes: some Ela controls toggle even on a
// release outside their bounds, so a fake release cannot safely cancel them.
class TouchScrollFilter final : public QObject {
public:
    explicit TouchScrollFilter() : QObject(qApp)
    {
        setObjectName(QStringLiteral("appUiTouchScrollFilter"));
        qApp->installEventFilter(this);
    }

    void add(QAbstractScrollArea* area)
    {
        areas_.removeIf([](const auto& entry) { return entry.isNull(); });
        areas_.append(area);
        connect(QScroller::scroller(area->viewport()), &QScroller::stateChanged, this,
                [this](QScroller::State state) {
            if (state == QScroller::Dragging || state == QScroller::Scrolling) canceled_ = true;
        });
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        auto* widget = qobject_cast<QWidget*>(watched);
        if (!widget) return false;
        if (event->type() == QEvent::ScrollPrepare && !preparing_) {
            auto* area = qobject_cast<QAbstractScrollArea*>(widget->parentWidget());
            if (!area || area->viewport() != widget || !area->property(touchDirections).isValid()) return false;
            auto* prepare = static_cast<QScrollPrepareEvent*>(event);
            // Reject an outer scroller before it becomes Pressed. Qt gives an
            // already active scroller priority, even if it is an ancestor.
            for (QWidget* child = widget->childAt(prepare->startPos().toPoint()); child && child != widget; child = child->parentWidget()) {
                if (child->property(touchExcluded).toBool()) {
                    event->ignore();
                    return true;
                }
                auto* inner = qobject_cast<QAbstractScrollArea*>(child);
                if (inner && inner->property(touchDirections).isValid() && hasScrollRange(inner)) {
                    event->ignore();
                    return true;
                }
            }
            if (!hasScrollRange(area)) {
                event->ignore();
                return true;
            }
            // Preserve native item-view preparation, including selection reset
            // on scrolling, then restrict the returned range to enabled axes.
            preparing_ = true;
            QCoreApplication::sendEvent(widget, event);
            preparing_ = false;
            if (event->isAccepted()) {
                auto range = prepare->contentPosRange();
                const auto axes = Qt::Orientations(area->property(touchDirections).toInt());
                if (!axes.testFlag(Qt::Horizontal)) { range.setX(prepare->contentPos().x()); range.setWidth(0); }
                if (!axes.testFlag(Qt::Vertical)) { range.setY(prepare->contentPos().y()); range.setHeight(0); }
                prepare->setContentPosRange(range);
            }
            return true;
        }
        if (event->type() == QEvent::Hide || event->type() == QEvent::Close || event->type() == QEvent::TouchCancel) {
            for (const auto& area : areas_) {
                if (area && (widget == area || widget == area->window() || widget->isAncestorOf(area)
                             || (event->type() == QEvent::TouchCancel && widget->window() == area->window()))) {
                    QScroller::scroller(area->viewport())->stop();
                    if (pressArea_ == area) clearPress(true);
                }
            }
        }
        if (event->type() == QEvent::TouchEnd && press_) {
            const auto sequence = sequence_;
            // A recognized gesture may consume the synthesized release.
            QTimer::singleShot(0, this, [this, sequence] { if (sequence == sequence_) clearPress(true); });
        }
        if (event->type() != QEvent::MouseButtonPress && event->type() != QEvent::MouseButtonDblClick
            && event->type() != QEvent::MouseMove && event->type() != QEvent::MouseButtonRelease) return false;
        auto* mouse = static_cast<QMouseEvent*>(event);
        // Replayed taps carry an application source, which also survives
        // QWidget mouse-event propagation. Do not buffer them a second time.
        if (mouse->source() == Qt::MouseEventNotSynthesized || mouse->source() == Qt::MouseEventSynthesizedByApplication) return false;
        if ((event->type() == QEvent::MouseButtonPress || event->type() == QEvent::MouseButtonDblClick)
            && mouse->button() == Qt::LeftButton) {
            QAbstractScrollArea* area = nullptr;
            for (auto* parent = widget; parent; parent = parent->parentWidget()) {
                if (parent->property(touchExcluded).toBool()) {
                    clearPress();
                    suppressRelease_ = false;
                    return false;
                }
                auto* candidate = qobject_cast<QAbstractScrollArea*>(parent);
                if (candidate && candidate->property(touchDirections).isValid()) { area = candidate; break; }
            }
            clearPress();
            suppressRelease_ = false;
            if (!area) return false;
            press_.reset(mouse->clone());
            target_ = widget;
            pressArea_ = area;
            return true;
        }
        if (!press_) {
            if (suppressRelease_ && event->type() == QEvent::MouseMove) return true;
            if (suppressRelease_ && event->type() == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
                suppressRelease_ = false;
                return true;
            }
            return false;
        }
        if (event->type() == QEvent::MouseMove) {
            if ((mouse->globalPosition() - press_->globalPosition()).manhattanLength() >= QApplication::startDragDistance()) canceled_ = true;
            return true;
        }
        if (event->type() == QEvent::MouseButtonRelease && mouse->button() == Qt::LeftButton) {
            auto target = target_;
            auto press = std::move(press_);
            const bool tap = !canceled_ && target && target->isVisible() && target->isEnabled();
            clearPress();
            if (tap) {
                // Finish Qt's original touch delivery before invoking controls.
                // Their click handlers can enter a modal event loop; replaying
                // inline would leave the old touch active inside that dialog.
                QTimer::singleShot(0, target, [target, press = std::move(press),
                                              released = std::unique_ptr<QMouseEvent>(mouse->clone())] {
                    if (!target || !target->isVisible() || !target->isEnabled()) return;
                    QMouseEvent replayPress(press->type(), press->position(), press->scenePosition(), press->globalPosition(),
                                            press->button(), press->buttons(), press->modifiers(),
                                            Qt::MouseEventSynthesizedByApplication, press->pointingDevice());
                    replayPress.setTimestamp(press->timestamp());
                    QCoreApplication::sendEvent(target, &replayPress);
                    if (target) {
                        QMouseEvent release(QEvent::MouseButtonRelease, target->mapFromGlobal(released->globalPosition()),
                                            target->window()->mapFromGlobal(released->globalPosition()),
                                            released->globalPosition(), Qt::LeftButton, released->buttons(), released->modifiers(),
                                            Qt::MouseEventSynthesizedByApplication, released->pointingDevice());
                        release.setTimestamp(released->timestamp());
                        QCoreApplication::sendEvent(target, &release);
                    }
                });
            }
            return true;
        }
        return false;
    }

private:
    void clearPress(bool suppressRelease = false)
    {
        if (suppressRelease && press_) suppressRelease_ = true;
        press_.reset(); target_.clear(); pressArea_.clear(); canceled_ = false; ++sequence_;
    }
    QList<QPointer<QAbstractScrollArea>> areas_;
    QPointer<QWidget> target_;
    QPointer<QAbstractScrollArea> pressArea_;
    std::unique_ptr<QMouseEvent> press_;
    bool preparing_ = false, canceled_ = false, suppressRelease_ = false;
    quint64 sequence_ = 0;
};

void sizeActionButtonImpl(ElaPushButton* control)
{
    // Include the shadow and comfortable padding on both sides of the text.
    control->setMinimumWidth(qMax(112, control->fontMetrics().horizontalAdvance(control->text()) + 40));
    control->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    control->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
}

void sizeCompactButtonImpl(ElaPushButton* control)
{
    const int textWidth = control->fontMetrics().horizontalAdvance(control->text());
    control->setMinimumWidth(control->text().size() <= 1 ? 36 : qMax(56, textWidth + 28));
    control->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    control->setSizePolicy(QSizePolicy::Minimum, QSizePolicy::Fixed);
}

class SemanticText final : public ElaText {
public:
    SemanticText(const QString& value, int pixelSize, ElaThemeType::ThemeColor role, QWidget* parent)
        : ElaText(value, pixelSize, parent), role_(role)
    {
        setTextFormat(Qt::PlainText);
        setWordWrap(true);
        applyColor();
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { applyColor(); });
        connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, [this] { applyColor(); });
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (getElaIcon() != ElaIconType::None) {
            ElaText::paintEvent(event);
            return;
        }
        if (wordWrap() && getIsWrapAnywhere()) {
            QPainter painter(this);
            painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
            painter.setPen(eTheme->getThemeColor(eTheme->getThemeMode(), role_));
            painter.drawText(rect(), alignment() | Qt::TextWordWrap | Qt::TextWrapAnywhere, text());
            return;
        }
        QLabel::paintEvent(event);
    }

private:
    void applyColor()
    {
        const QColor color = eTheme->getThemeColor(eTheme->getThemeMode(), role_);
        setStyleSheet(QStringLiteral("QLabel { background-color: transparent; color: %1; }")
                          .arg(color.name(QColor::HexArgb)));
        update();
    }

    ElaThemeType::ThemeColor role_;
};

class ThemedDivider final : public QWidget {
public:
    ThemedDivider(Qt::Orientation orientation, QWidget* parent) : QWidget(parent)
    {
        if (orientation == Qt::Horizontal) {
            setFixedHeight(1);
            setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        } else {
            setFixedWidth(1);
            setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        }
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter painter(this);
        painter.fillRect(rect(), ElaThemeColor(eTheme->getThemeMode(), BasicBaseLine));
    }
};

// Ela's table style draws complete text without elision. Keep that style's row
// selection and theme colors while containing long values inside each cell.
class ElidedTableItemDelegate final : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;
    void paint(QPainter* painter, const QStyleOptionViewItem& option,
               const QModelIndex& index) const override
    {
        QStyleOptionViewItem display(option);
        initStyleOption(&display, index);
        display.displayAlignment = Qt::AlignLeft | Qt::AlignVCenter;
        display.features.setFlag(QStyleOptionViewItem::WrapText, false);
        display.text = display.fontMetrics.elidedText(display.text, Qt::ElideRight,
                                                      qMax(0, display.rect.width() - 24));
        painter->save();
        painter->setClipRect(display.rect, Qt::IntersectClip);
        display.widget->style()->drawControl(QStyle::CE_ItemViewItem, &display, painter, display.widget);
        painter->restore();
    }
};
}

void sizeActionButton(ElaPushButton* control) { sizeActionButtonImpl(control); }
void sizeCompactButton(ElaPushButton* control) { sizeCompactButtonImpl(control); }

void configureMainWindow(ElaWindow* window, const QString& title)
{
    Q_ASSERT(window);
    window->setWindowTitle(title);
    window->setIsDefaultClosed(false);
    window->setUserInfoCardVisible(false);
    window->setNavigationBarDisplayMode(ElaNavigationType::Maximal);
    window->setIsAllowPageOpenInNewWindow(false);
    window->setWindowButtonFlag(ElaAppBarType::StayTopButtonHint, false);
    window->setWindowButtonFlag(ElaAppBarType::RouteBackButtonHint, false);
    window->setWindowButtonFlag(ElaAppBarType::RouteForwardButtonHint, false);
    window->setWindowButtonFlag(ElaAppBarType::ThemeChangeButtonHint, false);
    window->resize(defaultWindowSize);
    window->setMinimumSize(defaultWindowSize);
}

void syncWindowBackdropOnShow(QWidget* window)
{
#ifdef Q_OS_WIN
    if (!window) return;
    const auto mode = eApp->getWindowDisplayMode();
    if (mode != ElaApplicationType::Normal && mode != ElaApplicationType::ElaMica) {
        // Qt can reset the native theme on reopening. Reapply both the backdrop
        // and its theme through Ela's public API without changing the app theme.
        eApp->syncWindowDisplayMode(window, false);
        eApp->syncWindowDisplayMode(window, true);
    }
#else
    Q_UNUSED(window);
#endif
}

void settleLayout(QWidget* root)
{
    if (!root) return;
    thread_local bool settling = false;
    if (settling) return;
    struct Guard {
        Guard() { settling = true; }
        ~Guard() { settling = false; }
    } guard;
    root->ensurePolished();
    // Flush multi-pass heightForWidth/scroll-area LayoutRequest events before
    // the first paint or Ela's synchronous Popup transition snapshot.
    for (int pass = 0; pass < 4; ++pass) {
        const auto rawChildren = root->findChildren<QWidget*>();
        QList<QPointer<QWidget>> children;
        children.reserve(rawChildren.size());
        QList<QRect> before;
        before.reserve(rawChildren.size() + 1);
        before.append(root->geometry());
        for (auto* child : rawChildren) {
            children.append(child);
            before.append(child->geometry());
        }
        for (auto it = children.crbegin(); it != children.crend(); ++it) {
            if (*it && (*it)->isVisible())
                QCoreApplication::sendPostedEvents(*it, QEvent::LayoutRequest);
        }
        QCoreApplication::sendPostedEvents(root, QEvent::LayoutRequest);
        if (auto* layout = root->layout()) layout->activate();
        for (const auto& child : children) {
            if (child && child->isVisible() && child->layout())
                child->layout()->activate();
        }
        bool changed = root->geometry() != before.first();
        for (int i = 0; !changed && i < children.size(); ++i) {
            if (children[i] && children[i]->geometry() != before[i + 1])
                changed = true;
        }
        if (!changed) break;
    }
}

ElaScrollArea* transparentScrollArea(QWidget* parent, Qt::Orientations touchDirections)
{
    auto* area = new ElaScrollArea(parent);
    area->setFrameShape(QFrame::NoFrame);
    area->setStyleSheet(QStringLiteral("QScrollArea, QScrollArea > QWidget { background: transparent; border: 0px; }"));
    area->setWidgetResizable(true);
    area->setHorizontalScrollBarPolicy(touchDirections.testFlag(Qt::Horizontal)
                                           ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    area->setVerticalScrollBarPolicy(touchDirections.testFlag(Qt::Vertical)
                                         ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    area->setIsAnimation(Qt::Vertical, false);
    area->setMinimumSize(0, 0);
    area->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    area->setAutoFillBackground(false);
    area->viewport()->setAutoFillBackground(false);
    if (touchDirections) enableTouchScrolling(area, touchDirections);
    return area;
}

QWidget* divider(Qt::Orientation orientation, QWidget* parent)
{
    return new ThemedDivider(orientation, parent);
}

void enableTouchScrolling(QAbstractScrollArea* area, Qt::Orientations directions)
{
    Q_ASSERT(area);
    const bool registered = area->property(touchDirections).isValid();
    area->setProperty(touchDirections, int(directions));
    if (registered) return;
    auto* filter = static_cast<TouchScrollFilter*>(qApp->findChild<QObject*>(QStringLiteral("appUiTouchScrollFilter"), Qt::FindDirectChildrenOnly));
    if (!filter) filter = new TouchScrollFilter;
    QScroller::grabGesture(area->viewport(), QScroller::TouchGesture);
    auto* scroller = QScroller::scroller(area->viewport());
    auto properties = scroller->scrollerProperties();
    properties.setScrollMetric(QScrollerProperties::HorizontalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    properties.setScrollMetric(QScrollerProperties::VerticalOvershootPolicy, QScrollerProperties::OvershootAlwaysOff);
    scroller->setScrollerProperties(properties);
    if (auto* view = qobject_cast<QAbstractItemView*>(area)) {
        view->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        view->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    }
    filter->add(area);
}

void excludeFromTouchScrolling(QWidget* widget)
{
    Q_ASSERT(widget);
    widget->setProperty(touchExcluded, true);
}

ElaText* text(const QString& value, QWidget* parent, int size)
{
    auto* label = new ElaText(value, size, parent);
    label->setTextFormat(Qt::PlainText);
    label->setWordWrap(true);
    return label;
}

ElaText* caption(const QString& value, QWidget* parent)
{
    return new SemanticText(value, Metrics::CaptionTextSize, ElaThemeType::BasicDetailsText, parent);
}

ElaText* errorText(const QString& value, QWidget* parent)
{
    return new SemanticText(value, Metrics::CaptionTextSize, ElaThemeType::StatusDanger, parent);
}

ElaText* warningText(const QString& value, QWidget* parent)
{
    return new SemanticText(value, Metrics::CaptionTextSize, ElaThemeType::StatusWarning, parent);
}

QColor primaryTextColor(ElaThemeType::ThemeMode mode)
{
    const QColor background = ElaThemeColor(mode, PrimaryNormal);
    if (!background.isValid()) return ElaThemeColor(mode, BasicTextInvert);
    const double luma = 0.2126 * background.redF() + 0.7152 * background.greenF() + 0.0722 * background.blueF();
    return luma > 0.56 ? QColor(Qt::black) : QColor(Qt::white);
}

QVBoxLayout* page(ElaScrollPage* view, const QString& title, int titleSize)
{
    view->setWindowTitle(title);
    view->setTitleVisible(false);
    view->setContentsMargins(0, 0, 0, 0);
    auto* content = new QWidget(view);
    content->setWindowTitle(title);
    auto* layout = pageContent(content, title, titleSize);
    view->addCentralWidget(content, true, false);
    // Locate the newly created wrapper, rather than any nested scroll areas.
    for (auto* parent = content->parentWidget(); parent && parent != view; parent = parent->parentWidget()) {
        if (auto* scroll = qobject_cast<QAbstractScrollArea*>(parent)) { enableTouchScrolling(scroll); break; }
    }
    return layout;
}

QVBoxLayout* card(QVBoxLayout* layout, const QString& title, int titleSize)
{
    auto* area = new ElaScrollPageArea;
    configureCard(area);
    auto* body = new QVBoxLayout(area);
    configureCardLayout(body);
    if (!title.isEmpty()) body->addWidget(text(title, area, titleSize));
    layout->addWidget(area);
    return body;
}

QVBoxLayout* section(QVBoxLayout* layout, const QString& title)
{
    auto* group = new SettingsSection;
    group->setTitle(title);
    layout->addWidget(group);
    return group->bodyLayout();
}

void primary(ElaPushButton* control)
{
    control->setProperty("appUiPrimary", true);
    if (!control->property("themeColorBound").toBool()) {
        control->setProperty("themeColorBound", true);
        QObject::connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged,
                         control, [control] { if (control->property("appUiPrimary").toBool()) primary(control); });
    }
    control->setLightDefaultColor(ElaThemeColor(ElaThemeType::Light, PrimaryNormal));
    control->setLightHoverColor(ElaThemeColor(ElaThemeType::Light, PrimaryHover));
    control->setLightPressColor(ElaThemeColor(ElaThemeType::Light, PrimaryPress));
    control->setLightTextColor(primaryTextColor(ElaThemeType::Light));
    control->setDarkDefaultColor(ElaThemeColor(ElaThemeType::Dark, PrimaryNormal));
    control->setDarkHoverColor(ElaThemeColor(ElaThemeType::Dark, PrimaryHover));
    control->setDarkPressColor(ElaThemeColor(ElaThemeType::Dark, PrimaryPress));
    control->setDarkTextColor(primaryTextColor(ElaThemeType::Dark));
    control->update();
}

ElaPushButton* button(const QString& title, QWidget* parent, bool accent)
{
    auto* control = new ElaPushButton(title, parent);
    configureActionButton(control, accent);
    return control;
}

ElaPushButton* compactButton(const QString& title, QWidget* parent, bool accent)
{
    auto* control = new ElaPushButton(title, parent);
    configureActionButton(control, accent);
    sizeCompactButton(control);
    return control;
}

ElaTableView* table(QVBoxLayout* layout, const QStringList& headers, QStandardItemModel*& model)
{
    auto* view = new ElaTableView;
    model = new QStandardItemModel(view);
    model->setHorizontalHeaderLabels(headers);
    view->setModel(model);
    view->setItemDelegate(new ElidedTableItemDelegate(view));
    view->setEditTriggers(QAbstractItemView::NoEditTriggers);
    view->setSelectionBehavior(QAbstractItemView::SelectRows);
    view->setSelectionMode(QAbstractItemView::SingleSelection);
    view->verticalHeader()->hide();
    view->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    view->horizontalHeader()->setMinimumSectionSize(64);
    view->setShowGrid(false);
    view->setMinimumHeight(260);
    view->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    enableTouchScrolling(view, Qt::Horizontal | Qt::Vertical);
    layout->addWidget(view);
    return view;
}

void appendRow(QStandardItemModel* model, const QStringList& values, int sourceIndex)
{
    QList<QStandardItem*> row;
    for (const auto& value : values) {
        auto* item = new QStandardItem(value);
        item->setData(sourceIndex, Qt::UserRole);
        item->setToolTip(value);
        row.append(item);
    }
    model->appendRow(row);
}
int selected(ElaTableView* view)
{
    const auto rows = view->selectionModel()->selectedRows();
    return rows.isEmpty() ? -1 : rows.first().data(Qt::UserRole).toInt();
}
void select(ElaTableView* view, int sourceIndex)
{
    for (int row = 0; row < view->model()->rowCount(); ++row)
        if (view->model()->index(row, 0).data(Qt::UserRole).toInt() == sourceIndex) { view->selectRow(row); return; }
    if (view->model()->rowCount()) view->selectRow(0);
}
void emptyState(ElaTableView* view, ElaText* label)
{
    const int rows = view->model()->rowCount();
    label->setVisible(rows == 0);
    view->setVisible(rows != 0);
    view->setFixedHeight(qBound(180, view->verticalHeader()->length() + 42, 440));
}
void error(QWidget* parent, const QString& message)
{
    ElaMessageBar::error(ElaMessageBarType::TopRight, QStringLiteral("操作失败"), message, 5000, parent->window());
}

TimePicker::TimePicker(QTime value, QWidget* parent) : QWidget(parent)
{
    picker_ = new ElaRollerPicker(this);
    QStringList hours, minutes;
    for (int i = 0; i < 24; ++i) hours.append(QStringLiteral("%1").arg(i, 2, 10, QLatin1Char('0')));
    for (int i = 0; i < 60; ++i) minutes.append(QStringLiteral("%1").arg(i, 2, 10, QLatin1Char('0')));
    picker_->addRoller(hours); picker_->addRoller(minutes); picker_->addRoller(minutes);
    for (int i = 0; i < 3; ++i) picker_->setRollerWidth(i, 66);
    if (!value.isValid()) value = QTime(8, 0);
    picker_->setCurrentIndex({value.hour(), value.minute(), value.second()});
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(picker_);
    layout->addStretch();
    connect(picker_, &ElaRollerPicker::currentDataChanged, this, [this] { emit timeChanged(time()); });
}
QTime TimePicker::time() const
{
    const auto indexes = picker_->getCurrentIndex();
    return indexes.size() == 3 ? QTime(indexes[0], indexes[1], indexes[2]) : QTime();
}
void TimePicker::setTime(QTime value)
{
    if (!value.isValid()) value = QTime(8, 0);
    QSignalBlocker blocker(picker_);
    picker_->setCurrentIndex({value.hour(), value.minute(), value.second()});
}

namespace {
constexpr int dialogPreferredWidth = 440;
constexpr int dialogSideMargin = 28;

class DialogText final : public ElaText {
public:
    DialogText(const QString& value, QWidget* parent, int pixelSize = Metrics::BodyTextSize,
               ElaThemeType::ThemeColor role = ElaThemeType::BasicText)
        : ElaText(value, pixelSize, parent), role_(role)
    {
        setTextFormat(Qt::PlainText);
        setIsWrapAnywhere(true);
        connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { update(); });
    }

    QSize minimumSizeHint() const override { return {0, fontMetrics().height()}; }
    QSize sizeHint() const override
    {
        const int width = qBound(1, fontMetrics().horizontalAdvance(this->text()), dialogPreferredWidth - 2 * dialogSideMargin);
        return {width, heightForWidth(width)};
    }
    int heightForWidth(int width) const override
    {
        const auto metrics = fontMetrics();
        const auto bounds = metrics.boundingRect(QRect(0, 0, qMax(1, width), 0),
            Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere, this->text());
        return qMax(metrics.height(), bounds.height());
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        if (role_ == ElaThemeType::BasicText) {
            ElaText::paintEvent(event);
            return;
        }
        QPainter painter(this);
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        painter.setPen(eTheme->getThemeColor(eTheme->getThemeMode(), role_));
        painter.drawText(rect(), Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap | Qt::TextWrapAnywhere, text());
    }

private:
    ElaThemeType::ThemeColor role_;
};

class DialogContent final : public ElaScrollArea {
public:
    explicit DialogContent(QWidget* body, QWidget* parent) : ElaScrollArea(parent)
    {
        setWidgetResizable(true);
        setWidget(body);
        body->setAutoFillBackground(false);
        body->installEventFilter(this);
        auto policy = sizePolicy();
        policy.setHeightForWidth(true);
        setSizePolicy(policy);
        enableTouchScrolling(this, Qt::Horizontal | Qt::Vertical);
    }

    QSize minimumSizeHint() const override { return {0, 0}; }
    QSize sizeHint() const override
    {
        const int width = qMax(dialogPreferredWidth, widget()->layout()->totalMinimumSize().width());
        return {width, heightForWidth(width)};
    }
    int heightForWidth(int width) const override
    {
        auto* layout = widget()->layout();
        const int bodyWidth = qMax(width, layout->totalMinimumSize().width());
        const int height = layout->totalHeightForWidth(bodyWidth);
        return height < 0 ? layout->totalSizeHint().height() : height;
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if (watched == widget() && event->type() == QEvent::LayoutRequest)
            updateGeometry();
        return ElaScrollArea::eventFilter(watched, event);
    }
};
}

FormDialog::FormDialog(QWidget* parent, const QString& title, const QString& action) : ElaContentDialog(parent->window())
{
    setLeftButtonText(QStringLiteral("取消"));
    setMiddleButtonText(action);
    setRightButtonText(QStringLiteral("__unused__"));
    for (auto* control : findChildren<ElaPushButton*>()) {
        sizeActionButton(control);
        if (control->text() == QStringLiteral("__unused__")) control->hide();
        if (control->text() == action) primary(control);
    }
    auto* body = new QWidget(this);
    body_ = new QVBoxLayout(body);
    body_->setContentsMargins(dialogSideMargin, 24, dialogSideMargin, 24);
    body_->setSpacing(12);
    body_->addWidget(new DialogText(title, body, Metrics::DialogTitleSize));
    error_ = new DialogText({}, body, Metrics::CaptionTextSize, ElaThemeType::StatusDanger);
    error_->setObjectName(QStringLiteral("validationError"));
    error_->hide();
    body_->addWidget(error_);
    content_ = new DialogContent(body, this);
    setCentralWidget(content_);
}
void FormDialog::field(const QString& label, QWidget* editor)
{
    auto* title = new DialogText(label, content_->widget());
    if (auto* edit = qobject_cast<ElaLineEdit*>(editor)) title->setBuddy(edit);
    if (auto* combo = qobject_cast<ElaComboBox*>(editor))
        combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    body_->insertWidget(body_->count() - 1, title);
    editor->setAccessibleName(label);
    body_->insertWidget(body_->count() - 1, editor);
}
ElaLineEdit* FormDialog::line(const QString& label, const QString& value)
{
    auto* edit = new ElaLineEdit(this); edit->setText(value); field(label, edit); return edit;
}
void FormDialog::message(const QString& message)
{
    body_->insertWidget(body_->count() - 1, new DialogText(message, content_->widget()));
}
void FormDialog::widget(QWidget* content)
{
    if (content) body_->insertWidget(body_->count() - 1, content);
}
void FormDialog::onMiddleButtonClicked()
{
    QPointer<FormDialog> guard(this);
    const auto action = submit;
    const QString failure = action ? action() : QString();
    if (!guard) return;
    if (!failure.isEmpty()) {
        error_->setText(failure);
        error_->show();
        content_->updateGeometry();
        QTimer::singleShot(0, this, [this] {
            if (isVisible()) content_->ensureWidgetVisible(error_, 0, 8);
        });
        return;
    }
    confirmed = true;
    close();
}
bool run(FormDialog* dialog)
{
    if (!dialog) return false;
    QPointer<FormDialog> guard(dialog);
    dialog->exec();
    if (!guard) return false;
    // Clear stack captures once the nested event loop returns while dialog is still alive.
    dialog->submit = {};
    const bool result = dialog->confirmed;
    // Retire after the button handler has returned from the nested event loop.
    QTimer::singleShot(0, dialog, &QObject::deleteLater);
    return result;
}
bool confirm(QWidget* parent, const QString& title, const QString& message)
{
    if (!parent) return false;
    auto* dialog = new FormDialog(parent, title);
    dialog->message(message);
    return run(dialog);
}

UnsavedDialog::UnsavedDialog(QWidget* parent, const QString& message) : ElaContentDialog(parent->window())
{
    setLeftButtonText(QStringLiteral("取消"));
    setMiddleButtonText(QStringLiteral("放弃"));
    setRightButtonText(QStringLiteral("保存"));
    for (auto* control : findChildren<ElaPushButton*>()) sizeActionButton(control);
    auto* body = new QWidget(this);
    auto* layout = new QVBoxLayout(body);
    layout->setContentsMargins(dialogSideMargin, 24, dialogSideMargin, 24);
    layout->addWidget(new DialogText(message, body, Metrics::DialogTitleSize));
    setCentralWidget(new DialogContent(body, this));
}

void UnsavedDialog::onMiddleButtonClicked() { choice_ = UnsavedChoice::Discard; close(); }
void UnsavedDialog::onRightButtonClicked() { choice_ = UnsavedChoice::Save; }

UnsavedChoice unsaved(QWidget* parent, const QString& message)
{
    if (!parent) return UnsavedChoice::Cancel;
    auto* dialog = new UnsavedDialog(parent, message);
    QPointer<UnsavedDialog> guard(dialog);
    dialog->exec();
    if (!guard) return UnsavedChoice::Cancel;
    const auto choice = dialog->choice();
    QTimer::singleShot(0, dialog, &QObject::deleteLater);
    return choice;
}
}
