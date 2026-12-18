#include "CourseBarAppearanceEditor.h"
#include "CourseBarPreview.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../CourseBar/CourseBarComponentRegistry.h"
#include "../../CourseBar/CourseBarPresetRegistry.h"
#include "../../Ui/UiWidgets.h"
#include <ElaColorDialog.h>
#include <ElaComboBox.h>
#include <ElaDialog.h>
#include <ElaLineEdit.h>
#include <ElaPivot.h>
#include <ElaScrollArea.h>
#include <ElaSpinBox.h>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <ElaTheme.h>
#include <QScrollBar>
#include <QTimer>
#include <QGridLayout>
#include <QScreen>
#include <QSignalBlocker>
#include <QScopedValueRollback>
#include <QVBoxLayout>
#include <algorithm>

namespace {
using namespace AppUi;
using namespace CourseBarPresetRegistry;

class SectionButton final : public ElaPushButton
{
public:
    SectionButton(const QString& title, QWidget* parent) : ElaPushButton(parent)
    {
        setAccessibleName(title);
        setAutoDefault(false);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setBorderRadius(6);
        setFixedHeight(34);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

protected:
    void paintEvent(QPaintEvent* event) override
    {
        ElaPushButton::paintEvent(event);
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const auto ink = ElaThemeColor(eTheme->getThemeMode(), BasicText);
        painter.setPen(ink);
        painter.drawText(rect().adjusted(12, 0, -36, 0), Qt::AlignLeft | Qt::AlignVCenter, accessibleName());
        painter.translate(width() - 19, height() / 2.);
        if (isChecked()) painter.rotate(180);
        painter.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawPolyline(QPolygonF{{-5, -2.5}, {0, 2.5}, {5, -2.5}});
    }
};

class Editor final : public ElaDialog
{
public:
    Editor(QWidget* parent, CourseBarComponentRegistry* registry);
private:
    void buildFields(QVBoxLayout* layout);
    QHBoxLayout* row(const QString& label);
    void number(const QString& label, int& target, int min, int max, const QString& suffix = {});
    void toggle(const QString& label, bool& target);
    void color(const QString& label, QString& target, bool allowTheme = true);
    void updatePreview();
    void previewOnDesktop();
    void refresh();
    void changed();
    void rebuildCards();
    void select(const CourseBarPreset& preset);
    void editPersonal(bool rename);
    void apply();

    CourseBarComponentRegistry* registry_;
    CourseBarAppearanceSettings draft_ = ConfigManager::instance().config().courseBarConfig;
    QList<CourseBarPreset> presets_;
    QList<std::function<void()>> bindings_;
    CourseBarPreview* preview_;
    ElaToggleSwitch* notificationPreview_;
    ElaText *title_, *warning_;
    ElaPivot* filter_;
    ElaScrollArea* scroll_;
    QGridLayout* grid_;
    QVBoxLayout* fields_ = nullptr;
    ElaPushButton *rename_, *remove_;
};

Editor::Editor(QWidget* parent, CourseBarComponentRegistry* registry)
    : ElaDialog(parent), registry_(registry)
{
    if (registry_) connect(this, &QDialog::finished, registry_, [registry, this] {
        registry->endAppearancePreview(this);
    });
    setWindowTitle(tr("自定义课程条外观"));
    setObjectName("courseBarAppearanceEditor");
    setWindowModality(Qt::WindowModal);
    setAttribute(Qt::WA_DeleteOnClose);
    setIsStayTop(false);
    setIsFixedSize(false);
    setAppBarHeight(38);
    setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(14, 8, 14, 12);
    root->setSpacing(7);
    auto* header = new QHBoxLayout;
    title_ = text({}, this, 17);
    title_->setTextFormat(Qt::PlainText);
    title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    header->addWidget(title_, 1);
    auto* backdrop = new ElaComboBox(this);
    backdrop->addItems({tr("模拟桌面"), tr("浅色背景"), tr("深色背景")});
    header->addWidget(backdrop);
    header->addWidget(text(tr("通知预览"), this));
    notificationPreview_ = new ElaToggleSwitch(this);
    notificationPreview_->setAccessibleName(tr("通知预览"));
    header->addWidget(notificationPreview_);
    root->addLayout(header);
    preview_ = new CourseBarPreview(this);
    preview_->setToolTip(tr("模拟背景下的样式示例，实际模糊效果取决于系统和桌面。"));
    root->addWidget(preview_);
    warning_ = text(tr("当前背景下文字对比度较低，可调整文字颜色或背景不透明度。"), this, 13);
    warning_->setWordWrap(true);
    root->addWidget(warning_);
    connect(backdrop, &ElaComboBox::currentIndexChanged, this, [this](int i) {
        preview_->backdrop = i;
        updatePreview();
    });
    connect(notificationPreview_, &ElaToggleSwitch::toggled, this, [this](bool on) {
        preview_->notification = on;
        updatePreview();
    });

    scroll_ = new ElaScrollArea(this);
    scroll_->setWidgetResizable(true);
    scroll_->setFrameShape(QFrame::NoFrame);
    scroll_->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; border: none; }"));
    scroll_->viewport()->setAutoFillBackground(false);
    auto* body = new ElaScrollPageArea(scroll_);
    body->setMinimumHeight(0);
    body->setMaximumHeight(QWIDGETSIZE_MAX);
    auto* content = new QVBoxLayout(body);
    content->setSizeConstraint(QLayout::SetMinAndMaxSize);
    content->setContentsMargins(10, 8, 10, 10);
    content->setSpacing(7);
    auto* filters = new QHBoxLayout;
    filter_ = new ElaPivot(body);
    filter_->setTextPixelSize(15);
    filter_->setPivotSpacing(16);
    for (const auto& name : {tr("全部"), tr("内置"), tr("插件"), tr("我的预设")}) filter_->appendPivot(name);
    filter_->setCurrentIndex(0);
    filters->addWidget(filter_);
    filters->addStretch();
    rename_ = button(tr("重命名"), body);
    remove_ = button(tr("删除"), body);
    filters->addWidget(rename_);
    filters->addWidget(remove_);
    content->addLayout(filters);
    grid_ = new QGridLayout;
    grid_->setSpacing(7);
    for (int i = 0; i < 3; ++i) grid_->setColumnStretch(i, 1);
    content->addLayout(grid_);
    buildFields(content);
    content->addStretch();
    scroll_->setWidget(body);
    body->setAutoFillBackground(false);
    root->addWidget(scroll_, 1);

    auto* footer = new QHBoxLayout;
    auto* reset = button(tr("恢复默认"), this);
    auto* save = button(tr("另存为预设"), this);
    auto* cancel = button(tr("取消"), this);
    auto* confirm = button(tr("应用"), this, true);
    confirm->setObjectName("applyCourseBarAppearance");
    footer->addWidget(reset);
    footer->addWidget(save);
    footer->addStretch();
    footer->addWidget(cancel);
    footer->addWidget(confirm);
    root->addLayout(footer);

    connect(reset, &ElaPushButton::clicked, this, [this] { select(presets_.first()); });
    connect(save, &ElaPushButton::clicked, this, [this] { editPersonal(false); });
    connect(rename_, &ElaPushButton::clicked, this, [this] { editPersonal(true); });
    connect(remove_, &ElaPushButton::clicked, this, [this] {
        draft_.customAppearancePresets.removeIf([this](const CourseBarPreset& p) { return p.id == draft_.appearanceSource; });
        draft_.appearanceSource.clear();
        rebuildCards();
    });
    connect(cancel, &ElaPushButton::clicked, this, &Editor::reject);
    connect(confirm, &ElaPushButton::clicked, this, &Editor::apply);
    connect(filter_, &ElaPivot::pivotClicked, this, &Editor::rebuildCards);
    if (registry_) connect(registry_, &CourseBarComponentRegistry::presetsChanged, this, &Editor::rebuildCards);
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, &Editor::refresh);
    rebuildCards();
    const auto available = parent->screen()->availableGeometry();
    const QSize target(qMin(620, available.width() - 32), qMin(548, qRound(available.height() * .71)));
    resize(target);
    move(available.center() - QPoint(width() / 2, height() / 2));
}

void Editor::rebuildCards()
{
    presets_ = all(draft_, registry_);
    while (auto* item = grid_->takeAt(0)) {
        item->widget()->hide();
        item->widget()->deleteLater();
        delete item;
    }
    const int filter = filter_->getCurrentIndex();
    int count = 0;
    for (const auto& preset : presets_) {
        const int group = preset.id.startsWith("builtin/") ? 1 : preset.provider.isEmpty() ? 3 : 2;
        if (filter && group != filter) continue;
        auto* card = new CourseBarPresetCard(preset, this);
        grid_->addWidget(card, count / 3, count % 3);
        connect(card, &ElaPushButton::clicked, this, [this, card] { select(card->preset); });
        ++count;
    }
    if (!count)
        grid_->addWidget(text(filter == 2 ? tr("启用提供外观预设的插件后，预设会显示在这里。")
                                         : tr("点击「另存为预设」保存当前样式。"), this), 0, 0, 1, 3);
    refresh();
}

void Editor::select(const CourseBarPreset& preset)
{
    draft_.appearance = preset.appearance;
    draft_.appearanceSource = preset.id;
    refresh();
    previewOnDesktop();
}

void Editor::changed()
{
    draft_.appearanceSource.clear();
    updatePreview();
    previewOnDesktop();
}

void Editor::previewOnDesktop()
{
    if (registry_ && isVisible()) registry_->previewAppearance(this, draft_.appearance);
}

void Editor::refresh()
{
    for (const auto& bind : bindings_) bind();
    updatePreview();
}

void Editor::updatePreview()
{
    title_->setText(currentName(draft_, presets_));
    title_->setToolTip(title_->text());
    preview_->style = draft_.appearance;
    preview_->update();
    warning_->setVisible(preview_->lowContrast());
    const bool personal = std::any_of(draft_.customAppearancePresets.cbegin(), draft_.customAppearancePresets.cend(),
        [this](const CourseBarPreset& p) { return p.id == draft_.appearanceSource; });
    rename_->setEnabled(personal);
    remove_->setEnabled(personal);
    for (int i = 0; i < grid_->count(); ++i) {
        auto* card = dynamic_cast<CourseBarPresetCard*>(grid_->itemAt(i)->widget());
        if (!card) continue;
        card->setChecked(card->preset.id == draft_.appearanceSource &&
                         card->preset.appearance.toJson() == draft_.appearance.toJson());
        card->update();
    }
}

void Editor::editPersonal(bool rename)
{
    auto* dialog = new ElaDialog(this);
    dialog->setWindowTitle(rename ? tr("重命名预设") : tr("另存为预设"));
    dialog->setWindowModality(Qt::WindowModal);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setIsStayTop(false);
    dialog->setWindowButtonFlags(ElaAppBarType::CloseButtonHint);
    auto* layout = new QVBoxLayout(dialog);
    layout->setContentsMargins(20, 20, 20, 20);
    auto* name = new ElaLineEdit(dialog);
    name->setObjectName("personalPresetName");
    name->setMaxLength(64);
    name->setPlaceholderText(tr("预设名称"));
    if (rename) name->setText(currentName(draft_, presets_));
    layout->addWidget(name);
    layout->addWidget(text(tr("点击外观编辑器中的「应用」后保存。"), dialog, 13));
    auto* confirm = button(tr("确定"), dialog, true);
    confirm->setEnabled(!name->text().trimmed().isEmpty());
    layout->addWidget(confirm);
    connect(name, &ElaLineEdit::textChanged, confirm, [confirm](const QString& s) {
        confirm->setEnabled(!s.trimmed().isEmpty());
    });
    connect(confirm, &ElaPushButton::clicked, dialog, [this, dialog, name, rename] {
        const auto title = name->text().trimmed();
        if (rename) {
            for (auto& p : draft_.customAppearancePresets)
                if (p.id == draft_.appearanceSource) p.name = title;
        } else {
            draft_.appearanceSource = QUuid::createUuid().toString(QUuid::WithoutBraces);
            draft_.customAppearancePresets.append(CourseBarPreset{draft_.appearanceSource, title, draft_.appearance});
        }
        filter_->setCurrentIndex(3);
        rebuildCards();
        dialog->accept();
    });
    dialog->resize(360, 180);
    dialog->show();
    name->setFocus();
}

void Editor::apply()
{
    auto& manager = ConfigManager::instance();
    auto latest = manager.config();
    static_cast<CourseBarAppearanceSettings&>(latest.courseBarConfig) = draft_;
    QString reason;
    if (!manager.commit(latest, &reason)) {
        if (registry_) registry_->endAppearancePreview(this);
        AppUi::error(this, tr("课程条外观保存失败：%1").arg(reason));
        return;
    }
    accept();
}

QHBoxLayout* Editor::row(const QString& label)
{
    auto* line = new QHBoxLayout;
    line->addWidget(text(label, this));
    line->addStretch();
    fields_->addLayout(line);
    return line;
}

void Editor::number(const QString& label, int& target, int min, int max, const QString& suffix)
{
    auto* spin = new ElaSpinBox(this);
    spin->setAccessibleName(label);
    spin->setRange(min, max);
    spin->setSuffix(suffix);
    spin->setFixedWidth(140);
    row(label)->addWidget(spin);
    bindings_.append([spin, &target] {
        const QSignalBlocker block(spin);
        spin->setValue(target);
    });
    connect(spin, &ElaSpinBox::valueChanged, this, [this, &target](int value) {
        target = value;
        changed();
    });
}

void Editor::toggle(const QString& label, bool& target)
{
    auto* control = new ElaToggleSwitch(this);
    control->setAccessibleName(label);
    row(label)->addWidget(control);
    bindings_.append([control, &target] {
        const QSignalBlocker block(control);
        control->setIsToggled(target);
    });
    connect(control, &ElaToggleSwitch::toggled, this, [this, &target](bool value) {
        target = value;
        changed();
    });
}

void Editor::color(const QString& label, QString& target, bool allowTheme)
{
    auto* line = row(label);
    auto* pick = button({}, this);
    pick->setAccessibleName(label);
    pick->setFixedWidth(140);
    auto* follow = allowTheme ? button(tr("跟随主题"), this) : nullptr;
    if (follow) line->addWidget(follow);
    line->addWidget(pick);
    auto sync = [pick, follow, &target] {
        const QColor value = CourseBarStyle::color(target);
        if (follow) follow->setEnabled(target != "theme");
        pick->setText(value.name().toUpper());
        QPixmap chip(18, 18);
        chip.fill(value);
        pick->setIcon(QIcon(chip));
    };
    bindings_.append(sync);
    if (follow) connect(follow, &ElaPushButton::clicked, this, [this, &target, sync] {
        target = QStringLiteral("theme");
        sync();
        changed();
    });
    connect(pick, &ElaPushButton::clicked, this, [this, &target, sync] {
        auto* dialog = new ElaColorDialog(this);
        dialog->setWindowModality(Qt::WindowModal);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setCurrentColor(CourseBarStyle::color(target));
        // The picker closes on both confirm and cancel. Only colorSelected
        // changes the editor draft, including its original theme binding.
        connect(dialog, &ElaColorDialog::pCurrentColorChanged, this, [this, dialog, &target] {
            const auto color = dialog->getCurrentColor();
            if (!color.isValid()) return;
            QScopedValueRollback<QString> temporary(target, color.name());
            preview_->style = draft_.appearance;
            preview_->update();
            previewOnDesktop();
        });
        connect(dialog, &QDialog::finished, this, [this] {
            updatePreview();
            previewOnDesktop();
        });
        connect(dialog, &ElaColorDialog::colorSelected, this, [this, &target, sync](QColor value) {
            if (!value.isValid()) return;
            target = value.name();
            sync();
            changed();
        });
        dialog->show();
    });
}

void Editor::buildFields(QVBoxLayout* layout)
{
    auto group = [this, layout](const QString& name) {
        auto* expand = new SectionButton(name, this);
        layout->addWidget(expand);
        auto* panel = new ElaScrollPageArea(this);
        panel->setMinimumHeight(0);
        panel->setMaximumHeight(QWIDGETSIZE_MAX);
        fields_ = new QVBoxLayout(panel);
        fields_->setContentsMargins(16, 12, 16, 12);
        fields_->setSpacing(9);
        layout->addWidget(panel);
        panel->hide();
        connect(expand, &ElaPushButton::toggled, this, [this, panel, expand](bool open) {
            panel->setVisible(open);
            if (!open) return;
            // Wait for the scroll range to reflect the expanded content.
            QTimer::singleShot(0, panel, [this, panel, expand] {
                if (!panel->isVisible()) return;
                const int top = expand->mapTo(scroll_->widget(), QPoint()).y() - 6;
                const int bottom = panel->mapTo(scroll_->widget(), QPoint(0, panel->height())).y() + 6;
                auto* bar = scroll_->verticalScrollBar();
                bar->setValue(qMin(top, qMax(bar->value(), bottom - scroll_->viewport()->height())));
            });
        });
        return expand;
    };
    auto& s = draft_.appearance;
    const QString px = QStringLiteral(" px");
    const QString percent = QStringLiteral(" %");
    group(tr("背景与边框"));
    auto* mode = new ElaComboBox(this);
    mode->addItem(tr("亚克力模糊"), "acrylic");
    mode->addItem(tr("纯色"), "solid");
    mode->addItem(tr("透明"), "transparent");
    row(tr("背景效果"))->addWidget(mode);
    bindings_.append([mode, &s] {
        const QSignalBlocker block(mode);
        mode->setCurrentIndex(mode->findData(s.background.mode));
    });
    connect(mode, &ElaComboBox::currentIndexChanged, this, [this, mode, &s] {
        s.background.mode = mode->currentData().toString();
        changed();
    });
    color(tr("背景颜色"), s.background.color);
    number(tr("背景不透明度"), s.background.opacity, 0, 100, percent);
    number(tr("整体圆角"), s.background.radius, 0, 25, px);
    toggle(tr("显示边框"), s.border.enabled);
    color(tr("边框颜色"), s.border.color);
    number(tr("边框不透明度"), s.border.opacity, 0, 100, percent);
    number(tr("边框粗细"), s.border.width, 0, 5, px);
    group(tr("字体与文字"));
    auto* fonts = new ElaComboBox(this);
    fonts->setFixedWidth(250);
    fonts->addItems(QFontDatabase::families());
    row(tr("字体"))->addWidget(fonts);
    bindings_.append([fonts, &s] {
        const QSignalBlocker block(fonts);
        const int index = fonts->findText(s.text.fontFamily);
        fonts->setCurrentIndex(index >= 0 ? index : fonts->findText("Microsoft YaHei UI"));
        fonts->setToolTip(index >= 0 ? s.text.fontFamily : tr("未安装 %1，使用默认字体").arg(s.text.fontFamily));
    });
    connect(fonts, &ElaComboBox::currentTextChanged, this, [this, &s](const QString& value) {
        s.text.fontFamily = value;
        changed();
    });
    number(tr("字号"), s.text.fontSize, 12, 32, px);
    number(tr("字重"), s.text.fontWeight, 100, 900);
    color(tr("普通文字"), s.text.color, false);
    color(tr("当前课程文字"), s.text.activeColor, false);
    group(tr("当前课程高亮"));
    color(tr("高亮颜色"), s.highlight.color);
    number(tr("高亮不透明度"), s.highlight.opacity, 0, 100, percent);
    number(tr("高亮圆角"), s.highlight.radius, 0, 25, px);
    group(tr("进度条"));
    toggle(tr("显示进度条"), s.progress.enabled);
    color(tr("进度颜色"), s.progress.color);
    color(tr("轨道颜色"), s.progress.trackColor);
    number(tr("轨道不透明度"), s.progress.trackOpacity, 0, 100, percent);
    number(tr("进度条高度"), s.progress.height, 1, 12, px);
    number(tr("进度条圆角"), s.progress.radius, 0, 6, px);
    group(tr("折叠按钮"));
    color(tr("折叠按钮颜色"), s.handle.color);
    number(tr("按钮不透明度"), s.handle.opacity, 0, 100, percent);
    auto* notifications = group(tr("通知外观"));
    connect(notifications, &ElaPushButton::toggled, notificationPreview_, &ElaToggleSwitch::setIsToggled);
    toggle(tr("显示铃铛图标"), s.notification.showIcon);
    number(tr("图标尺寸"), s.notification.iconSize, 12, 45, px);
    number(tr("通知字号"), s.notification.fontSize, 12, 38, px);
    color(tr("通知背景"), s.notification.color);
    color(tr("通知文字"), s.notification.textColor, false);
    layout->addWidget(text(tr("尺寸以 49 px 栏高为基准，随课程条高度缩放。"), this, 13));
}
}

void CourseBarAppearanceEditor::addSection(QVBoxLayout* layout, QWidget* parent, CourseBarComponentRegistry* registry)
{
    auto* area = AppUi::section(layout, QObject::tr("课程条外观"));
    auto* row = new QHBoxLayout;
    auto* name = AppUi::text({}, parent);
    name->setTextFormat(Qt::PlainText);
    name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    row->addWidget(name, 1);
    auto* open = AppUi::button(QObject::tr("自定义外观"), parent);
    open->setObjectName("editCourseBarAppearance");
    row->addWidget(open);
    area->addLayout(row);
    auto* preview = new CourseBarPreview(parent);
    area->addWidget(preview);
    auto refresh = [name, preview, registry] {
        const auto& bar = ConfigManager::instance().config().courseBarConfig;
        name->setText(QObject::tr("当前外观    %1").arg(currentName(bar, all(bar, registry))));
        name->setToolTip(name->text());
        preview->style = bar.appearance;
        preview->update();
    };
    QObject::connect(open, &ElaPushButton::clicked, parent, [parent, registry] {
        auto* editor = new Editor(parent->window(), registry);
        editor->show();
    });
    auto& manager = ConfigManager::instance();
    QObject::connect(&manager, &ConfigManager::courseBarAppearanceChanged, preview, refresh);
    QObject::connect(&manager, &ConfigManager::courseBarChanged, preview, refresh);
    if (registry) QObject::connect(registry, &CourseBarComponentRegistry::presetsChanged, preview, refresh);
    refresh();
}
