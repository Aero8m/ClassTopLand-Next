#pragma once

#include "../../Core/Model/ReminderConfig.h"
#include <QJsonArray>
#include <QWidget>
#include <functional>
#include <memory>

namespace AutomationEditor
{
// Inline rule editor used by the automation list/detail page. The editor owns
// only a working copy; persistence and conflict checks stay in the settings tab.
class RuleEditor final : public QWidget
{
public:
    explicit RuleEditor(const QJsonArray& plugins, QWidget* parent = nullptr);
    ~RuleEditor() override;

    void load(const ReminderRule& rule, bool isNew, bool dirty);
    ReminderRule readRule(QString* error = nullptr, QWidget** invalid = nullptr) const;
    bool isDirty() const;
    bool isNew() const;
    bool enabledValue() const;
    void markSaved(const ReminderRule& rule);
    void setDirty(bool dirty);
    void setBackVisible(bool visible);
    void setRunEnabled(bool enabled);
    void setEnabledFromList(bool enabled);
    void showError(const QString& message);
    void clearError();
    void focusName();

    std::function<QString(const ReminderRule&)> onSave;
    std::function<void()> onDiscard;
    std::function<void()> onBack;
    std::function<void()> onRun;
    std::function<void()> onDuplicate;
    std::function<void()> onDelete;
    std::function<void()> onEnabledEdited;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};
} // namespace AutomationEditor
