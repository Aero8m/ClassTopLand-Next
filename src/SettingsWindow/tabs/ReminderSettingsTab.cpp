#include "ReminderSettingsTab.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Ui/UiWidgets.h"

#include <ElaPushButton.h>
#include <ElaLineEdit.h>
#include <ElaSpinBox.h>
#include <QHBoxLayout>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <QScopedValueRollback>
#include <QVBoxLayout>
#include <algorithm>

ReminderSettingsTab::ReminderSettingsTab(QWidget* parent) : ElaScrollPage(parent)
{
    using namespace AppUi;
    setObjectName(QStringLiteral("reminderSettingsTab"));
    auto* layout = page(this, tr("提醒"), 24);
    auto* basics = section(layout, tr("通用提醒"));
    auto* top = new QHBoxLayout;
    top->addWidget(text(tr("启用提醒"), this), 1);
    enable_ = new ElaToggleSwitch(this);
    enable_->setObjectName(QStringLiteral("reminderEnable"));
    top->addWidget(enable_);
    basics->addLayout(top);
    basics->addWidget(text(tr("通过课程条展示文字提醒，收起时会自动展开；关闭课程条后不展示。关闭提醒会跳过自动化中的提醒动作，其他动作继续执行。"),
                           this, 12));
    basics->addStretch(1);
    const QStringList titles{tr("上课提醒"), tr("下课提醒"), tr("课前提醒")};
    const ReminderConfig defaults;
    const std::array<QString ReminderConfig::*, 3> fields{&ReminderConfig::startedText, &ReminderConfig::endedText,
                                                         &ReminderConfig::soonText};
    const std::array<bool ReminderConfig::*, 3> toggles{&ReminderConfig::classStarted, &ReminderConfig::classEnded,
                                                        &ReminderConfig::startingSoon};
    for (int i = 0; i < 3; ++i) {
        auto* body = section(layout, titles[i]);
        auto* row = new QHBoxLayout;
        row->addWidget(text(tr("启用"), this), 1);
        switches_[i] = new ElaToggleSwitch(this);
        switches_[i]->setObjectName(QStringLiteral("reminderType%1").arg(i));
        row->addWidget(switches_[i]);
        body->addLayout(row);
        if (i == 2) {
            auto* advanceRow = new QHBoxLayout;
            advanceRow->addWidget(text(tr("提前时间"), this), 1);
            advance_ = new ElaSpinBox(this);
            advance_->setRange(1, 1439);
            advance_->setSuffix(tr(" 分钟"));
            advance_->setKeyboardTracking(false);
            advance_->setFixedWidth(150);
            advance_->setObjectName(QStringLiteral("reminderAdvanceMinutes"));
            advanceRow->addWidget(advance_);
            body->addLayout(advanceRow);
        }
        texts_[i] = new ElaLineEdit(this);
        texts_[i]->setObjectName(QStringLiteral("reminderText%1").arg(i));
        texts_[i]->setAccessibleName(titles[i] + tr("文本"));
        body->addWidget(texts_[i]);
        body->addWidget(text(tr("可用占位符：{科目}、{节次}；也可填写固定文字。结束编辑后保存。"), this, 12));
        examples_[i] = text({}, this, 12);
        body->addWidget(examples_[i]);
        auto* actions = new QHBoxLayout;
        auto* reset = button(tr("恢复默认文本"), this);
        auto* test = button(tr("测试展示"), this);
        actions->addWidget(reset);
        actions->addWidget(test);
        actions->addStretch();
        body->addLayout(actions);
        body->addStretch(1);
        connect(switches_[i], &ElaToggleSwitch::toggled, this, [this, i, toggles](bool checked) {
            if (!refreshing_ && !saveConfig([&](ReminderConfig& c) { c.*toggles[i] = checked; })) refreshConfig();
        });
        connect(texts_[i], &ElaLineEdit::textEdited, this, [this, i] { pending_[i] = true; });
        connect(texts_[i], &ElaLineEdit::textChanged, this, [this, i](const QString& value) {
            examples_[i]->setText(tr("示例：%1").arg(Reminders::render(value, tr("数学"), 1)));
        });
        const auto saveText = [this, i, fields] {
            if (refreshing_ || !pending_[i]) return;
            const QString value = texts_[i]->text();
            if (saveConfig([&](ReminderConfig& c) { c.*fields[i] = value; })) pending_[i] = false;
        };
        connect(texts_[i], &ElaLineEdit::editingFinished, this, saveText);
        connect(reset, &ElaPushButton::clicked, this, [this, i, fields, defaults, saveText] {
            pending_[i] = true;
            texts_[i]->setText(defaults.*fields[i]);
            saveText();
        });
        connect(test, &ElaPushButton::clicked, this, [this, i] {
            preview(Reminders::render(texts_[i]->text(), tr("数学"), 1));
        });
    }
    layout->addStretch(1);
    connect(enable_, &ElaToggleSwitch::toggled, this, [this](bool checked) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) { c.enable = checked; })) refreshConfig();
    });
    connect(advance_, &ElaSpinBox::valueChanged, this, [this](int value) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) { c.advanceMinutes = value; })) refreshConfig();
    });
    connect(&ConfigManager::instance(), &ConfigManager::committed, this, &ReminderSettingsTab::refreshConfig);
    refreshConfig();
}

bool ReminderSettingsTab::hasUnsavedInput() const
{
    return std::any_of(pending_.cbegin(), pending_.cend(), [](bool pending) { return pending; });
}

void ReminderSettingsTab::refreshConfig()
{
    QScopedValueRollback<bool> guard(refreshing_, true);
    const auto& c = ConfigManager::instance().config().reminderConfig;
    enable_->setIsToggled(c.enable);
    advance_->setValue(c.advanceMinutes);
    const std::array<bool, 3> enabled{c.classStarted, c.classEnded, c.startingSoon};
    const std::array<QString, 3> values{c.startedText, c.endedText, c.soonText};
    for (int i = 0; i < 3; ++i) {
        switches_[i]->setIsToggled(enabled[i]);
        if (!pending_[i]) texts_[i]->setText(values[i]);
    }
}

bool ReminderSettingsTab::saveConfig(const std::function<void(ReminderConfig&)>& update)
{
    auto candidate = ConfigManager::instance().config();
    update(candidate.reminderConfig);
    QString error;
    if (ConfigManager::instance().commit(candidate, &error)) return true;
    AppUi::error(this, tr("提醒设置保存失败，原设置继续生效：%1").arg(error));
    return false;
}

void ReminderSettingsTab::preview(const QString& value)
{
    if (value.trimmed().isEmpty()) {
        AppUi::error(this, tr("提醒文本不能为空"));
        return;
    }
    if (!ConfigManager::instance().config().courseBarConfig.enable) {
        AppUi::error(this, tr("请先启用课程条，再测试展示。"));
        return;
    }
    emit previewRequested(value);
}
