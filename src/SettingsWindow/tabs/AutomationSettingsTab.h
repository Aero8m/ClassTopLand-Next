#pragma once

#include "../../Core/Model/ReminderConfig.h"
#include <QHash>
#include <QJsonArray>
#include <QWidget>

class AutomationService;
class ElaPushButton;
class ElaScrollArea;
class ElaText;
class ElaToggleSwitch;
class QVBoxLayout;
class QResizeEvent;

namespace AutomationEditor
{
class RuleEditor;
}

class AutomationSettingsTab final : public QWidget
{
public:
    AutomationSettingsTab(AutomationService* service, QWidget* parent);
    bool hasUnsavedInput() const;

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    void buildUi();
    void ensureEditor();
    void rebuildList();
    void refreshFromProfile();
    bool leaveEditor();
    void openRule(const QString& id);
    void addRule();
    void discardCurrent();
    QString saveCurrent(const ReminderRule& value);
    void deleteCurrent();
    void duplicateCurrent();
    void runCurrent();
    void toggleRule(const QString& id, bool enabled);
    void toggleNewDraft(bool enabled);
    void showError(const QString& message);
    void setEditorVisible(bool visible);
    void updateResponsive();
    bool wideLayout() const;
    const ReminderRule* selectedSavedRule() const;
    void rememberEditor(const ReminderRule& rule);
    void syncRunButton();

    AutomationService* service_ = nullptr;
    QJsonArray plugins_;
    QString selectedId_;
    QString editingProfilePath_;
    ReminderRule editingOriginal_;
    bool newDraft_ = false;
    bool detailVisible_ = false;
    bool wide_ = false;
    bool rebuilding_ = false;

    ElaText* profile_ = nullptr;
    ElaText* status_ = nullptr;
    QWidget* listPane_ = nullptr;
    QWidget* divider_ = nullptr;
    QWidget* detailPane_ = nullptr;
    ElaText* count_ = nullptr;
    ElaPushButton* add_ = nullptr;
    ElaScrollArea* listScroll_ = nullptr;
    QWidget* rowsHost_ = nullptr;
    QVBoxLayout* rowsLayout_ = nullptr;
    QVBoxLayout* detailLayout_ = nullptr;
    ElaText* placeholder_ = nullptr;
    QWidget* editorHost_ = nullptr;
    AutomationEditor::RuleEditor* editor_ = nullptr;
    QHash<QString, ElaToggleSwitch*> rowToggles_;
};
