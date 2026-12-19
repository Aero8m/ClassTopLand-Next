#pragma once

#include <ElaScrollPage.h>
#include "../../Core/Model/ReminderConfig.h"
#include <array>
#include <functional>

class ElaToggleSwitch;
class ElaSpinBox;
class ElaLineEdit;
class ElaText;
class ElaPushButton;

class ReminderSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit ReminderSettingsTab(QWidget* parent = nullptr);
    bool hasUnsavedInput() const;
signals:
    void previewRequested(const QString& text);
private:
    void refreshConfig();
    bool saveConfig(const std::function<void(ReminderConfig&)>& update);
    void preview(const QString& text);
    ElaToggleSwitch* enable_;
    ElaSpinBox* advance_;
    std::array<ElaToggleSwitch*, 3> switches_{};
    std::array<ElaLineEdit*, 3> texts_{};
    std::array<ElaText*, 3> examples_{};
    std::array<bool, 3> pending_{};
    bool refreshing_ = false;
};
