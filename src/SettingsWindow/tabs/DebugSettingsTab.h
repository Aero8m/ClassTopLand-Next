#pragma once

#include <ElaScrollPage.h>

#include "../../Core/Logger/Logger.h"

#include <QSet>
#include <QString>
#include <cstddef>
#include <deque>
#include <vector>

class ElaCheckBox;
class ElaComboBox;
class ElaLineEdit;
class ElaPlainTextEdit;
class ElaPushButton;
class ElaText;
class QHideEvent;
class QShowEvent;
class QTextCursor;
class QTimer;

class DebugSettingsTab final : public ElaScrollPage
{
    Q_OBJECT
public:
    explicit DebugSettingsTab(QWidget* parent = nullptr);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    void pollLogs(bool forceScrollToBottom = false);
    void rebuildView(bool forceScrollToBottom = false);
    void appendEntriesToView(const std::vector<Logger::Entry>& entries, bool forceScrollToBottom);
    void insertBanner(QTextCursor& cursor) const;
    void appendLine(QTextCursor& cursor, const Logger::Entry& entry);
    void rebuildCategoryCombo();
    void updateStatus();
    void updateActionStates();
    bool matchesFilter(const Logger::Entry& entry) const;
    std::vector<Logger::Entry> filteredEntries() const;
    void copyVisibleLogs();
    void clearLogs();
    void exportLogs();
    QString currentLevelLabel() const;
    QString currentCategoryFilter() const;
    QString currentKeyword() const;

    ElaComboBox* levelCombo_ = nullptr;
    ElaComboBox* categoryCombo_ = nullptr;
    ElaLineEdit* keywordEdit_ = nullptr;
    ElaCheckBox* autoScrollCheck_ = nullptr;
    ElaCheckBox* wordWrapCheck_ = nullptr;
    ElaCheckBox* exportFilteredCheck_ = nullptr;
    ElaText* statusLabel_ = nullptr;
    ElaPlainTextEdit* logView_ = nullptr;
    ElaPushButton* refreshButton_ = nullptr;
    ElaPushButton* copyButton_ = nullptr;
    ElaPushButton* clearButton_ = nullptr;
    ElaPushButton* exportButton_ = nullptr;
    QTimer* pollTimer_ = nullptr;

    std::deque<Logger::Entry> entries_;
    QString startupBanner_;
    QSet<QString> categories_;
    quint64 lastSequence_ = 0;
    quint64 lastGeneration_ = 0;
    std::size_t droppedCount_ = 0;
    std::size_t visibleCount_ = 0;
    bool initialized_ = false;
    bool viewDirty_ = false;
};
