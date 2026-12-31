#include "Logger.h"

#include <QDateTime>

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <unistd.h>
#endif

namespace {
const char* levelName(Logger::Level level)
{
    switch (level) {
    case Logger::Level::Debug: return "DEBUG";
    case Logger::Level::Info: return "INFO";
    case Logger::Level::Warning: return "WARNING";
    case Logger::Level::Error: return "ERROR";
    case Logger::Level::Fatal: return "FATAL";
    }
    return "UNKNOWN";
}

const char* levelColor(Logger::Level level)
{
    switch (level) {
    case Logger::Level::Debug: return "\x1b[36m";
    case Logger::Level::Info: return "\x1b[32m";
    case Logger::Level::Warning: return "\x1b[33m";
    case Logger::Level::Error: return "\x1b[31m";
    case Logger::Level::Fatal: return "\x1b[1;31m";
    }
    return "\x1b[0m";
}

Logger::Level qtLevel(QtMsgType type)
{
    switch (type) {
    case QtDebugMsg: return Logger::Level::Debug;
    case QtInfoMsg: return Logger::Level::Info;
    case QtWarningMsg: return Logger::Level::Warning;
    case QtCriticalMsg: return Logger::Level::Error;
    case QtFatalMsg: return Logger::Level::Fatal;
    }
    return Logger::Level::Error;
}

QString oneLine(const QString& message)
{
    QString line;
    line.reserve(message.size());
    for (const QChar character : message) {
        switch (character.unicode()) {
        case '\n': line += QStringLiteral("\\n"); break;
        case '\r': line += QStringLiteral("\\r"); break;
        case '\t': line += QStringLiteral("\\t"); break;
        default:
            if (character.category() == QChar::Other_Control || character == QChar::LineSeparator ||
                character == QChar::ParagraphSeparator)
                line += QStringLiteral("\\u%1").arg(unsigned(character.unicode()), 4, 16, QLatin1Char('0'));
            else
                line += character;
            break;
        }
    }
    return line;
}

QString formatLine(const QDateTime& timestampUtc, Logger::Level level,
                   const QString& cleanCategory, const QString& cleanMessage)
{
    return QStringLiteral("[%1] [%2] [%3] %4")
        .arg(timestampUtc.toString(Qt::ISODateWithMs),
             QString::fromLatin1(levelName(level)), cleanCategory, cleanMessage);
}

std::size_t entryByteEstimate(const Logger::Entry& entry)
{
    return static_cast<std::size_t>(entry.formattedLine.size() + entry.category.size() + entry.message.size()) *
           sizeof(char16_t);
}

#ifdef _WIN32
DWORD standardHandleId(const std::ostream& stream)
{
    if (&stream == &std::cout) return STD_OUTPUT_HANDLE;
    if (&stream == &std::cerr || &stream == &std::clog) return STD_ERROR_HANDLE;
    return 0;
}

bool writeWindowsOutput(DWORD handleId, std::string_view record)
{
    const HANDLE handle = GetStdHandle(handleId);
    if (!handle || handle == INVALID_HANDLE_VALUE) return false;
    if (record.empty()) return true;
    DWORD mode = 0;
    if (GetConsoleMode(handle, &mode)) {
        const QString wide = QString::fromUtf8(record.data(), static_cast<qsizetype>(record.size()));
        for (qsizetype offset = 0; offset < wide.size();) {
            auto count = static_cast<DWORD>(qMin<qsizetype>(8192, wide.size() - offset));
            if (offset + count < wide.size() && wide.at(offset + count - 1).isHighSurrogate()) --count;
            DWORD written = 0;
            if (!WriteConsoleW(handle, wide.utf16() + offset, count, &written, nullptr) || !written) return false;
            offset += written;
        }
        return true;
    }
    while (!record.empty()) {
        const auto count = static_cast<DWORD>(std::min<std::size_t>(record.size(), 32768));
        DWORD written = 0;
        if (!WriteFile(handle, record.data(), count, &written, nullptr) || !written) return false;
        record.remove_prefix(written);
    }
    return true;
}
#endif

bool prepareColor(const std::ostream& stream)
{
#ifdef _WIN32
    const DWORD handleId = standardHandleId(stream);
    if (!handleId) return true; // Custom streams can opt in to ANSI color.
    const HANDLE handle = GetStdHandle(handleId);
    DWORD mode = 0;
    if (!GetConsoleMode(handle, &mode)) return false;
    return SetConsoleMode(handle, mode | ENABLE_PROCESSED_OUTPUT |
                                     ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0;
#else
    if (&stream == &std::cout) return isatty(STDOUT_FILENO);
    if (&stream == &std::cerr || &stream == &std::clog) return isatty(STDERR_FILENO);
    return true;
#endif
}
} // namespace

Logger& Logger::instance()
{
    static Logger logger;
    return logger;
}

const char* Logger::levelToString(Level level)
{
    return levelName(level);
}

void Logger::handleQtMessage(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    const auto level = qtLevel(type);
    const auto category = QString::fromUtf8(context.category ? context.category : "qt");
    QString formattedLine;
    if (instance().logRecord(level, category, message, &formattedLine)) return;

    if (formattedLine.isEmpty())
        formattedLine = formatLine(QDateTime::currentDateTimeUtc(), level, oneLine(category), oneLine(message));
    QByteArray record = formattedLine.toUtf8();
    record += '\n';
#ifdef _WIN32
    if (!writeWindowsOutput(STD_ERROR_HANDLE, std::string_view(record.constData(), record.size()))) {
        const auto wide = QString::fromUtf8(record).toStdWString();
        OutputDebugStringW(wide.c_str());
    }
#else
    std::fwrite(record.constData(), 1, record.size(), stderr);
    std::fflush(stderr);
#endif
}

void Logger::addOutputStream(std::ostream& stream, bool enableColor)
{
    std::lock_guard<std::mutex> lock(mutex_);
    const bool useColor = enableColor && prepareColor(stream);
    for (Output& output : outputs_) {
        if (output.stream == &stream) {
            output.enableColor = useColor;
            return;
        }
    }
    outputs_.push_back({&stream, useColor});
}

void Logger::removeOutputStream(std::ostream& stream)
{
    std::lock_guard<std::mutex> lock(mutex_);
    outputs_.erase(std::remove_if(outputs_.begin(), outputs_.end(),
                                 [&stream](const Output& output) {
                                     return output.stream == &stream;
                                 }),
                   outputs_.end());
}

void Logger::clearOutputStreams()
{
    std::lock_guard<std::mutex> lock(mutex_);
    outputs_.clear();
}

void Logger::addConsoleOutput(bool enableColor)
{
    addOutputStream(std::cout, enableColor);
}

bool Logger::consoleIsInteractive()
{
#ifdef _WIN32
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode) != 0;
#else
    return isatty(STDOUT_FILENO) != 0;
#endif
}

void Logger::setMinimumLevel(Level level)
{
    std::lock_guard<std::mutex> lock(mutex_);
    minimumLevel_ = level;
}

bool Logger::log(Level level, std::string_view message)
{
    return log(level, QString::fromUtf8(message.data(), static_cast<qsizetype>(message.size())));
}

void Logger::appendEntryLocked(const QDateTime& timestampUtc, Level level, const QString& category,
                               const QString& message, const QString& formattedLine)
{
    Entry entry;
    entry.sequence = nextSequence_++;
    entry.timestampUtc = timestampUtc;
    entry.level = level;
    entry.category = category;
    entry.message = message;
    entry.formattedLine = formattedLine;
    bufferedBytes_ += entryByteEstimate(entry);
    entries_.push_back(std::move(entry));

    while (entries_.size() > DefaultMaxBufferedEntries ||
           (entries_.size() > 1 && bufferedBytes_ > DefaultMaxBufferedBytes)) {
        const std::size_t removedBytes = entryByteEstimate(entries_.front());
        bufferedBytes_ = bufferedBytes_ > removedBytes ? bufferedBytes_ - removedBytes : 0;
        entries_.pop_front();
        ++droppedCount_;
    }
}

bool Logger::logRecord(Level level, const QString& category, const QString& message,
                       QString* formattedLineOut)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (level < minimumLevel_) return true;

    const QDateTime timestampUtc = QDateTime::currentDateTimeUtc();
    const QString cleanCategory = oneLine(category);
    const QString cleanMessage = oneLine(message);
    const QString line = formatLine(timestampUtc, level, cleanCategory, cleanMessage);
    appendEntryLocked(timestampUtc, level, cleanCategory, cleanMessage, line);
    if (formattedLineOut) *formattedLineOut = line;

    if (outputs_.empty()) return false;

    const QByteArray lineUtf8 = line.toUtf8();
    QByteArray plain = lineUtf8;
    plain += '\n';
    QByteArray colored(levelColor(level));
    colored += lineUtf8;
    colored += "\x1b[0m\n";
    return writeToOutputs(std::string_view(plain.constData(), plain.size()),
                          std::string_view(colored.constData(), colored.size()), true);
}

Logger::Snapshot Logger::entriesSince(quint64 afterSequence, quint64 expectedGeneration) const
{
    std::lock_guard<std::mutex> lock(mutex_);
    Snapshot snapshot;
    snapshot.generation = generation_;
    snapshot.totalCount = entries_.size();
    snapshot.droppedCount = droppedCount_;
    snapshot.lastSequence = entries_.empty() ? (nextSequence_ - 1) : entries_.back().sequence;

    const bool generationChanged = expectedGeneration != generation_;
    const bool missedEntries = !generationChanged && afterSequence > 0 && !entries_.empty() &&
                               entries_.front().sequence > afterSequence + 1;
    if (afterSequence == 0 || generationChanged || missedEntries) {
        snapshot.truncated = (expectedGeneration != 0 && generationChanged) || missedEntries;
        snapshot.entries.assign(entries_.cbegin(), entries_.cend());
        return snapshot;
    }

    if (entries_.empty() || afterSequence >= entries_.back().sequence)
        return snapshot;

    const auto start = std::upper_bound(entries_.cbegin(), entries_.cend(), afterSequence,
                                        [](quint64 seq, const Entry& entry) { return seq < entry.sequence; });
    snapshot.entries.assign(start, entries_.cend());
    return snapshot;
}

void Logger::clearEntries()
{
    std::lock_guard<std::mutex> lock(mutex_);
    entries_.clear();
    bufferedBytes_ = 0;
    droppedCount_ = 0;
    ++generation_;
}

void Logger::setStartupBanner(const QString& banner)
{
    std::lock_guard<std::mutex> lock(mutex_);
    startupBanner_ = banner;
}

QString Logger::startupBanner() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return startupBanner_;
}

bool Logger::writeToOutputs(std::string_view plain, std::string_view colored, bool flush)
{
    bool success = true;
    for (const Output& output : outputs_) {
        const std::string_view record = output.enableColor ? colored : plain;
        try {
#ifdef _WIN32
            if (const DWORD handleId = standardHandleId(*output.stream)) {
                if (!writeWindowsOutput(handleId, record)) success = false;
                continue;
            }
#endif
            if (!record.empty())
                output.stream->write(record.data(), static_cast<std::streamsize>(record.size()));
            if (flush) output.stream->flush();
            if (!*output.stream) success = false;
        } catch (const std::ios_base::failure&) {
            success = false;
        }
    }
    return success;
}

bool Logger::log(Level level, const QString& message)
{
    return logRecord(level, QStringLiteral("app"), message);
}

bool Logger::log(Level level, const char* message)
{
    return message && log(level, std::string_view(message));
}

bool Logger::print(Level level, std::string_view message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (level < minimumLevel_) return true;
    if (outputs_.empty()) return false;

    std::string colored = levelColor(level);
    if (!message.empty()) colored.append(message.data(), message.size());
    colored += "\x1b[0m";
    return writeToOutputs(message, colored, false);
}

bool Logger::print(Level level, const QString& message)
{
    const QByteArray utf8 = message.toUtf8();
    return print(level, std::string_view(utf8.constData(),
                                       static_cast<std::size_t>(utf8.size())));
}

bool Logger::print(Level level, const char* message)
{
    return message && print(level, std::string_view(message));
}

bool Logger::flush()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (outputs_.empty()) return false;

    bool success = true;
    for (const Output& output : outputs_) {
        try {
            output.stream->flush();
            if (!*output.stream) success = false;
        } catch (const std::ios_base::failure&) {
            success = false;
        }
    }
    return success;
}
