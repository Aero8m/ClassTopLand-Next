#include "CourseBarSettingsTab.h"
#include "CourseBarAppearanceEditor.h"
#include "../../CourseBar/CourseBarComponentRegistry.h"

#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../CourseBar/CourseBarMetrics.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include "../../Utils/UiAccess/UiAccess.h"
#include "../../Ui/UiWidgets.h"
#include <ElaComboBox.h>
#include <ElaDialog.h>
#include <ElaLineEdit.h>
#include <ElaPushButton.h>
#include <ElaSpinBox.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaToggleSwitch.h>
#include <QDrag>
#include <QDataStream>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QHBoxLayout>
#include <QListWidget>
#include <QMimeData>
#include <QPainter>
#include <QSignalBlocker>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <functional>
#include <limits>

namespace {
constexpr auto componentMime = "application/x-qabstractitemmodeldatalist";
QString componentName(CourseBarComponentType type)
{
    switch (type) {
    case CourseBarComponentType::Date: return QObject::tr("日期");
    case CourseBarComponentType::CourseView: return QObject::tr("课程查看");
    case CourseBarComponentType::TextTip: return QObject::tr("文本提示");
    case CourseBarComponentType::Countdown: return QObject::tr("倒计时");
    case CourseBarComponentType::Plugin: return QObject::tr("插件组件");
    }
    return {};
}

ElaPushButton* smallButton(const QString& title, const QString& accessible, QWidget* parent)
{
    auto* button = AppUi::compactButton(title, parent);
    button->setAccessibleName(accessible);
    button->setToolTip(accessible);
    return button;
}
}

// Drops propose a move using the original config index, including duplicate types.
// Only a successful disk commit changes either view.
class CourseBarComponentList final : public QListWidget
{
public:
    CourseBarComponentList(bool horizontal, const QString& scope, QWidget* parent)
        : QListWidget(parent), horizontal_(horizontal), scope_(scope)
    {
        setSelectionMode(QAbstractItemView::SingleSelection);
        setDragEnabled(true);
        setAcceptDrops(true);
        setDragDropMode(QAbstractItemView::DragDrop);
        setDefaultDropAction(Qt::MoveAction);
        setDropIndicatorShown(false);
        setEditTriggers(QAbstractItemView::NoEditTriggers);
        setFrameShape(QFrame::NoFrame);
        setSpacing(4);
        if (horizontal_) {
            setFlow(QListView::LeftToRight);
            setWrapping(false);
            setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
            setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        } else {
            setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        }
        AppUi::enableTouchScrolling(this, horizontal_ ? Qt::Horizontal : Qt::Vertical);
    }

    std::function<void(int, int)> moved;
    void identify(QListWidgetItem* item, int index) const
    {
        item->setData(Qt::UserRole, index);
        item->setData(Qt::UserRole + 1, scope_);
    }

protected:
    void startDrag(Qt::DropActions) override
    {
        if (!currentItem()) return;
        QDrag drag(this);
        drag.setMimeData(model()->mimeData({model()->index(currentRow(), 0)}));
        drag.setPixmap(viewport()->grab(visualItemRect(currentItem())));
        drag.exec(Qt::MoveAction);
    }
    void dragEnterEvent(QDragEnterEvent* event) override
    {
        if (!accepts(event->mimeData())) { event->ignore(); return; }
        QListWidget::dragEnterEvent(event);
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
    void dragMoveEvent(QDragMoveEvent* event) override
    {
        if (!accepts(event->mimeData())) { event->ignore(); return; }
        // Keep Qt's edge auto-scroll when the component list exceeds the viewport.
        QListWidget::dragMoveEvent(event);
        insertion_ = insertionAt(event->position().toPoint());
        viewport()->update();
        event->setDropAction(Qt::MoveAction);
        event->accept();
    }
    void dragLeaveEvent(QDragLeaveEvent* event) override
    {
        QListWidget::dragLeaveEvent(event);
        insertion_ = -1;
        viewport()->update();
        event->accept();
    }
    void dropEvent(QDropEvent* event) override
    {
        if (!accepts(event->mimeData())) { event->ignore(); return; }
        const int from = sourceIndex(event->mimeData());
        const int slot = insertionAt(event->position().toPoint());
        int to = slot < count() ? item(slot)->data(Qt::UserRole).toInt()
                               : count() ? item(count() - 1)->data(Qt::UserRole).toInt() + 1 : 0;
        if (from < to) --to;
        QDragLeaveEvent leave;
        QListWidget::dragLeaveEvent(&leave); // Stop scrolling without mutating the model.
        insertion_ = -1;
        viewport()->update();
        event->setDropAction(Qt::MoveAction);
        event->accept();
        if (moved) moved(from, to);
    }
    void paintEvent(QPaintEvent* event) override
    {
        QListWidget::paintEvent(event);
        if (insertion_ < 0 || !count()) return;
        const QRect bounds = visualItemRect(item(qMin(insertion_, count() - 1)));
        QPainter painter(viewport());
        painter.setPen(QPen(ThemeManager::instance().themeColor(), 3));
        if (horizontal_) {
            const int x = insertion_ < count() ? bounds.left() - 2 : bounds.right() + 2;
            painter.drawLine(x, bounds.top(), x, bounds.bottom());
        } else {
            const int y = insertion_ < count() ? bounds.top() - 2 : bounds.bottom() + 2;
            painter.drawLine(bounds.left(), y, bounds.right(), y);
        }
    }
private:
    bool accepts(const QMimeData* mime) const
    {
        return sourceIndex(mime) >= 0;
    }
    int sourceIndex(const QMimeData* mime) const
    {
        if (!mime->hasFormat(componentMime)) return -1;
        QDataStream stream(mime->data(componentMime));
        int row = -1, column = -1;
        QMap<int, QVariant> roles;
        stream >> row >> column >> roles;
        if (stream.status() != QDataStream::Ok || !stream.atEnd() ||
            roles.value(Qt::UserRole + 1).toString() != scope_ || !roles.contains(Qt::UserRole)) return -1;
        return roles.value(Qt::UserRole).toInt();
    }
    int insertionAt(const QPoint& point) const
    {
        for (int i = 0; i < count(); ++i) {
            const QRect bounds = visualItemRect(item(i));
            if (horizontal_ ? point.x() < bounds.center().x() : point.y() < bounds.center().y()) return i;
        }
        return count();
    }
    bool horizontal_;
    QString scope_;
    int insertion_ = -1;
};

CourseBarSettingsTab::CourseBarSettingsTab(QWidget* parent, CourseBarComponentRegistry* registry) : ElaScrollPage(parent), registry_(registry)
{
    using namespace AppUi;
    setObjectName(QStringLiteral("courseBarSettingsTab"));
    auto* layout = page(this, tr("课程条"));
    auto* basics = section(layout, tr("基本设置"));
    enableSwitch_ = new ElaToggleSwitch(this);
    enableSwitch_->setObjectName(QStringLiteral("courseBarEnableSwitch"));
    enableSwitch_->setAccessibleName(tr("启用课程条"));
    addRow(basics, tr("启用课程条"), enableSwitch_);
    uiAccessSwitch_ = new ElaToggleSwitch(this);
    uiAccessSwitch_->setObjectName(QStringLiteral("courseBarUiAccessSwitch"));
    uiAccessSwitch_->setAccessibleName(tr("UIAccess 增强置顶"));
    addRow(basics, tr("增强置顶"), uiAccessSwitch_, tr("切换后自动重启，开启时需管理员授权。"));
    uiAccessStatus_ = caption({}, this);
    uiAccessStatus_->setObjectName(QStringLiteral("courseBarUiAccessStatus"));
    basics->addWidget(uiAccessStatus_);
    heightSpin_ = new ElaSpinBox(this);
    heightSpin_->setObjectName(QStringLiteral("courseBarHeightSpin"));
    heightSpin_->setAccessibleName(tr("课程条高度"));
    heightSpin_->setRange(1, std::numeric_limits<int>::max());
    heightSpin_->setSuffix(QStringLiteral(" px"));
    heightSpin_->setKeyboardTracking(false);
    addRow(basics, tr("课程条高度"), heightSpin_);

    componentSpacingSpin_ = new ElaSpinBox(this);
    componentSpacingSpin_->setObjectName(QStringLiteral("courseBarComponentSpacingSpin"));
    componentSpacingSpin_->setAccessibleName(tr("控件间距"));
    componentSpacingSpin_->setToolTip(tr("控件之间的距离，以 49 px 栏高为基准随高度缩放；0 表示无间距"));
    componentSpacingSpin_->setRange(0, CourseBarConfig::MaximumSpacing);
    componentSpacingSpin_->setSuffix(QStringLiteral(" px"));
    componentSpacingSpin_->setKeyboardTracking(false);
    addRow(basics, tr("控件间距"), componentSpacingSpin_);

    const QString scope = QUuid::createUuid().toString(QUuid::WithoutBraces);
    CourseBarAppearanceEditor::addSection(layout, this, registry_);

    auto* previewBody = section(layout, tr("布局预览"));
    previewStatus_ = caption({}, this);
    previewStatus_->setObjectName(QStringLiteral("courseBarPreviewStatus"));
    previewBody->addWidget(previewStatus_);
    auto* previewRow = new QHBoxLayout;
    previewRow->setSpacing(Metrics::ActionSpacing);
    auto* handle = text(tr("收起"), this);
    handle->setAlignment(Qt::AlignCenter);
    handle->setFixedWidth(40);
    handle->setToolTip(tr("收起按钮固定在最左侧"));
    previewRow->addWidget(handle);
    preview_ = new CourseBarComponentList(true, scope, this);
    preview_->setObjectName(QStringLiteral("courseBarPreview"));
    preview_->setAccessibleName(tr("拖拽调整课程条组件位置"));
    preview_->setToolTip(tr("拖动调整顺序，点击定位组件；仅显示已启用的组件"));
    preview_->setFixedHeight(92);
    previewRow->addWidget(preview_, 1);
    previewBody->addLayout(previewRow);

    auto* retainedHeader = new QHBoxLayout;
    retainedHeader->setSpacing(Metrics::ActionSpacing);
    retainedSummary_ = caption({}, this);
    retainedSummary_->setObjectName(QStringLiteral("courseBarRetainedSummary"));
    retainedHeader->addWidget(retainedSummary_, 1);
    retainedToggle_ = smallButton(tr("管理 ▾"), tr("展开“收起后仍显示”组件清单"), this);
    retainedToggle_->setObjectName(QStringLiteral("courseBarRetainedToggle"));
    retainedHeader->addWidget(retainedToggle_);
    previewBody->addLayout(retainedHeader);
    retainedContent_ = new QWidget(this);
    retainedContent_->setObjectName(QStringLiteral("courseBarRetainedContent"));
    auto* retainedLayout = new QVBoxLayout(retainedContent_);
    retainedLayout->setContentsMargins(0, 0, 0, 0);
    retainedLayout->setSpacing(8);
    retainedLayout->addWidget(caption(tr("只影响点击左侧“收起”后的显示；关闭“启用课程条”仍会隐藏全部。"),
                                      retainedContent_));
    retainedListLayout_ = new QVBoxLayout;
    retainedListLayout_->setSpacing(6);
    retainedLayout->addLayout(retainedListLayout_);
    retainedContent_->hide();
    previewBody->addWidget(retainedContent_);
    connect(retainedToggle_, &ElaPushButton::clicked, this, [this] {
        setRetainedExpanded(!retainedExpanded_);
    });
    setRetainedExpanded(false);

    auto* body = section(layout, tr("组件管理"));
    auto* addRowLayout = new QHBoxLayout;
    addRowLayout->setSpacing(Metrics::ActionSpacing);
    addRowLayout->addWidget(text(tr("添加组件"), this));
    typeCombo_ = new ElaComboBox(this);
    typeCombo_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    typeCombo_->setObjectName(QStringLiteral("courseBarComponentType"));
    typeCombo_->setAccessibleName(tr("添加的组件类型"));
    typeCombo_->addItem(tr("日期"), static_cast<int>(CourseBarComponentType::Date));
    typeCombo_->addItem(tr("课程查看"), static_cast<int>(CourseBarComponentType::CourseView));
    typeCombo_->addItem(tr("文本提示"), static_cast<int>(CourseBarComponentType::TextTip));
    typeCombo_->addItem(tr("倒计时"), static_cast<int>(CourseBarComponentType::Countdown));
    addRowLayout->addWidget(typeCombo_, 1);
    if (registry_) {
        typeCombo_->clear(); const auto types = registry_->types();
        for (auto it = types.begin(); it != types.end(); ++it) typeCombo_->addItem(it.value(), it.key());
        connect(registry_, &CourseBarComponentRegistry::changed, this, [this] {
            const auto selected = typeCombo_->currentData(); const QSignalBlocker blocker(typeCombo_); typeCombo_->clear();
            const auto types = registry_->types(); for (auto it = types.begin(); it != types.end(); ++it) typeCombo_->addItem(it.value(), it.key());
            typeCombo_->setCurrentIndex(qMax(0, typeCombo_->findData(selected))); scheduleRefresh();
        });
    }
    auto* add = button(tr("添加"), this, true);
    add->setObjectName(QStringLiteral("addCourseBarComponent"));
    addRowLayout->addWidget(add);
    body->addLayout(addRowLayout);
    components_ = new CourseBarComponentList(false, scope, this);
    components_->setObjectName(QStringLiteral("courseBarComponents"));
    components_->setAccessibleName(tr("课程条组件列表"));
    components_->setToolTip(tr("拖动组件或使用箭头调整顺序"));
    body->addWidget(components_);
    emptyLabel_ = caption(tr("暂无组件"), this);
    body->addWidget(emptyLabel_);

    auto* footer = new QHBoxLayout;
    footer->addStretch();
    auto* reset = button(tr("恢复默认"), this);
    reset->setObjectName(QStringLiteral("resetCourseBarSettings"));
    footer->addWidget(reset);
    layout->addLayout(footer);
    layout->addStretch();

    connect(enableSwitch_, &ElaToggleSwitch::toggled, this, [this](bool enabled) {
        if (enabled == config_.enable) return;
        auto candidate = config_; candidate.enable = enabled; save(candidate, selected_);
    });
    connect(uiAccessSwitch_, &ElaToggleSwitch::toggled, this, [this](bool enabled) {
        if (uiAccessSwitching_ || !UiAccess::supported()) return;
        if (enabled == config_.uiAccessEnabled && enabled == UiAccess::enabled()) return;
        setUiAccessSwitching(true);
        emit uiAccessChangeRequested(enabled);
    });
    connect(heightSpin_, &ElaSpinBox::valueChanged, this, [this](int height) {
        if (height == config_.height) return;
        auto candidate = config_; candidate.height = height; save(candidate, selected_);
    });
    connect(componentSpacingSpin_, &ElaSpinBox::valueChanged, this, [this](int spacing) {
        if (spacing == config_.componentSpacing) return;
        auto candidate = config_; candidate.componentSpacing = spacing; save(candidate, selected_);
    });
    connect(add, &ElaPushButton::clicked, this, [this] {
        auto candidate = config_;
        auto added = registry_ ? CourseBarComponentRegistry::configuration(typeCombo_->currentData().toString())
                               : CourseBarComponentConfig{static_cast<CourseBarComponentType>(typeCombo_->currentData().toInt()), true};
        added.keepVisibleWhenCollapsed =
            CourseBarComponentConfig::defaultKeepVisibleWhenCollapsed(added.type);
        candidate.components.append(added);
        save(candidate, candidate.components.size() - 1);
    });
    connect(reset, &ElaPushButton::clicked, this, [this] {
        if (uiAccessSwitching_) return;
        if (UiAccess::supported() && (config_.uiAccessEnabled || UiAccess::enabled())) {
            resetPending_ = true;
            setUiAccessSwitching(true);
            emit uiAccessChangeRequested(false);
            // Apply the remaining defaults only after the permission transition
            // has been accepted; a canceled exit must preserve all settings.
            return;
        }
        save(CourseBarConfig{}, 0, true);
    });
    connect(preview_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) selectComponent(item->data(Qt::UserRole).toInt());
    });
    connect(components_, &QListWidget::currentItemChanged, this, [this](QListWidgetItem* item) {
        if (item) selectComponent(item->data(Qt::UserRole).toInt());
    });
    preview_->moved = components_->moved = [this](int from, int to) { moveComponent(from, to); };
    connect(eTheme, &ElaTheme::themeModeChanged, this, [this] { refreshTheme(); });
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, &CourseBarSettingsTab::refreshTheme);
    connect(&ConfigManager::instance(), &ConfigManager::courseBarChanged, this, &CourseBarSettingsTab::scheduleRefresh);
    refresh();
}

void CourseBarSettingsTab::refreshControls()
{
    const QSignalBlocker enableBlock(enableSwitch_), heightBlock(heightSpin_);
    const QSignalBlocker componentSpacingBlock(componentSpacingSpin_);
    enableSwitch_->setIsToggled(config_.enable);
    const QSignalBlocker uiAccessBlock(uiAccessSwitch_);
    uiAccessSwitch_->setIsToggled(config_.uiAccessEnabled);
    uiAccessSwitch_->setEnabled(UiAccess::supported() && !uiAccessSwitching_);
    uiAccessStatus_->setText(!UiAccess::supported() ? tr("仅支持 Windows")
        : uiAccessSwitching_ ? tr("切换中…") : UiAccess::enabled() ? tr("增强置顶") : tr("普通置顶"));
    uiAccessStatus_->setVisible(!UiAccess::supported() || uiAccessSwitching_);
    heightSpin_->setValue(config_.height);
    componentSpacingSpin_->setValue(config_.componentSpacing);
}

int CourseBarSettingsTab::componentIndex(const QString& id) const
{
    for (int i = 0; i < config_.components.size(); ++i)
        if (config_.components.at(i).instanceId == id) return i;
    return -1;
}

void CourseBarSettingsTab::setRetainedExpanded(bool expanded)
{
    retainedExpanded_ = expanded;
    retainedContent_->setVisible(expanded);
    retainedToggle_->setText(expanded ? tr("收起 ▴") : tr("管理 ▾"));
    const QString accessible = expanded ? tr("收起“收起后仍显示”组件清单")
                                        : tr("展开“收起后仍显示”组件清单");
    retainedToggle_->setAccessibleName(accessible);
    retainedToggle_->setToolTip(accessible);
}

void CourseBarSettingsTab::refreshRetained()
{
    using namespace AppUi;
    while (auto* item = retainedListLayout_->takeAt(0)) {
        delete item->widget();
        delete item;
    }

    QStringList retained;
    for (int i = 0; i < config_.components.size(); ++i) {
        const auto& component = config_.components.at(i);
        const QString name = registry_ ? registry_->name(component) : componentName(component.type);
        if (component.enabled && component.keepVisibleWhenCollapsed) retained.append(name);

        auto* row = new QWidget(retainedContent_);
        auto* rowLayout = new QHBoxLayout(row);
        rowLayout->setContentsMargins(0, 0, 0, 0);
        rowLayout->setSpacing(8);
        auto* label = text(tr("%1. %2%3").arg(i + 1).arg(name, component.enabled ? QString() : tr("（已关闭）")), row);
        rowLayout->addWidget(label, 1);
        auto* toggle = new ElaToggleSwitch(row);
        toggle->setObjectName(QStringLiteral("courseBarComponentKeepVisible_%1").arg(i));
        toggle->setAccessibleName(tr("第 %1 个组件“%2”：收起后仍显示").arg(i + 1).arg(name));
        toggle->setToolTip(tr("只影响点击“收起”后的显示；关闭“启用课程条”时仍会全部隐藏"));
        toggle->setIsToggled(component.keepVisibleWhenCollapsed);
        rowLayout->addWidget(toggle);
        retainedListLayout_->addWidget(row);

        const QString id = component.instanceId;
        connect(toggle, &ElaToggleSwitch::toggled, this, [this, toggle, id](bool keepVisible) {
            const int index = componentIndex(id);
            if (index < 0) return;
            auto candidate = config_;
            candidate.components[index].keepVisibleWhenCollapsed = keepVisible;
            if (!save(candidate, selected_)) {
                const QSignalBlocker blocker(toggle);
                toggle->setIsToggled(config_.components.at(index).keepVisibleWhenCollapsed);
            }
        });
    }
    if (config_.components.isEmpty())
        retainedListLayout_->addWidget(caption(tr("尚未添加组件"), retainedContent_));
    retainedSummary_->setText(retained.isEmpty()
        ? tr("收起后仅保留收起按钮")
        : tr("收起后仍显示：%1").arg(retained.join(tr("、"))));
    setRetainedExpanded(retainedExpanded_);
}

void CourseBarSettingsTab::refresh()
{
    using namespace AppUi;
    config_ = ConfigManager::instance().config().courseBarConfig;
    refreshControls();
    for (auto it = pendingTexts_.begin(); it != pendingTexts_.end();) {
        const int index = componentIndex(it.key());
        if (index < 0 || config_.components.at(index).text == it.value()) it = pendingTexts_.erase(it);
        else ++it;
    }
    const QSignalBlocker previewBlock(preview_), listBlock(components_);
    preview_->clear();
    components_->clear();
    for (int i = 0; i < config_.components.size(); ++i) {
        const auto component = config_.components.at(i);
        const QString name = registry_ ? registry_->name(component) : componentName(component.type);
        auto* item = new QListWidgetItem(components_);
        components_->identify(item, i);
        auto* row = new QWidget;
        auto* bodyLayout = new QVBoxLayout(row);
        bodyLayout->setContentsMargins(10, 4, 10, 4);
        bodyLayout->setSpacing(6);
        auto* rowLayout = new QHBoxLayout;
        rowLayout->setSpacing(6);
        bodyLayout->addLayout(rowLayout);
        auto* grip = new ElaText(row);
        grip->setElaIcon(ElaIconType::GripVertical);
        grip->setTextPixelSize(16);
        grip->setFixedSize(18, 30);
        grip->setAttribute(Qt::WA_TransparentForMouseEvents);
        rowLayout->addWidget(grip);
        auto* label = text(tr("%1. %2%3").arg(i + 1).arg(name, component.enabled ? QString() : tr("（已关闭）")), row);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        rowLayout->addWidget(label, 1);
        if (component.type == CourseBarComponentType::TextTip) {
            auto* edit = new ElaLineEdit(row);
            edit->setObjectName(QStringLiteral("courseBarComponentText_%1").arg(i));
            edit->setAccessibleName(tr("第 %1 个文本提示的内容").arg(i + 1));
            edit->setPlaceholderText(tr("显示文本"));
            const auto id = component.instanceId;
            edit->setText(pendingTexts_.value(id, component.text));
            edit->setMinimumWidth(120);
            bodyLayout->addWidget(edit);
            connect(edit, &ElaLineEdit::textEdited, this, [this, id](const QString& value) {
                const int index = componentIndex(id);
                if (index >= 0 && config_.components.at(index).text != value) pendingTexts_.insert(id, value);
                else pendingTexts_.remove(id);
            });
            connect(edit, &ElaLineEdit::editingFinished, this, [this, id] {
                const int index = componentIndex(id);
                if (index < 0 || !pendingTexts_.contains(id)) return;
                auto candidate = config_;
                candidate.components[index].text = pendingTexts_.value(id);
                if (save(candidate, index)) pendingTexts_.remove(id);
            });
        }
        if (component.type == CourseBarComponentType::CourseView || component.type == CourseBarComponentType::Plugin) {
            auto* settings = smallButton(tr("设置"), tr("第 %1 个课程显示组件的设置").arg(i + 1), row);
            settings->setObjectName(QStringLiteral("courseBarComponentSettings_%1").arg(i));
            rowLayout->addWidget(settings);
            connect(settings, &ElaPushButton::clicked, this, [this, i] { showComponentSettings(i); });
        }
        auto* toggle = new ElaToggleSwitch(row);
        toggle->setObjectName(QStringLiteral("courseBarComponentEnable_%1").arg(i));
        toggle->setAccessibleName(tr("启用第 %1 个组件：%2").arg(i + 1).arg(name));
        toggle->setIsToggled(component.enabled);
        rowLayout->addWidget(toggle);
        auto* left = smallButton(QStringLiteral("←"), tr("将第 %1 个组件左移").arg(i + 1), row);
        auto* right = smallButton(QStringLiteral("→"), tr("将第 %1 个组件右移").arg(i + 1), row);
        auto* remove = smallButton(tr("移除"), tr("移除第 %1 个组件").arg(i + 1), row);
        left->setObjectName(QStringLiteral("courseBarComponentLeft_%1").arg(i));
        right->setObjectName(QStringLiteral("courseBarComponentRight_%1").arg(i));
        remove->setObjectName(QStringLiteral("courseBarComponentRemove_%1").arg(i));
        left->setEnabled(i > 0);
        right->setEnabled(i + 1 < config_.components.size());
        rowLayout->addWidget(left); rowLayout->addWidget(right); rowLayout->addWidget(remove);
        // The selected item has a two-pixel border on every side.
        item->setSizeHint(QSize(0, qMax(54, bodyLayout->sizeHint().height() + 4)));
        components_->setItemWidget(item, row);
        connect(toggle, &ElaToggleSwitch::toggled, this, [this, toggle, id = component.instanceId](bool enabled) {
            const int index = componentIndex(id);
            if (index < 0) return;
            auto candidate = config_;
            candidate.components[index].enabled = enabled;
            if (!save(candidate, index)) {
                const QSignalBlocker blocker(toggle);
                toggle->setIsToggled(config_.components.at(index).enabled);
            }
        });
        connect(left, &ElaPushButton::clicked, this, [this, i] { moveComponent(i, i - 1); });
        connect(right, &ElaPushButton::clicked, this, [this, i] { moveComponent(i, i + 1); });
        connect(remove, &ElaPushButton::clicked, this, [this, i] {
            auto candidate = config_; candidate.components.removeAt(i); save(candidate, i);
        });
        if (component.enabled) {
            auto* sample = new QListWidgetItem(preview_);
            preview_->identify(sample, i);
            switch (component.type) {
            case CourseBarComponentType::Date:
                sample->setText(tr("日期\n周一 10/05"));
                break;
            case CourseBarComponentType::CourseView:
                sample->setText(tr("课程查看\n语文　数学　英语"));
                break;
            case CourseBarComponentType::TextTip:
                sample->setText(tr("文本提示\n%1").arg(component.text));
                break;
            case CourseBarComponentType::Countdown:
                sample->setText(tr("倒计时\n00:35:00"));
                break;
            case CourseBarComponentType::Plugin:
                sample->setText(name + QLatin1Char('\n') + (registry_ ? registry_->previewText(component) : tr("静态预览")));
                break;
            }
            sample->setTextAlignment(Qt::AlignCenter);
            sample->setToolTip(tr("第 %1 个组件：%2；拖动调整位置").arg(i + 1).arg(name));
            sample->setSizeHint(QSize(component.type == CourseBarComponentType::Date ||
                                      component.type == CourseBarComponentType::Countdown ? 140 : 240,
                                      qBound(48, config_.height, 64)));
        }
    }
    components_->setVisible(!config_.components.isEmpty());
    int listHeight = components_->spacing();
    for (int i = 0; i < components_->count(); ++i)
        listHeight += components_->item(i)->sizeHint().height() + 2 * components_->spacing();
    components_->setFixedHeight(qBound(62, listHeight, 310));
    emptyLabel_->setVisible(config_.components.isEmpty());
    previewStatus_->setText(!config_.enable ? tr("课程条已关闭")
        : preview_->count() == 0 ? tr("暂无启用的组件") : QString());
    previewStatus_->setVisible(!previewStatus_->text().isEmpty());
    selected_ = config_.components.isEmpty() ? -1 : qBound(0, selected_, static_cast<int>(config_.components.size()) - 1);
    selectComponent(selected_);
    refreshRetained();
    refreshTheme();
}

void CourseBarSettingsTab::setUiAccessSwitching(bool switching)
{
    uiAccessSwitching_ = switching;
    if (!switching) resetPending_ = false;
    refreshControls();
}

void CourseBarSettingsTab::refreshTheme()
{
    const auto mode = eTheme->getThemeMode();
    const QString textCol = ElaThemeColor(mode, BasicText).name(QColor::HexArgb);
    const QString baseCol = ElaThemeColor(mode, BasicBase).name(QColor::HexArgb);
    const QString borderCol = ElaThemeColor(mode, BasicBorder).name(QColor::HexArgb);
    const QString hoverCol = ElaThemeColor(mode, BasicHover).name(QColor::HexArgb);
    const QString accent = ElaThemeColor(mode, PrimaryNormal).name(QColor::HexArgb);
    const QString style = QStringLiteral(
        "QListWidget { background: transparent; color: %1; outline: none; }"
        "QListWidget::item { background: %2; border: 1px solid %3; border-radius: %6px; }"
        "QListWidget::item:selected { color: %1; border: 2px solid %4; }"
        "QListWidget::item:hover { background: %5; }")
        .arg(textCol, baseCol, borderCol, accent, hoverCol)
        .arg(AppUi::Metrics::CardRadius);
    preview_->setStyleSheet(style);
    components_->setStyleSheet(style);
}

void CourseBarSettingsTab::selectComponent(int index)
{
    selected_ = index;
    const QSignalBlocker previewBlock(preview_), listBlock(components_);
    components_->setCurrentRow(index);
    preview_->setCurrentRow(-1);
    for (int i = 0; i < preview_->count(); ++i)
        if (preview_->item(i)->data(Qt::UserRole).toInt() == index) {
            preview_->setCurrentRow(i); break;
        }
}

void CourseBarSettingsTab::moveComponent(int from, int to)
{
    if (from < 0 || from >= config_.components.size() || to < 0 || to >= config_.components.size() || from == to) return;
    auto candidate = config_;
    candidate.components.move(from, to);
    save(candidate, to);
}

void CourseBarSettingsTab::showComponentSettings(int index)
{
    using namespace AppUi;
    if (index >= 0 && index < config_.components.size() && config_.components.at(index).type == CourseBarComponentType::Plugin && registry_) { registry_->openSettings(config_.components.at(index).instanceId, window()); return; }
    if (index < 0 || index >= config_.components.size() ||
        config_.components.at(index).type != CourseBarComponentType::CourseView) return;
    if (componentSettingsDialog_ && componentSettingsDialog_->isVisible()) {
        componentSettingsDialog_->raise();
        componentSettingsDialog_->activateWindow();
        return;
    }
    auto* dialog = new ElaDialog(window());
    componentSettingsDialog_ = dialog;
    dialog->setObjectName(QStringLiteral("courseBarComponentDialog"));
    dialog->setWindowTitle(tr("课程显示组件设置"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setIsStayTop(false);
    dialog->setIsFixedSize(true);
    dialog->setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin,
                               Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin);
    layout->setSpacing(Metrics::CardSpacing);
    layout->addWidget(text(tr("第 %1 个组件 · 课程查看").arg(index + 1), dialog, Metrics::SectionTitleSize));
    auto* spacing = new ElaSpinBox(dialog);
    spacing->setObjectName(QStringLiteral("courseBarCourseSpacing_%1").arg(index));
    spacing->setAccessibleName(tr("课程间距"));
    spacing->setToolTip(tr("以 49 px 栏高为基准，随高度同比缩放"));
    spacing->setRange(0, CourseBarConfig::MaximumSpacing);
    spacing->setSuffix(QStringLiteral(" px"));
    spacing->setKeyboardTracking(false);
    spacing->setValue(config_.components.at(index).courseSpacing);
    addRow(layout, tr("课程间距"), spacing);
    auto* actualSpacing = caption(tr("当前间距：%1 px")
        .arg(CourseBarMetrics(config_.height, spacing->value()).courseSpacing()), dialog);
    layout->addWidget(actualSpacing);
    auto* footer = new QHBoxLayout;
    footer->addStretch();
    auto* close = button(tr("关闭"), dialog, true);
    close->setObjectName(QStringLiteral("closeCourseBarComponentSettings"));
    footer->addWidget(close);
    layout->addLayout(footer);
    connect(close, &ElaPushButton::clicked, dialog, &QDialog::accept);
    connect(dialog, &ElaDialog::closeButtonClicked, dialog, &QDialog::reject);
    const auto id = config_.components.at(index).instanceId;
    connect(spacing, &ElaSpinBox::valueChanged, this, [this, id, dialog, spacing, actualSpacing](int value) {
        const int index = componentIndex(id);
        if (index < 0) {
            dialog->close();
            return;
        }
        if (value == config_.components.at(index).courseSpacing) return;
        auto candidate = config_;
        candidate.components[index].courseSpacing = value;
        if (!save(candidate, index)) {
            const QSignalBlocker blocker(spacing);
            spacing->setValue(config_.components.at(index).courseSpacing);
        }
        actualSpacing->setText(tr("当前间距：%1 px")
            .arg(CourseBarMetrics(config_.height, spacing->value()).courseSpacing()));
    });
    dialog->adjustSize();
    dialog->show();
    dialog->moveToCenter();
    spacing->setFocus();
}

bool CourseBarSettingsTab::save(const CourseBarConfig& candidate, int selection, bool resetAll, bool prepared)
{
    if (registry_ && !prepared) {
        QStringList removed;
        for (const auto& previous : config_.components) {
            bool retained = false;
            for (const auto& next : candidate.components)
                if (next.instanceId == previous.instanceId) { retained = true; break; }
            if (!retained) removed.append(previous.instanceId);
        }
        if (!removed.isEmpty()) {
            if (preparingRemoval_) return false;
            preparingRemoval_ = true;
            const QPointer<CourseBarSettingsTab> self(this);
            const auto revision = ConfigManager::instance().revision();
            registry_->prepareRemoval(removed, [self, candidate, selection, resetAll, removed, revision](bool allowed) {
                if (!self) return;
                self->preparingRemoval_ = false;
                if (!allowed) return;
                auto& manager = ConfigManager::instance();
                if (resetAll) {
                    if (revision != manager.revision()) {
                        AppUi::error(self, tr("设置已变化，请重新确认重置"));
                        return;
                    }
                    self->save(candidate, selection, true, true);
                    return;
                }
                auto latest = manager.config().courseBarConfig;
                latest.components.removeIf([&removed](const auto& item) { return removed.contains(item.instanceId); });
                self->save(latest, selection, false, true);
            });
            return false;
        }
    }
    Config latest = ConfigManager::instance().config();
    auto merged = candidate;
    if (resetAll) merged.customAppearancePresets = latest.courseBarConfig.customAppearancePresets;
    else static_cast<CourseBarAppearanceSettings&>(merged) = latest.courseBarConfig;
    if (!resetAll) {
        if (candidate.enable == config_.enable) merged.enable = latest.courseBarConfig.enable;
        if (candidate.height == config_.height) merged.height = latest.courseBarConfig.height;
        if (candidate.componentSpacing == config_.componentSpacing) merged.componentSpacing = latest.courseBarConfig.componentSpacing;
        if (candidate.uiAccessEnabled == config_.uiAccessEnabled) merged.uiAccessEnabled = latest.courseBarConfig.uiAccessEnabled;
        for (auto& item : merged.components) for (const auto& current : latest.courseBarConfig.components)
            if (item.instanceId == current.instanceId) {
                item.settings = current.settings; item.extra = current.extra;
                for (const auto& base : config_.components) if (base.instanceId == item.instanceId) {
                    if (item.text == base.text) item.text = current.text;
                    if (item.courseSpacing == base.courseSpacing) item.courseSpacing = current.courseSpacing;
                    if (item.keepVisibleWhenCollapsed == base.keepVisibleWhenCollapsed)
                        item.keepVisibleWhenCollapsed = current.keepVisibleWhenCollapsed;
                    break;
                }
            }
    }
    latest.courseBarConfig = merged;
    QString error;
    const bool saved = ConfigManager::instance().commit(latest, &error);
    if (saved) {
        config_ = merged;
        selected_ = selection;
        emit configChanged();
    } else {
        QWidget* errorParent = componentSettingsDialog_ ? static_cast<QWidget*>(componentSettingsDialog_.data()) : this;
        refreshControls();
        AppUi::error(errorParent, tr("课程条配置保存失败：%1").arg(error));
    }
    return saved;
}

void CourseBarSettingsTab::scheduleRefresh()
{
    if (refreshPending_) return;
    refreshPending_ = true;
    QTimer::singleShot(0, this, [this] { refreshPending_ = false; refresh(); });
}
