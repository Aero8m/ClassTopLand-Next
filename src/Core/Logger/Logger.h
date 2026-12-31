#ifndef CLASSTOPLAND_NEXT_LOGGER_H
#define CLASSTOPLAND_NEXT_LOGGER_H

#include <QDateTime>
#include <QString>
#include <QtLogging>

#include <cstddef>
#include <deque>
#include <mutex>
#include <ostream>
#include <string_view>
#include <vector>

class Logger final
{
public:
    enum class Level {
        Debug, Info, Warning, Error, Fatal
    };

    struct Entry {
        quint64 sequence = 0;
        QDateTime timestampUtc;
        Level level = Level::Info;
        QString category;
        QString message;
        QString formattedLine;
    };

    struct Snapshot {
        std::vector<Entry> entries;
        quint64 lastSequence = 0;
        quint64 generation = 0;
        std::size_t totalCount = 0;
        std::size_t droppedCount = 0;
        bool truncated = false;
    };

    static constexpr std::size_t DefaultMaxBufferedEntries = 5000;
    static constexpr std::size_t DefaultMaxBufferedBytes = 4 * 1024 * 1024;

    static Logger& instance();
    static void handleQtMessage(QtMsgType type, const QMessageLogContext& context, const QString& message);
    static const char* levelToString(Level level);

    Logger(const Logger&) = delete;
    Logger& operator=(const Logger&) = delete;
    Logger(Logger&&) = delete;
    Logger& operator=(Logger&&) = delete;

    // Streams are borrowed. Remove them before closing or destroying them.
    // Adding the same stream again updates its color setting.
    void addOutputStream(std::ostream& stream, bool enableColor = false);
    void removeOutputStream(std::ostream& stream);
    void clearOutputStreams();
    void addConsoleOutput(bool enableColor = true);
    static bool consoleIsInteractive();

    void setMinimumLevel(Level level);

    // Filtered messages succeed without writing. No outputs means failure.
    // A failed stream does not prevent writing to the remaining streams.
    bool log(Level level, std::string_view message);
    // QString messages are encoded as UTF-8.
    bool log(Level level, const QString& message);
    // Keep string literals unambiguous with the QString overload.
    bool log(Level level, const char* message);

    // Write text directly, without a timestamp, level label, or added newline.
    // Uses the same level filtering, stream colors, and success rules as log().
    bool print(Level level, std::string_view message);
    bool print(Level level, const QString& message);
    bool print(Level level, const char* message);
    bool flush();

    // Thread-safe snapshot of the bounded in-memory log buffer.
    Snapshot entriesSince(quint64 afterSequence = 0, quint64 expectedGeneration = 0) const;
    // Clears only the in-memory buffer; output streams and startup banner are unaffected.
    void clearEntries();
    void setStartupBanner(const QString& banner);
    QString startupBanner() const;

private:
    struct Output {
        std::ostream* stream;
        bool enableColor;
    };

    Logger() = default;
    ~Logger() = default;

    // Caller must hold mutex_.
    void appendEntryLocked(const QDateTime& timestampUtc, Level level, const QString& category,
                           const QString& message, const QString& formattedLine);
    bool logRecord(Level level, const QString& category, const QString& message,
                   QString* formattedLineOut = nullptr);
    bool writeToOutputs(std::string_view plain, std::string_view colored, bool flush);

    std::vector<Output> outputs_;
    std::deque<Entry> entries_;
    QString startupBanner_;
    std::size_t bufferedBytes_ = 0;
    std::size_t droppedCount_ = 0;
    quint64 nextSequence_ = 1;
    quint64 generation_ = 1;
    Level minimumLevel_ = Level::Debug;
    mutable std::mutex mutex_;
};

#endif // CLASSTOPLAND_NEXT_LOGGER_H
