#include "SettingsLayout.h"
#include "UiWidgets.h"
#include <ElaCalendarPicker.h>
#include <ElaPushButton.h>
#include <ElaScrollPageArea.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaWidgetToolsDef.h>
#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QBoxLayout>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QLineEdit>
#include <QResizeEvent>
#include <QSlider>
#include <QVBoxLayout>

namespace AppUi {
QVBoxLayout* pageContent(QWidget* parent, const QString& title, int titleSize)
{
    auto* body = new QVBoxLayout(parent);
    body->setContentsMargins(Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin,
                             Metrics::PageHorizontalMargin, Metrics::PageVerticalMargin);
    body->setSpacing(Metrics::PageSpacing);
    if (!title.isEmpty()) {
        auto* heading = text(title, parent, titleSize);
        heading->setObjectName(QStringLiteral("_ctlPageTitle"));
        auto font = heading->font(); font.setWeight(QFont::Medium); heading->setFont(font);
        body->addWidget(heading);
    }
    return body;
}
void configureCard(ElaScrollPageArea* area)
{
    area->setBorderRadius(Metrics::CardRadius);
    area->setMinimumHeight(0);
    area->setMaximumHeight(QWIDGETSIZE_MAX);
    area->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Minimum);
}
void configureCardLayout(QVBoxLayout* body)
{
    body->setSizeConstraint(QLayout::SetMinimumSize);
    body->setContentsMargins(Metrics::CardHorizontalPadding, Metrics::CardVerticalPadding,
                             Metrics::CardHorizontalPadding, Metrics::CardVerticalPadding);
    body->setSpacing(Metrics::CardSpacing);
}
void configureActionButton(ElaPushButton* button, bool accent)
{
    sizeActionButton(button);
    button->setBorderRadius(Metrics::ControlRadius);
    button->setCursor(Qt::PointingHandCursor);
    button->setProperty("appUiPrimary", accent);
    if (accent) primary(button);
    else {
        button->setLightDefaultColor(ElaThemeColor(ElaThemeType::Light, BasicBase));
        button->setDarkDefaultColor(ElaThemeColor(ElaThemeType::Dark, BasicBase));
        button->setLightHoverColor(ElaThemeColor(ElaThemeType::Light, BasicHover));
        button->setDarkHoverColor(ElaThemeColor(ElaThemeType::Dark, BasicHover));
        button->setLightPressColor(ElaThemeColor(ElaThemeType::Light, BasicPress));
        button->setDarkPressColor(ElaThemeColor(ElaThemeType::Dark, BasicPress));
        button->setLightTextColor(ElaThemeColor(ElaThemeType::Light, BasicText));
        button->setDarkTextColor(ElaThemeColor(ElaThemeType::Dark, BasicText));
    }
    button->update();
}
SettingsRow* addRow(QVBoxLayout* body, const QString& title, QWidget* editor, const QString& description)
{
    auto* row = new SettingsRow(body->parentWidget());
    row->setTitle(title);
    if (!description.isEmpty()) row->setDescription(description);
    if (editor) row->attachEditor(editor);
    body->addWidget(row);
    return row;
}
SettingsSection::SettingsSection(QWidget* parent) : QWidget(parent)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0); outer->setSpacing(8);
    heading_ = text({}, this, Metrics::SectionTitleSize);
    auto font = heading_->font(); font.setWeight(QFont::Medium); heading_->setFont(font);
    heading_->setObjectName(QStringLiteral("_ctlSectionTitle")); heading_->hide();
    outer->addWidget(heading_);
    auto* area = new ElaScrollPageArea(this);
    area->setObjectName(QStringLiteral("_ctlCardSurface")); configureCard(area);
    body_ = new QVBoxLayout(area); configureCardLayout(body_);
    outer->addWidget(area);
}
QString SettingsSection::title() const { return heading_->text(); }
void SettingsSection::setTitle(const QString& value) { heading_->setText(value); heading_->setVisible(!value.isEmpty()); }
SettingsRow::SettingsRow(QWidget* parent) : QWidget(parent)
{
    body_ = new QBoxLayout(QBoxLayout::LeftToRight, this);
    body_->setContentsMargins(0, 0, 0, 0); body_->setSpacing(Metrics::RowSpacing);
    labels_ = new QWidget(this); labels_->setObjectName(QStringLiteral("_ctlRowLabels"));
    auto* labels = new QVBoxLayout(labels_); labels->setContentsMargins(0, 0, 0, 0); labels->setSpacing(4);
    title_ = text({}, labels_, Metrics::BodyTextSize); title_->setObjectName(QStringLiteral("_ctlRowTitle"));
    description_ = caption({}, labels_); description_->setObjectName(QStringLiteral("_ctlRowDescription")); description_->hide();
    labels->addWidget(title_); labels->addWidget(description_);
    body_->addWidget(labels_, 1, Qt::AlignVCenter);
}
QString SettingsRow::title() const { return title_->text(); }
void SettingsRow::setTitle(const QString& value) { title_->setText(value); updateGeometry(); }
QString SettingsRow::description() const { return description_->text(); }
void SettingsRow::setDescription(const QString& value) { description_->setText(value); description_->setVisible(!value.isEmpty()); updateGeometry(); }
bool SettingsRow::attachEditor(QWidget* editor)
{
    if (editor_ && editor_ != editor) return false;
    if (editor_ == editor) return true;
    editor_ = editor;
    if (qobject_cast<QAbstractButton*>(editor) || qobject_cast<QLineEdit*>(editor) ||
        qobject_cast<QComboBox*>(editor) || qobject_cast<QAbstractSpinBox*>(editor)) {
        editor->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    } else if (const auto* slider = qobject_cast<QSlider*>(editor);
               slider && slider->orientation() == Qt::Horizontal && slider->tickPosition() == QSlider::NoTicks) {
        editor->setMinimumHeight(qMax(editor->minimumHeight(), ElaWidgetToolsSize::DefaultControlHeight));
    } else if (editor->metaObject()->className() == QByteArray("QWidget")) {
        for (auto* child : editor->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly)) {
            if (qobject_cast<QLineEdit*>(child) || qobject_cast<QComboBox*>(child) ||
                qobject_cast<QAbstractSpinBox*>(child) || qobject_cast<ElaCalendarPicker*>(child)) {
                child->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
            }
        }
    }
    const bool isComposite = editor->metaObject()->className() == QByteArray("QWidget");
    const bool compositeExpanding = isComposite &&
        (!editor->findChildren<QLineEdit*>().isEmpty() || !editor->findChildren<QComboBox*>().isEmpty());
    expanding_ = qobject_cast<QLineEdit*>(editor) || compositeExpanding;
    editorWidth_ = qobject_cast<QLineEdit*>(editor) ? 240
        : compositeExpanding ? qMax(240, editor->sizeHint().expandedTo(editor->minimumSizeHint()).width())
        : qobject_cast<QComboBox*>(editor) ? 180
        : qobject_cast<ElaCalendarPicker*>(editor) ? 180
        : qobject_cast<QDateTimeEdit*>(editor) ? 180
        : qobject_cast<QAbstractSpinBox*>(editor) ? 150 : 0;
    editorMinimumWidth_ = editor->minimumWidth();
    editorMaximumWidth_ = qMax(editorMinimumWidth_, editor->maximumWidth());
    if (!editorWidth_)
        editorWidth_ = qMax(1, editor->sizeHint().expandedTo(editor->minimumSizeHint()).width());
    editorWidth_ = qBound(editorMinimumWidth_, editorWidth_, editorMaximumWidth_);
    body_->addWidget(editor, expanding_ ? 1 : 0, Qt::AlignVCenter);
    arrange(); return true;
}
void SettingsRow::detachEditor(QWidget* editor)
{
    if (editor_ != editor) return;
    body_->removeWidget(editor);
    editor->setMinimumWidth(editorMinimumWidth_);
    editor->setMaximumWidth(editorMaximumWidth_);
    editor_.clear();
    expanding_ = false;
    updateGeometry();
}
int SettingsRow::heightForWidth(int width) const
{
    // Layout queries precede resizeEvent: predict the direction from the
    // requested width so ancestors reserve the stacked row's full height.
    const bool narrow = editor_ && width < 160 + 20 + editorWidth_;
    const int editorWidth = expanding_ ? qBound(editorWidth_, (width - 20) / 2, editorMaximumWidth_) : editorWidth_;
    const int labelWidth = qMax(1, !editor_ || narrow ? width : width - 20 - editorWidth);
    const int labelHeight = labels_->hasHeightForWidth() ? labels_->heightForWidth(labelWidth) : labels_->sizeHint().height();
    if (!editor_) return labelHeight;
    const int controlWidth = narrow
        ? qBound(editorMinimumWidth_, width, expanding_ ? editorMaximumWidth_ : editorWidth_)
        : editorWidth;
    const int preferredHeight = editor_->hasHeightForWidth() ?
        editor_->heightForWidth(controlWidth) : editor_->sizeHint().height();
    const int controlHeight = qBound(editor_->minimumHeight(), preferredHeight, editor_->maximumHeight());
    return narrow ? labelHeight + 20 + controlHeight : qMax(labelHeight, controlHeight);
}
void SettingsRow::arrange()
{
    if (!editor_) return;
    // Before the first resize, width() is still Qt's default placeholder size;
    // keep the normal horizontal layout until a real container width is known.
    const bool narrow = laidOut_ && width() < 160 + 20 + editorWidth_;
    const auto desired = narrow ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
    // Stacking the labels above the editor lets narrow rows retain native minimum widths.
    const int minimum = narrow ? editorMinimumWidth_ : editorWidth_;
    const int maximum = expanding_ ? editorMaximumWidth_
        : laidOut_ ? qMax(minimum, qMin(editorWidth_, width())) : editorWidth_;
    const QSizePolicy::Policy horizontal = expanding_ ? QSizePolicy::Expanding : QSizePolicy::Preferred;
    const bool directionChanged = body_->direction() != desired;
    const bool policyChanged = editor_->sizePolicy().horizontalPolicy() != horizontal
        || editor_->sizePolicy().verticalPolicy() != QSizePolicy::Fixed;
    const bool changed = directionChanged || editor_->minimumWidth() != minimum
        || editor_->maximumWidth() != maximum || policyChanged;
    if (!changed) return;
    if (directionChanged) body_->setDirection(desired);
    if (editor_->minimumWidth() != minimum) editor_->setMinimumWidth(minimum);
    if (editor_->maximumWidth() != maximum) editor_->setMaximumWidth(maximum);
    if (policyChanged) editor_->setSizePolicy(horizontal, QSizePolicy::Fixed);
    body_->invalidate();
    body_->activate();
    if (directionChanged) updateGeometry();
}
void SettingsRow::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    laidOut_ = true;
    arrange();
}
SettingsActions::SettingsActions(QWidget* parent) : QWidget(parent)
{
    auto* body = new QVBoxLayout(this); body->setContentsMargins(0, 0, 0, 0); body->setSpacing(8);
    message_ = text({}, this); message_->setObjectName(QStringLiteral("_ctlActionMessage")); message_->hide();
    body->addWidget(message_);
    buttons_ = new QHBoxLayout; buttons_->setSpacing(8); buttons_->addStretch(); body->addLayout(buttons_);
}
QString SettingsActions::message() const { return message_->text(); }
void SettingsActions::setMessage(const QString& value) { message_->setText(value); message_->setVisible(!value.isEmpty()); }
bool SettingsActions::canSetPrimary(ElaPushButton* button, bool primary) const
{
    if (!primary) return true;
    for (const auto& other : actions_)
        if (other && other != button && other->property("appUiPrimary").toBool()) return false;
    return true;
}
int SettingsActions::actionCount() const { int count = 0; for (const auto& action : actions_) if (action) ++count; return count; }
bool SettingsActions::insertAction(ElaPushButton* button, int index)
{
    const bool isPrimary = button->property("appUiPrimary").toBool() || button->property("primary").toBool();
    if (!canSetPrimary(button, isPrimary)) return false;
    removeAction(button);
    actions_.removeAll(nullptr);
    const int at = index < 0 ? actions_.size() : qMin(index, int(actions_.size()));
    actions_.insert(at, button); buttons_->insertWidget(at + 1, button);
    button->setProperty("appUiPrimary", isPrimary);
    configureActionButton(button, isPrimary); return true;
}
void SettingsActions::removeAction(ElaPushButton* button) { buttons_->removeWidget(button); actions_.removeAll(button); }
void SettingsActions::setPrimary(ElaPushButton* button, bool primary)
{
    button->setProperty("appUiPrimary", primary);
    button->setProperty("primary", primary);
    configureActionButton(button, primary);
}
}
