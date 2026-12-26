#include "SpeechCache.h"
#include "../ConfigManager/ConfigManager.h"
#include "../ProfileManager/ProfileManager.h"
#include "../DateSchedule/DateSchedule.h"
#include "../Reminders/ReminderService.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QNetworkInformation>
#include <QSaveFile>

using namespace Qt::StringLiterals;

namespace {
const auto background = u"@courses"_s;
constexpr qint64 maxAudio = 4 * 1024 * 1024;
constexpr qint64 pluginQuota = 32 * 1024 * 1024;

bool offline()
{
    const auto* network = QNetworkInformation::instance();
    return network && network->reachability() == QNetworkInformation::Reachability::Disconnected;
}

const ReminderAudio& settings()
{
    return ConfigManager::instance().config().reminderConfig.audio;
}

QByteArray checksum(const QString& key, const QByteArray& bytes)
{
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(key.toLatin1());
    hash.addData(bytes);
    return hash.result();
}

QFileInfoList entries(const QString& directory)
{
    return QDir(directory).entryInfoList({u"*.speech"_s}, QDir::Files | QDir::NoSymLinks, QDir::Time | QDir::Reversed);
}
}

SpeechCache::SpeechCache(const QString& dataDirectory, CourseRefreshService* courses, QObject* parent)
    : QObject(parent), directory_(QDir(dataDirectory).filePath(u"cache/speech-v1"_s)), courses_(courses)
{
    debounce_.setSingleShot(true);
    pump_.setSingleShot(true);
    connect(&debounce_, &QTimer::timeout, this, &SpeechCache::refresh);
    connect(&pump_, &QTimer::timeout, this, &SpeechCache::next);
    connect(&ConfigManager::instance(), &ConfigManager::committed, this, [this] {
        const auto& cfg = ConfigManager::instance().config();
        if (!settings().edgeEnabled || voice_ != settings().edgeVoice) stopAll();
        else if (!cfg.courseBarConfig.enable || !cfg.reminderConfig.enable) {
            pump_.stop();
            cancel(background);
        }
        debounce_.start(300);
    });
    connect(&ProfileManager::instance(), &ProfileManager::committed, this, [this] {
        pump_.stop();
        cancel(background);
        debounce_.start(300);
    });
    connect(courses_, &CourseRefreshService::tableChanged, this, [this] { debounce_.start(300); });
    QNetworkInformation::loadDefaultBackend();
    if (auto* network = QNetworkInformation::instance())
        connect(network, &QNetworkInformation::reachabilityChanged, this, [this] {
            if (!paused_ && settings().edgeEnabled && !offline()) {
                backoff_ = 15000;
                pump_.start(500);
            }
        });
    debounce_.start(500);
}

QString SpeechCache::path(const QString& key, bool course) const
{
    return directory_ + (course ? u"/courses/"_s : u"/dynamic/"_s) + key + u".speech"_s;
}

QByteArray SpeechCache::read(const QString& path, const QString& key) const
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() <= 32 || file.size() > maxAudio + 32) return {};
    const auto digest = file.read(32);
    const auto data = file.read(maxAudio + 1);
    return checksum(key, data) == digest ? data : QByteArray();
}

QByteArray SpeechCache::lookup(const SpeechRequest& request, bool ignoreLocalSetting)
{
    if (!ignoreLocalSetting && !settings().edgeEnabled) return {};
    const auto id = request.key();
    auto data = read(path(id, true), id);
    if (data.isEmpty()) data = read(path(id, false), id);
    if (data.isEmpty() && ready_.remove(id)) {
        if (!paused_ && !pump_.isActive()) pump_.start(500);
        emit changed();
    }
    return data;
}

bool SpeechCache::save(const QString& id, const QByteArray& data, bool course)
{
    const auto name = path(id, course);
    const auto folder = QFileInfo(name).absolutePath();
    if (!QDir().mkpath(folder)) return false;
    if (!course) {
        const auto files = entries(folder);
        qint64 total = data.size() + 32;
        for (const auto& f : files) total += f.size();
        for (const auto& f : files) {
            if (total <= pluginQuota) break;
            if (QFile::remove(f.absoluteFilePath())) total -= f.size();
        }
        if (total > pluginQuota) return false;
    }
    QSaveFile file(name);
    if (!file.open(QIODevice::WriteOnly) || file.write(checksum(id, data)) != 32 ||
        file.write(data) != data.size() || !file.commit()) return false;
    if (course) ready_.insert(id);
    updateUsage();
    return true;
}

void SpeechCache::updateUsage()
{
    bytes_ = 0;
    for (const auto& dir : {u"/courses"_s, u"/dynamic"_s})
        for (const auto& f : entries(directory_ + dir)) bytes_ += f.size();
}

void SpeechCache::refresh()
{
    const auto& cfg = ConfigManager::instance().config();
    const auto& r = cfg.reminderConfig;
    const auto& a = r.audio;
    const auto& profile = ProfileManager::instance().profile();
    const auto now = QDateTime::currentDateTime();
    QStringList order;
    QHash<QString, SpeechRequest> wanted;
    auto add = [&](const CourseRefreshService::TableSnapshot& table, bool upcoming) {
        for (const auto& item : ReminderService::schedule(table, r, {}, now.timeZone())) {
            if (item.soundIndex < 0 || !a.types[item.soundIndex].ttsEnabled ||
                (upcoming && item.scheduledTime < now) || item.speechText.trimmed().isEmpty()) continue;
            SpeechRequest req{item.speechText, a.edgeVoice, a.rate, a.pitch};
            const auto key = req.key();
            if (!wanted.contains(key)) {
                wanted.insert(key, req);
                order.append(key);
            }
        }
    };
    if (cfg.courseBarConfig.enable && r.enable && a.edgeEnabled) {
        add(courses_->table(), true);
        CourseRefreshService::TableSnapshot table;
        table.date = now.date();
        for (const auto& week : profile.schedules)
            for (const auto& day : week.daySchedules) {
                table.classes = DateSchedule::sorted(day.classes);
                add(table, false);
            }
        for (const auto& special : profile.dateOverrides) {
            if (special.date < now.date() || !DateSchedule::sourceMatches(profile, special)) continue;
            table.date = special.date;
            table.classes = DateSchedule::sorted(special.classes);
            add(table, false);
        }
    }
    if (voice_ == a.edgeVoice && order_ == order && !wanted_.isEmpty()) {
        if (!paused_ && ready_.size() < wanted_.size() && !pump_.isActive() && !pending(background))
            pump_.start(0);
        return;
    }
    cancel(background);
    pump_.stop();
    voice_ = a.edgeVoice;
    order_ = order;
    wanted_ = wanted;
    ready_.clear();
    scan_ = 0;
    error_.clear();
    updateUsage();
    backoff_ = 15000;
    if (!paused_ && !order_.isEmpty()) pump_.start(0);
    emit changed();
}

void SpeechCache::refill()
{
    paused_ = false;
    backoff_ = 15000;
    order_.clear();
    refresh();
}

void SpeechCache::next()
{
    const auto& cfg = ConfigManager::instance().config();
    if (paused_ || !settings().edgeEnabled || !cfg.courseBarConfig.enable ||
        !cfg.reminderConfig.enable || active_.contains(background)) return;
    // Count all valid local entries before relying on connectivity for any missing entry.
    if (scan_ < order_.size()) {
        const auto key = order_.at(scan_++);
        if (!read(path(key, true), key).isEmpty()) ready_.insert(key);
        pump_.start(0);
        emit changed();
        return;
    }
    for (const auto& key : order_) {
        if (ready_.contains(key)) continue;
        const auto req = wanted_.value(key);
        const auto data = read(path(key, false), key);
        if (!data.isEmpty()) {
            if (!save(key, data, true)) {
                error_ = tr("语音缓存写入失败");
                return retry();
            }
            pump_.start(0);
            emit changed();
            return;
        }
        fetch(background, req, [this](const QByteArray& data, const QString& error, bool canceled) {
            if (canceled) return;
            if (data.isEmpty() || !error.isEmpty()) {
                error_ = error;
                return retry();
            }
            error_.clear();
            backoff_ = 15000;
            pump_.start(500);
            emit changed();
        });
        emit changed();
        return;
    }
    error_.clear();
    emit changed();
}

void SpeechCache::retry()
{
    pump_.start(backoff_);
    backoff_ = qMin(backoff_ * 2, 15 * 60000);
    emit changed();
}

void SpeechCache::fetch(const QString& owner, const SpeechRequest& request, Completion done,
                        int timeoutMs, bool ignoreLocalSetting)
{
    cancel(owner);
    if ((!ignoreLocalSetting && !settings().edgeEnabled) || offline()) {
        done({}, tr("当前离线"), false);
        return;
    }
    auto* client = new EdgeSpeech(this);
    active_.insert(owner, {client, std::move(done), ignoreLocalSetting});
    connect(client, &EdgeSpeech::completed, this, [this, owner, client, request](const QByteArray& data, QString error) {
        if (active_.value(owner).client != client) return;
        auto job = active_.take(owner);
        const auto key = request.key();
        if (!data.isEmpty() && !save(key, data, wanted_.contains(key))) {
            error = tr("语音缓存写入失败");
            qWarning() << "Speech cache write failed";
        }
        error_ = error;
        emit changed();
        job.done(data, error, false);
    });
    client->start(request, owner == background ? 15000 : timeoutMs);
}

void SpeechCache::cancel(const QString& owner)
{
    if (!active_.contains(owner)) return;
    auto job = active_.take(owner);
    job.client->cancel();
    job.done({}, {}, true);
}

void SpeechCache::stopAll(bool includeRemote)
{
    pump_.stop();
    for (const auto& key : active_.keys()) {
        if (!includeRemote && active_.value(key).ignoreLocalSetting) continue;
        cancel(key);
    }
}

void SpeechCache::clear()
{
    paused_ = true;
    stopAll();
    ready_.clear();
    error_.clear();
    for (const auto& dir : {u"/courses"_s, u"/dynamic"_s})
        for (const auto& f : entries(directory_ + dir))
            if (!QFile::remove(f.absoluteFilePath())) error_ = tr("部分语音缓存清理失败");
    updateUsage();
    emit changed();
}

QString SpeechCache::status() const
{
    auto text = tr("当前档案已缓存 %1 / %2 条，缺少 %3 条。总占用 %4 MB")
        .arg(ready_.size()).arg(order_.size()).arg(order_.size() - ready_.size())
        .arg(bytes_ / 1048576.0, 0, 'f', 2);
    if (!error_.isEmpty()) text += QStringLiteral("\n") + error_;
    else if (paused_) text += tr("（已暂停，点击立即补全恢复）");
    else if (active_.contains(background)) text += tr("（正在合成）");
    return text;
}
