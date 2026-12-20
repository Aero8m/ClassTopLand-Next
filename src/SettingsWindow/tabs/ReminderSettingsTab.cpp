#include "ReminderSettingsTab.h"
#include "../../Core/ConfigManager/ConfigManager.h"
#include "../../Ui/UiWidgets.h"

#include "../../Core/Audio/AudioService.h"
#include "../../Core/Audio/SpeechCache.h"
#include <ElaComboBox.h>
#include <QFileDialog>
#include <QFileInfo>
#include <ElaPushButton.h>
#include <ElaLineEdit.h>
#include <ElaSpinBox.h>
#include <QHBoxLayout>
#include <ElaText.h>
#include <ElaToggleSwitch.h>
#include <QScopedValueRollback>
#include <QVBoxLayout>
#include <algorithm>

ReminderSettingsTab::ReminderSettingsTab(QWidget* parent, AudioService* audio) : ElaScrollPage(parent), audio_(audio)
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
    basics->addWidget(text(tr("通过课程条展示文字提醒，收起时会自动展开；关闭课程条后不展示或播放内置提醒。关闭提醒会跳过自动化中的提醒动作，其他动作继续执行。"),
                           this, 12));
    basics->addStretch(1);
    addAudioSettings(layout);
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
        addSoundControls(body, i);
        auto* actions = new QHBoxLayout;
        auto* reset = button(tr("恢复默认文本"), this);
        auto* test = button(tr("测试提醒"), this);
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
            preview(i, true, true, true);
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
    return std::any_of(controls_.begin(), controls_.end(), [](const Controls& c) { return c.pending; }) ||
           std::any_of(pending_.cbegin(), pending_.cend(), [](bool pending) { return pending; });
}

void ReminderSettingsTab::refreshConfig()
{
    QScopedValueRollback<bool> guard(refreshing_, true);
    const auto& c = ConfigManager::instance().config().reminderConfig;
    const auto& a = c.audio;
    engine_->setCurrentIndex(a.edgeEnabled ? 1 : 0);
    edgeVoice_->setCurrentIndex(edgeVoice_->findData(a.edgeVoice));
    for (auto* widget : edgeOptions_) widget->setVisible(a.edgeEnabled);
    for (auto* widget : systemOptions_) widget->setVisible(!a.edgeEnabled);
    refill_->setEnabled(a.edgeEnabled && audio_ && audio_->cache());
    levels_[0]->setValue(a.soundVolume);
    levels_[1]->setValue(a.ttsVolume);
    levels_[2]->setValue(qRound(a.rate * 100));
    levels_[3]->setValue(qRound(a.pitch * 100));
    if (voice_->findData(a.voice) < 0) voice_->addItem(tr("不可用：%1").arg(a.voice), a.voice);
    voice_->setCurrentIndex(voice_->findData(a.voice));
    enable_->setIsToggled(c.enable);
    advance_->setValue(c.advanceMinutes);
    const std::array<bool, 3> enabled{c.classStarted, c.classEnded, c.startingSoon};
    const std::array<QString, 3> values{c.startedText, c.endedText, c.soonText};
    for (int i = 0; i < 3; ++i) {
        auto& ui = controls_[i];
        const auto& t = a.types[i];
        ui.sound->setIsToggled(t.soundEnabled);
        ui.speech->setIsToggled(t.ttsEnabled);
        ui.source->setCurrentIndex(ui.source->findData(t.sound));
        ui.source->setVisible(t.soundEnabled);
        ui.listen->setVisible(t.soundEnabled);
        ui.choose->setVisible(t.soundEnabled && t.sound == QStringLiteral("custom"));
        ui.choose->setText(t.customFile.isEmpty() ? tr("选择文件") :
            (QFileInfo(t.customFile).isFile() ? ui.choose->fontMetrics().elidedText(
                QFileInfo(t.customFile).fileName(), Qt::ElideMiddle, 145) : tr("文件缺失，重新选择")));
        ui.choose->setToolTip(t.customFile);
        ui.script->setVisible(t.ttsEnabled);
        ui.read->setVisible(t.ttsEnabled);
        if (!ui.pending) ui.script->setText(t.ttsText);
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

void ReminderSettingsTab::preview(int index, bool sound, bool speech, bool showText)
{
    const QString value = Reminders::render(texts_[index]->text(), tr("数学"), 1);
    if (value.trimmed().isEmpty()) {
        AppUi::error(this, tr("提醒文本不能为空"));
        return;
    }
    if (showText && !ConfigManager::instance().config().courseBarConfig.enable) {
        AppUi::error(this, tr("请先启用课程条，再测试展示。"));
        return;
    }
    if (showText) emit previewRequested(value);
    auto a = ConfigManager::instance().config().reminderConfig.audio;
    auto& t = a.types[index];
    t.soundEnabled &= sound;
    t.ttsEnabled &= speech;
    const auto script = controls_[index].script->text();
    if (audio_) audio_->reminder({}, a, index, script.trimmed().isEmpty() ? value :
                                 Reminders::render(script, tr("数学"), 1));
}

void ReminderSettingsTab::addAudioSettings(QVBoxLayout* layout)
{
    using namespace AppUi;
    auto* body = section(layout, tr("声音与朗读"));
    auto* engines = new QHBoxLayout;
    engine_ = new ElaComboBox(this);
    engine_->addItems({tr("系统语音"), tr("Edge TTS")});
    edgeVoice_ = new ElaComboBox(this);
    edgeVoice_->addItem(tr("晓晓"), QStringLiteral("zh-CN-XiaoxiaoNeural"));
    edgeVoice_->addItem(tr("晓伊"), QStringLiteral("zh-CN-XiaoyiNeural"));
    edgeVoice_->addItem(tr("云希"), QStringLiteral("zh-CN-YunxiNeural"));
    edgeVoice_->addItem(tr("云健"), QStringLiteral("zh-CN-YunjianNeural"));
    edgeVoice_->addItem(tr("云扬"), QStringLiteral("zh-CN-YunyangNeural"));
    engines->addWidget(text(tr("朗读引擎"), this));
    engines->addWidget(engine_, 1);
    auto* edgeLabel = text(tr("在线音色"), this);
    engines->addWidget(edgeLabel);
    engines->addWidget(edgeVoice_, 1);
    voice_ = new ElaComboBox(this);
    voice_->addItem(tr("系统默认语音"), QStringLiteral(""));
    for (const auto& v : AudioService::voices())
        voice_->addItem(QStringLiteral("%1 (%2)").arg(v.name(), v.locale().name()), v.name());
    voice_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    auto* systemLabel = text(tr("系统语音"), this);
    engines->addWidget(systemLabel);
    engines->addWidget(voice_, 1);
    body->addLayout(engines);
    systemOptions_ = {systemLabel, voice_};
    if (voice_->count() == 1) {
        auto* warning = text(tr("未找到可用语音，请检查系统语音包。"), this, 12);
        systemOptions_.append(warning);
        body->addWidget(warning);
    }
    connect(voice_, &ElaComboBox::currentIndexChanged, this, [this](int) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) {
            c.audio.voice = voice_->currentData().toString();
        })) refreshConfig();
    });
    connect(engine_, &ElaComboBox::currentIndexChanged, this, [this](int i) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) { c.audio.edgeEnabled = i == 1; }))
            refreshConfig();
    });
    connect(edgeVoice_, &ElaComboBox::currentIndexChanged, this, [this](int) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) {
            c.audio.edgeVoice = edgeVoice_->currentData().toString();
        })) refreshConfig();
    });
    auto* notice = text(tr("使用 Edge TTS 时，宿主会将当前档案的提醒文案和已授权插件的朗读内容发给微软。"
                          "课程提醒缺少缓存时立即使用系统语音。"), this, 12);
    body->addWidget(notice);
    cacheStatus_ = text({}, this, 12);
    cacheStatus_->setWordWrap(true);
    body->addWidget(cacheStatus_);
    auto* actions = new QHBoxLayout;
    refill_ = button(tr("立即补全"), this);
    auto* clear = button(tr("清理语音缓存"), this);
    actions->addWidget(refill_);
    actions->addWidget(clear);
    actions->addStretch();
    body->addLayout(actions);
    edgeOptions_ = {edgeLabel, edgeVoice_, notice, cacheStatus_, refill_, clear};
    if (auto* cache = audio_ ? audio_->cache() : nullptr) {
        cacheStatus_->setText(cache->status());
        connect(cache, &SpeechCache::changed, this, [this, cache] { cacheStatus_->setText(cache->status()); });
        connect(refill_, &ElaPushButton::clicked, cache, &SpeechCache::refill);
        connect(clear, &ElaPushButton::clicked, this, [this, cache] {
            if (AppUi::confirm(this, tr("清理所有档案和插件的语音缓存？"),
                               tr("清理后本次运行将暂停自动补全，离线时使用系统语音。"))) cache->clear();
        });
    } else clear->setEnabled(false);
    const QStringList labels{tr("提示音音量"), tr("朗读音量"), tr("语速"), tr("音调")};
    for (int i = 0; i < 4; ++i) {
        auto* row = new QHBoxLayout;
        row->addWidget(text(labels[i], this), 1);
        auto* level = levels_[i] = new ElaSpinBox(this);
        level->setRange(i < 2 ? 0 : -100, 100);
        level->setSingleStep(5);
        level->setSuffix(QStringLiteral("%"));
        level->setKeyboardTracking(false);
        level->setFixedWidth(150);
        row->addWidget(level);
        body->addLayout(row);
        connect(level, &ElaSpinBox::valueChanged, this, [this, i](int value) {
            if (refreshing_) return;
            if (!saveConfig([&](ReminderConfig& c) {
                if (i == 0) c.audio.soundVolume = value;
                if (i == 1) c.audio.ttsVolume = value;
                if (i == 2) c.audio.rate = value / 100.0;
                if (i == 3) c.audio.pitch = value / 100.0;
            })) refreshConfig();
        });
    }
    auto* preview = new QHBoxLayout;
    auto* test = button(tr("试听语音"), this);
    auto* stop = button(tr("停止试听"), this);
    preview->addWidget(test);
    preview->addWidget(stop);
    preview->addStretch();
    body->addLayout(preview);
    body->addWidget(text(tr("三类提醒共用以上设置。语速和音调为 0% 时使用正常值。"), this, 12));
    if (audio_) {
        connect(test, &ElaPushButton::clicked, this, [this] {
            auto a = ConfigManager::instance().config().reminderConfig.audio;
            a.types[0].soundEnabled = false;
            a.types[0].ttsEnabled = true;
            audio_->reminder({}, a, 0, tr("数学课即将开始，请做好上课准备。"));
        });
        connect(stop, &ElaPushButton::clicked, audio_, &AudioService::stopPreview);
        connect(audio_, &AudioService::previewFailed, this, [this](const QString& msg) {
            AppUi::error(this, msg);
        });
    }
}

void ReminderSettingsTab::addSoundControls(QVBoxLayout* body, int i)
{
    using namespace AppUi;
    auto& ui = controls_[i];
    const auto toggle = [&](const QString& label, bool ReminderSound::*field) {
        auto* row = new QHBoxLayout;
        row->addWidget(text(label, this), 1);
        auto* control = new ElaToggleSwitch(this);
        row->addWidget(control);
        body->addLayout(row);
        connect(control, &ElaToggleSwitch::toggled, this, [this, i, field](bool value) {
            if (!refreshing_ && !saveConfig([&](ReminderConfig& c) { c.audio.types[i].*field = value; }))
                refreshConfig();
        });
        return control;
    };
    ui.sound = toggle(tr("提示音"), &ReminderSound::soundEnabled);
    ui.source = new ElaComboBox(this);
    ui.source->addItem(tr("清脆铃声"), QStringLiteral("bell"));
    ui.source->addItem(tr("柔和提示音"), QStringLiteral("soft"));
    ui.source->addItem(tr("双音提示"), QStringLiteral("double"));
    ui.source->addItem(tr("自定义文件"), QStringLiteral("custom"));
    ui.choose = button(tr("选择文件"), this);
    ui.listen = button(tr("试听提示音"), this);
    auto* sounds = new QHBoxLayout;
    sounds->addWidget(ui.source, 1);
    sounds->addWidget(ui.choose);
    sounds->addWidget(ui.listen);
    body->addLayout(sounds);
    connect(ui.source, &ElaComboBox::currentIndexChanged, this, [this, i](int) {
        if (!refreshing_ && !saveConfig([&](ReminderConfig& c) {
            c.audio.types[i].sound = controls_[i].source->currentData().toString();
        })) refreshConfig();
    });
    connect(ui.choose, &ElaPushButton::clicked, this, [this, i] {
        const auto file = QFileDialog::getOpenFileName(this, tr("选择提示音"), {}, tr("音频文件 (*.wav *.mp3)"));
        if (!file.isEmpty() && !saveConfig([&](ReminderConfig& c) { c.audio.types[i].customFile = file; }))
            refreshConfig();
    });
    connect(ui.listen, &ElaPushButton::clicked, this, [this, i] { preview(i, true, false, false); });
    ui.speech = toggle(tr("语音朗读"), &ReminderSound::ttsEnabled);
    ui.script = new ElaLineEdit(this);
    ui.script->setMaxLength(1000);
    ui.script->setPlaceholderText(tr("留空朗读提醒原文，支持 {科目}、{节次}"));
    ui.read = button(tr("试听朗读"), this);
    auto* speech = new QHBoxLayout;
    speech->addWidget(ui.script, 1);
    speech->addWidget(ui.read);
    body->addLayout(speech);
    connect(ui.script, &ElaLineEdit::textEdited, this, [this, i] { controls_[i].pending = true; });
    connect(ui.script, &ElaLineEdit::editingFinished, this, [this, i] {
        auto& item = controls_[i];
        if (refreshing_ || !item.pending) return;
        if (saveConfig([&](ReminderConfig& c) { c.audio.types[i].ttsText = item.script->text(); }))
            item.pending = false;
    });
    connect(ui.read, &ElaPushButton::clicked, this, [this, i] { preview(i, false, true, false); });
}
