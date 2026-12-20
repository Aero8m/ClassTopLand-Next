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

QByteArray formatMessage(Logger::Level level, const QString& category, const QString& message)
{
    return QStringLiteral("[%1] [%2] [%3] %4\n")
        .arg(QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs),
             QString::fromLatin1(levelName(level)), oneLine(category), oneLine(message)).toUtf8();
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

void Logger::handleQtMessage(QtMsgType type, const QMessageLogContext& context, const QString& message)
{
    const auto level = qtLevel(type);
    const auto category = QString::fromUtf8(context.category ? context.category : "qt");
    if (instance().logRecord(level, category, message)) return;

    const auto record = formatMessage(level, category, message);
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

bool Logger::logRecord(Level level, const QString& category, const QString& message)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (level < minimumLevel_) return true;
    if (outputs_.empty()) return false;

    const QByteArray plain = formatMessage(level, category, message);
    QByteArray colored(levelColor(level));
    colored += QByteArrayView(plain).chopped(1);
    colored += "\x1b[0m\n";
    return writeToOutputs(std::string_view(plain.constData(), plain.size()),
                          std::string_view(colored.constData(), colored.size()), true);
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
