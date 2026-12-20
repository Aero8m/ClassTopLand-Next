#pragma once

#include <ElaScrollPage.h>
#include <QList>
#include "../../Core/Model/ReminderConfig.h"
#include <array>
#include <functional>

class QVBoxLayout;
class AudioService;
class ElaComboBox;
class ElaToggleSwitch;
class ElaSpinBox;
class ElaLineEdit;
class ElaText;
class ElaPushButton;

class ReminderSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit ReminderSettingsTab(QWidget* parent = nullptr, AudioService* audio = nullptr);
    bool hasUnsavedInput() const;
signals:
    void previewRequested(const QString& text);
private:
    void refreshConfig();
    bool saveConfig(const std::function<void(ReminderConfig&)>& update);
    void preview(int index, bool sound, bool speech, bool showText);
    void addAudioSettings(QVBoxLayout* layout);
    void addSoundControls(QVBoxLayout* body, int index);
    AudioService* audio_;
    ElaComboBox* voice_;
    ElaComboBox* engine_;
    ElaComboBox* edgeVoice_;
    QList<QWidget*> edgeOptions_;
    QList<QWidget*> systemOptions_;
    ElaText* cacheStatus_;
    ElaPushButton* refill_;
    std::array<ElaSpinBox*, 4> levels_{};
    struct Controls {
        ElaToggleSwitch *sound, *speech;
        ElaComboBox* source;
        ElaPushButton *choose, *listen, *read;
        ElaLineEdit* script;
        bool pending = false;
    };
    std::array<Controls, 3> controls_{};
    ElaToggleSwitch* enable_;
    ElaSpinBox* advance_;
    std::array<ElaToggleSwitch*, 3> switches_{};
    std::array<ElaLineEdit*, 3> texts_{};
    std::array<ElaText*, 3> examples_{};
    std::array<bool, 3> pending_{};
    bool refreshing_ = false;
};
