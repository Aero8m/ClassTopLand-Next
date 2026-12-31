#include "DebugSettingsTab.h"

#include "BuildInfo.h"
#include "../../Core/CloudSync/CloudOperations.h"
#include "../../Core/ThemeManager/ThemeManager.h"
#include "../../Core/Update/UpdateService.h"
#include "../../Ui/SettingsLayout.h"
#include "../../Ui/UiWidgets.h"
#include "../../Utils/UiAccess/UiAccess.h"

#include <ElaCheckBox.h>
#include <ElaComboBox.h>
#include <ElaFlowLayout.h>
#include <ElaLineEdit.h>
#include <ElaMessageBar.h>
#include <ElaPlainTextEdit.h>
#include <ElaPushButton.h>
#include <ElaScrollPageArea.h>
#include <ElaText.h>
#include <ElaTheme.h>

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QHideEvent>
#include <QSaveFile>
#include <QScrollBar>
#include <QShowEvent>
#include <QSignalBlocker>
#include <QSysInfo>
#include <QTextCharFormat>
#include <QTextCursor>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QWidget>
#include <algorithm>

namespace {
constexpr int PollIntervalMs = 500;
constexpr int LogViewMinHeight = 260;

QString uiAccessStatusText()
{
    if (!UiAccess::supported()) return DebugSettingsTab::tr("不支持");
    return UiAccess::enabled() ? DebugSettingsTab::tr("已启用") : DebugSettingsTab::tr("未启用");
}

QString buildSummaryText()
{
    const int build = UpdateService::currentBuild();
    const QString buildId = CloudOperations::buildId();
    if (build > 0) return QStringLiteral("#%1 (%2)").arg(build).arg(buildId);
    return buildId == QStringLiteral("local") ? QStringLiteral("local")
                                              : QStringLiteral("local (%1)").arg(buildId);
}

QString environmentSummaryText()
{
    return DebugSettingsTab::tr("构建 %1 · Qt %2 · %3 (%4) · 增强置顶：%5")
        .arg(buildSummaryText(),
             QString::fromLatin1(qVersion()),
             QSysInfo::prettyProductName(),
             QSysInfo::currentCpuArchitecture(),
             uiAccessStatusText());
}

QColor levelColor(Logger::Level level, ElaThemeType::ThemeMode mode)
{
    const bool dark = mode == ElaThemeType::Dark;
    // Match Logger.cpp ANSI console colors: Debug=cyan, Info=green, Warning=yellow, Error/Fatal=red.
    switch (level) {
    case Logger::Level::Debug:
        return dark ? QColor(0x2B, 0xC4, 0xDB) : QColor(0x00, 0x83, 0x8F);
    case Logger::Level::Info:
        return dark ? QColor(0x3F, 0xC8, 0x6F) : QColor(0x10, 0x7C, 0x10);
    case Logger::Level::Warning:
        return dark ? QColor(0xE5, 0xC0, 0x39) : QColor(0x9A, 0x67, 0x00);
    case Logger::Level::Error:
        return dark ? QColor(0xF1, 0x4C, 0x4C) : QColor(0xC4, 0x2B, 0x1C);
    case Logger::Level::Fatal:
        return dark ? QColor(0xFF, 0x6B, 0x6B) : QColor(0xA4, 0x26, 0x2C);
    }
    return ElaThemeColor(mode, BasicText);
}

QTextCharFormat levelFormat(Logger::Level level, ElaThemeType::ThemeMode mode)
{
    QTextCharFormat format;
    format.setForeground(levelColor(level, mode));
    format.setFontWeight(level == Logger::Level::Fatal ? QFont::Bold : QFont::Normal);
    return format;
}

QString buildExportContent(const QString& startupBanner,
                           const std::vector<Logger::Entry>& entries,
                           std::size_t totalCount,
                           std::size_t droppedCount,
                           bool filteredOnly,
                           const QString& levelLabel,
                           const QString& categoryLabel,
                           const QString& keyword)
{
    QString out;
    out.reserve(startupBanner.size() + static_cast<qsizetype>(entries.size()) * 128 + 512);
    out += QStringLiteral("# ClassTopLand Next Diagnostic Log\n");
    out += QStringLiteral("# Exported (UTC): %1\n")
               .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    out += QStringLiteral("# Build: %1 commit=%2 type=%3 built_at=%4\n")
               .arg(buildSummaryText(),
                    QString::fromLatin1(CTX_BUILD_COMMIT),
                    QString::fromLatin1(CTX_BUILD_TYPE),
                    QString::fromLatin1(CTX_BUILD_TIME));
    out += QStringLiteral("# Qt: %1\n").arg(QString::fromLatin1(qVersion()));
    out += QStringLiteral("# OS: %1 (%2)\n")
               .arg(QSysInfo::prettyProductName(), QSysInfo::currentCpuArchitecture());
    out += QStringLiteral("# UIAccess: %1\n").arg(uiAccessStatusText());
    out += QStringLiteral("# Exported Entries: %1 / Buffered: %2 (Dropped: %3)\n")
               .arg(entries.size())
               .arg(totalCount)
               .arg(droppedCount);
    out += QStringLiteral("# Scope: %1\n")
               .arg(filteredOnly ? QStringLiteral("filtered") : QStringLiteral("all"));
    if (filteredOnly) {
        out += QStringLiteral("# Filter: level=%1 | category=%2 | keyword=%3\n")
                   .arg(levelLabel,
                        categoryLabel.isEmpty() ? QStringLiteral("*") : categoryLabel,
                        keyword);
    }
    out += QStringLiteral("# ---\n");
    if (!startupBanner.isEmpty()) {
        out += startupBanner;
        if (!startupBanner.endsWith(QLatin1Char('\n')))
            out += QLatin1Char('\n');
    }
    for (const Logger::Entry& entry : entries) {
        out += entry.formattedLine;
        out += QLatin1Char('\n');
    }
    return out;
}

bool writeUtf8Atomically(const QString& path, const QString& content, QString* error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = file.errorString();
        return false;
    }
    const QByteArray utf8 = content.toUtf8();
    if (file.write(utf8) != utf8.size()) {
        if (error) *error = file.errorString();
        file.cancelWriting();
        return false;
    }
    if (!file.commit()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

void showExportCompleteDialog(QWidget* parent, const QString& path)
{
    auto* dialog = new AppUi::FormDialog(parent, DebugSettingsTab::tr("导出完成"), DebugSettingsTab::tr("打开文件夹"));
    dialog->message(QDir::toNativeSeparators(path));
    if (AppUi::run(dialog)) {
        const QFileInfo info(path);
        QDesktopServices::openUrl(QUrl::fromLocalFile(info.isDir() ? path : info.absolutePath()));
    }
}
} // namespace

DebugSettingsTab::DebugSettingsTab(QWidget* parent)
    : ElaScrollPage(parent), startupBanner_(Logger::instance().startupBanner())
{
    using namespace AppUi;
    setObjectName(QStringLiteral("debugSettingsTab"));
    auto* layout = page(this, tr("调试"));
    layout->setSpacing(12);

    auto* envLabel = caption(environmentSummaryText(), this);
    envLabel->setObjectName(QStringLiteral("debugEnvironmentSummary"));
    envLabel->setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard);
    layout->addWidget(envLabel);

    auto* logsSection = new SettingsSection(this);
    logsSection->setTitle(tr("运行日志"));
    logsSection->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    if (auto* cardSurface = logsSection->findChild<ElaScrollPageArea*>(QStringLiteral("_ctlCardSurface"))) {
        cardSurface->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    }
    auto* logsBody = logsSection->bodyLayout();
    logsBody->setSizeConstraint(QLayout::SetDefaultConstraint);
    layout->addWidget(logsSection, 1);

    auto* filterLayout = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    filterLayout->setIsAnimation(false);

    levelCombo_ = new ElaComboBox(logsSection);
    levelCombo_->setObjectName(QStringLiteral("debugLogLevelFilter"));
    levelCombo_->setAccessibleName(tr("日志级别筛选"));
    levelCombo_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    levelCombo_->setMinimumWidth(128);
    levelCombo_->addItem(tr("全部级别"), -1);
    levelCombo_->addItem(QStringLiteral("DEBUG+"), static_cast<int>(Logger::Level::Debug));
    levelCombo_->addItem(QStringLiteral("INFO+"), static_cast<int>(Logger::Level::Info));
    levelCombo_->addItem(QStringLiteral("WARNING+"), static_cast<int>(Logger::Level::Warning));
    levelCombo_->addItem(QStringLiteral("ERROR+"), static_cast<int>(Logger::Level::Error));
    levelCombo_->addItem(QStringLiteral("FATAL"), static_cast<int>(Logger::Level::Fatal));
    filterLayout->addWidget(levelCombo_);

    categoryCombo_ = new ElaComboBox(logsSection);
    categoryCombo_->setObjectName(QStringLiteral("debugLogCategoryFilter"));
    categoryCombo_->setAccessibleName(tr("日志分类筛选"));
    categoryCombo_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    categoryCombo_->setMinimumWidth(160);
    categoryCombo_->addItem(tr("全部分类"), QString());
    filterLayout->addWidget(categoryCombo_);

    keywordEdit_ = new ElaLineEdit(logsSection);
    keywordEdit_->setObjectName(QStringLiteral("debugLogKeywordFilter"));
    keywordEdit_->setAccessibleName(tr("搜索日志"));
    keywordEdit_->setFixedHeight(ElaWidgetToolsSize::DefaultControlHeight);
    keywordEdit_->setMinimumWidth(220);
    keywordEdit_->setClearButtonEnabled(true);
    keywordEdit_->setPlaceholderText(tr("搜索日志内容或分类…"));
    filterLayout->addWidget(keywordEdit_);

    logsBody->addLayout(filterLayout);

    auto* optionsLayout = new ElaFlowLayout(0, 14, 6);
    optionsLayout->setIsAnimation(false);

    autoScrollCheck_ = new ElaCheckBox(tr("自动滚动"), logsSection);
    autoScrollCheck_->setObjectName(QStringLiteral("debugLogAutoScroll"));
    autoScrollCheck_->setChecked(true);
    optionsLayout->addWidget(autoScrollCheck_);

    wordWrapCheck_ = new ElaCheckBox(tr("自动换行"), logsSection);
    wordWrapCheck_->setObjectName(QStringLiteral("debugLogWordWrap"));
    wordWrapCheck_->setChecked(false);
    optionsLayout->addWidget(wordWrapCheck_);

    statusLabel_ = caption({}, logsSection);
    statusLabel_->setObjectName(QStringLiteral("debugLogStatus"));
    statusLabel_->setWordWrap(false);
    optionsLayout->addWidget(statusLabel_);

    logsBody->addLayout(optionsLayout);

    logView_ = new ElaPlainTextEdit(logsSection);
    logView_->setObjectName(QStringLiteral("debugLogView"));
    logView_->setAccessibleName(tr("运行日志内容"));
    logView_->setReadOnly(true);
    logView_->setLineWrapMode(QPlainTextEdit::NoWrap);
    logView_->setMinimumHeight(LogViewMinHeight);
    logView_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    QFont monoFont = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    monoFont.setPixelSize(Metrics::CaptionTextSize);
    logView_->setFont(monoFont);
    logView_->setPlaceholderText(tr("暂无日志记录"));
    enableTouchScrolling(logView_, Qt::Horizontal | Qt::Vertical);
    logsBody->addWidget(logView_, 1);

    auto* actionsLayout = new ElaFlowLayout(0, Metrics::ActionSpacing, Metrics::ActionSpacing);
    actionsLayout->setIsAnimation(false);

    refreshButton_ = button(tr("刷新"), logsSection);
    refreshButton_->setObjectName(QStringLiteral("debugLogRefreshButton"));
    actionsLayout->addWidget(refreshButton_);

    copyButton_ = button(tr("复制可见日志"), logsSection);
    copyButton_->setObjectName(QStringLiteral("debugLogCopyButton"));
    actionsLayout->addWidget(copyButton_);

    clearButton_ = button(tr("清空日志"), logsSection);
    clearButton_->setObjectName(QStringLiteral("debugLogClearButton"));
    actionsLayout->addWidget(clearButton_);

    exportFilteredCheck_ = new ElaCheckBox(tr("仅导出当前筛选结果"), logsSection);
    exportFilteredCheck_->setObjectName(QStringLiteral("debugLogExportFiltered"));
    exportFilteredCheck_->setChecked(false);
    actionsLayout->addWidget(exportFilteredCheck_);

    exportButton_ = button(tr("导出日志"), logsSection, true);
    exportButton_->setObjectName(QStringLiteral("debugLogExportButton"));
    actionsLayout->addWidget(exportButton_);

    logsBody->addLayout(actionsLayout);

    auto* privacyNote = caption(
        tr("运行日志采用 UTC 时间戳，仅保留当前会话最近 %1 条（上限 4 MiB）。反馈问题前，请检查导出的日志中是否包含本机路径等敏感内容。")
            .arg(Logger::DefaultMaxBufferedEntries),
        this);
    layout->addWidget(privacyNote);

    pollTimer_ = new QTimer(this);
    pollTimer_->setInterval(PollIntervalMs);
    connect(pollTimer_, &QTimer::timeout, this, [this] { pollLogs(); });

    connect(levelCombo_, &ElaComboBox::currentIndexChanged, this, [this] { rebuildView(); });
    connect(categoryCombo_, &ElaComboBox::currentIndexChanged, this, [this] { rebuildView(); });
    connect(keywordEdit_, &QLineEdit::textChanged, this, [this] { rebuildView(); });
    connect(autoScrollCheck_, &ElaCheckBox::toggled, this, [this](bool checked) {
        if (checked && logView_) {
            auto* bar = logView_->verticalScrollBar();
            bar->setValue(bar->maximum());
        }
    });
    connect(wordWrapCheck_, &ElaCheckBox::toggled, this, [this](bool checked) {
        logView_->setLineWrapMode(checked ? QPlainTextEdit::WidgetWidth : QPlainTextEdit::NoWrap);
    });
    connect(exportFilteredCheck_, &ElaCheckBox::toggled, this, [this] { updateActionStates(); });
    connect(refreshButton_, &ElaPushButton::clicked, this, [this] { pollLogs(); });
    connect(copyButton_, &ElaPushButton::clicked, this, &DebugSettingsTab::copyVisibleLogs);
    connect(clearButton_, &ElaPushButton::clicked, this, &DebugSettingsTab::clearLogs);
    connect(exportButton_, &ElaPushButton::clicked, this, &DebugSettingsTab::exportLogs);

    const auto onThemeChanged = [this] {
        if (isVisible()) rebuildView();
        else viewDirty_ = true;
    };
    connect(eTheme, &ElaTheme::themeModeChanged, this, onThemeChanged);
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, onThemeChanged);

    updateStatus();
    updateActionStates();
}

void DebugSettingsTab::showEvent(QShowEvent* event)
{
    ElaScrollPage::showEvent(event);
    pollLogs(!initialized_);
    if (pollTimer_ && !pollTimer_->isActive())
        pollTimer_->start();
}

void DebugSettingsTab::hideEvent(QHideEvent* event)
{
    if (pollTimer_ && pollTimer_->isActive())
        pollTimer_->stop();
    ElaScrollPage::hideEvent(event);
}

void DebugSettingsTab::pollLogs(bool forceScrollToBottom)
{
    const bool firstLoad = !initialized_;
    const Logger::Snapshot snapshot = Logger::instance().entriesSince(
        initialized_ ? lastSequence_ : 0,
        initialized_ ? lastGeneration_ : 0);

    const bool generationChanged = initialized_ && snapshot.generation != lastGeneration_;
    const bool fullReset = firstLoad || generationChanged || snapshot.truncated;
    lastSequence_ = snapshot.lastSequence;
    lastGeneration_ = snapshot.generation;
    droppedCount_ = snapshot.droppedCount;
    initialized_ = true;

    bool categoriesChanged = false;
    bool entriesTrimmed = false;

    if (fullReset) {
        entries_.clear();
        categories_.clear();
        for (const Logger::Entry& entry : snapshot.entries) {
            categories_.insert(entry.category);
            entries_.push_back(entry);
        }
        categoriesChanged = true;
        if (generationChanged) {
            const QSignalBlocker blocker(categoryCombo_);
            categoryCombo_->clear();
            categoryCombo_->addItem(tr("全部分类"), QString());
            categoryCombo_->setCurrentIndex(0);
        }
        rebuildCategoryCombo();
        rebuildView(forceScrollToBottom || firstLoad);
        return;
    }

    if (snapshot.entries.empty() && entries_.size() <= snapshot.totalCount) {
        if (viewDirty_) rebuildView(forceScrollToBottom);
        else {
            updateStatus();
            updateActionStates();
        }
        return;
    }

    for (const Logger::Entry& entry : snapshot.entries) {
        if (!categories_.contains(entry.category)) {
            categories_.insert(entry.category);
            categoriesChanged = true;
        }
        entries_.push_back(entry);
    }

    while (entries_.size() > snapshot.totalCount) {
        entries_.pop_front();
        entriesTrimmed = true;
    }

    if (categoriesChanged)
        rebuildCategoryCombo();

    if (viewDirty_ || entriesTrimmed) {
        rebuildView(forceScrollToBottom);
    } else {
        appendEntriesToView(snapshot.entries, forceScrollToBottom);
    }
}

void DebugSettingsTab::rebuildCategoryCombo()
{
    const QString previous = currentCategoryFilter();
    QStringList sorted = categories_.values();
    sorted.sort(Qt::CaseInsensitive);

    const QSignalBlocker blocker(categoryCombo_);
    categoryCombo_->clear();
    categoryCombo_->addItem(tr("全部分类"), QString());
    int restoreIndex = 0;
    for (int i = 0; i < sorted.size(); ++i) {
        categoryCombo_->addItem(sorted.at(i), sorted.at(i));
        if (!previous.isEmpty() && sorted.at(i) == previous)
            restoreIndex = i + 1;
    }
    categoryCombo_->setCurrentIndex(restoreIndex);
}

void DebugSettingsTab::insertBanner(QTextCursor& cursor) const
{
    QString banner = startupBanner_;
    while (banner.endsWith(QLatin1Char('\n')) || banner.endsWith(QLatin1Char('\r')))
        banner.chop(1);
    if (banner.isEmpty()) return;
    cursor.setCharFormat(levelFormat(Logger::Level::Debug, eTheme->getThemeMode()));
    cursor.insertText(banner);
}

void DebugSettingsTab::appendLine(QTextCursor& cursor, const Logger::Entry& entry)
{
    if (!cursor.atStart())
        cursor.insertBlock();
    cursor.setCharFormat(levelFormat(entry.level, eTheme->getThemeMode()));
    cursor.insertText(entry.formattedLine);
}

void DebugSettingsTab::rebuildView(bool forceScrollToBottom)
{
    viewDirty_ = false;
    auto* bar = logView_->verticalScrollBar();
    const bool wasAtBottom = bar->value() >= bar->maximum() - 4;
    const int previousScroll = bar->value();

    logView_->setUpdatesEnabled(false);
    logView_->clear();

    QTextCursor cursor(logView_->document());
    cursor.beginEditBlock();
    insertBanner(cursor);
    std::size_t shown = 0;
    for (const Logger::Entry& entry : entries_) {
        if (!matchesFilter(entry)) continue;
        appendLine(cursor, entry);
        ++shown;
    }
    cursor.endEditBlock();
    visibleCount_ = shown;

    logView_->setPlaceholderText(entries_.empty() ? tr("暂无日志记录") : tr("当前筛选条件下暂无匹配的日志记录"));
    logView_->setUpdatesEnabled(true);

    if (forceScrollToBottom || (autoScrollCheck_->isChecked() && wasAtBottom))
        bar->setValue(bar->maximum());
    else
        bar->setValue(qMin(previousScroll, bar->maximum()));

    updateStatus();
    updateActionStates();
}

void DebugSettingsTab::appendEntriesToView(const std::vector<Logger::Entry>& entries, bool forceScrollToBottom)
{
    auto* bar = logView_->verticalScrollBar();
    const bool wasAtBottom = bar->value() >= bar->maximum() - 4;
    const int previousScroll = bar->value();

    std::size_t added = 0;
    QTextCursor cursor(logView_->document());
    cursor.movePosition(QTextCursor::End);
    cursor.beginEditBlock();
    for (const Logger::Entry& entry : entries) {
        if (!matchesFilter(entry)) continue;
        appendLine(cursor, entry);
        ++added;
    }
    cursor.endEditBlock();
    visibleCount_ += added;

    logView_->setPlaceholderText(entries_.empty() ? tr("暂无日志记录") : tr("当前筛选条件下暂无匹配的日志记录"));
    if (added > 0 && (forceScrollToBottom || (autoScrollCheck_->isChecked() && wasAtBottom)))
        bar->setValue(bar->maximum());
    else if (added > 0 && !wasAtBottom)
        bar->setValue(qMin(previousScroll, bar->maximum()));

    updateStatus();
    updateActionStates();
}

void DebugSettingsTab::updateStatus()
{
    QString status = tr("显示 %1 / %2 条").arg(visibleCount_).arg(entries_.size());
    if (droppedCount_ > 0)
        status += tr(" · 已丢弃更早 %1 条").arg(droppedCount_);
    statusLabel_->setText(status);
}

void DebugSettingsTab::updateActionStates()
{
    copyButton_->setEnabled(visibleCount_ > 0);
    clearButton_->setEnabled(!entries_.empty());
    exportButton_->setEnabled(exportFilteredCheck_->isChecked() ? visibleCount_ > 0 : !entries_.empty());
}

bool DebugSettingsTab::matchesFilter(const Logger::Entry& entry) const
{
    const int minLevel = levelCombo_->currentData().toInt();
    if (minLevel >= 0 && static_cast<int>(entry.level) < minLevel)
        return false;
    const QString category = currentCategoryFilter();
    if (!category.isEmpty() && entry.category != category)
        return false;
    const QString keyword = currentKeyword();
    if (!keyword.isEmpty() &&
        !entry.category.contains(keyword, Qt::CaseInsensitive) &&
        !entry.message.contains(keyword, Qt::CaseInsensitive))
        return false;
    return true;
}

std::vector<Logger::Entry> DebugSettingsTab::filteredEntries() const
{
    std::vector<Logger::Entry> result;
    result.reserve(visibleCount_);
    for (const Logger::Entry& entry : entries_) {
        if (matchesFilter(entry))
            result.push_back(entry);
    }
    return result;
}

void DebugSettingsTab::copyVisibleLogs()
{
    const QString text = logView_->toPlainText();
    if (text.isEmpty()) return;
    if (auto* clipboard = QApplication::clipboard())
        clipboard->setText(text);
    ElaMessageBar::success(ElaMessageBarType::TopRight, tr("已复制"),
                           tr("已复制 %1 条可见日志到剪贴板。").arg(visibleCount_), 3000, window());
}

void DebugSettingsTab::clearLogs()
{
    Logger::instance().clearEntries();
    pollLogs(true);
    ElaMessageBar::information(ElaMessageBarType::TopRight, tr("已清空"),
                               tr("已清空当前会话的内存日志缓冲。"), 3000, window());
}

void DebugSettingsTab::exportLogs()
{
    const bool filteredOnly = exportFilteredCheck_->isChecked();
    const QString defaultName = QStringLiteral("ClassTopLand-Next_%1.log")
                                    .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HHmmss")));
    QString selectedFilter;
    QString path = QFileDialog::getSaveFileName(
        this,
        tr("导出运行日志"),
        defaultName,
        tr("日志文件 (*.log);;文本文件 (*.txt);;所有文件 (*.*)"),
        &selectedFilter);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) {
        if (selectedFilter.contains(QStringLiteral("*.txt")))
            path += QStringLiteral(".txt");
        else if (selectedFilter.contains(QStringLiteral("*.log")))
            path += QStringLiteral(".log");
    }

    // Refresh once right before saving so the export includes logs emitted while picking the path.
    pollLogs();
    const std::vector<Logger::Entry> toExport = filteredOnly
        ? filteredEntries()
        : std::vector<Logger::Entry>(entries_.cbegin(), entries_.cend());
    const QString content = buildExportContent(
        startupBanner_, toExport, entries_.size(), droppedCount_, filteredOnly,
        currentLevelLabel(), currentCategoryFilter(), currentKeyword());

    QString error;
    if (!writeUtf8Atomically(path, content, &error)) {
        AppUi::error(this, tr("导出日志失败：%1").arg(error));
        return;
    }
    showExportCompleteDialog(this, path);
}

QString DebugSettingsTab::currentLevelLabel() const
{
    return levelCombo_->currentText();
}

QString DebugSettingsTab::currentCategoryFilter() const
{
    return categoryCombo_->currentData().toString();
}

QString DebugSettingsTab::currentKeyword() const
{
    return keywordEdit_->text().trimmed();
}
