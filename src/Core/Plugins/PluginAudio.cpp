#include "PluginManager.h"
#include "PluginIo.h"
#include "PluginRuntime.h"
#include "../Audio/AudioService.h"
#include "../ConfigManager/ConfigManager.h"

#include <QDir>
#include <QFileInfo>
#include <QUrl>

using namespace Qt::StringLiterals;

namespace {
QJsonObject playbackError(const QString& message, bool canceled)
{
    if (canceled) return Plugins::error(u"CANCELED"_s, u"播放已取消"_s);
    if (message == u"CACHE_MISS") return Plugins::error(message, u"未找到匹配的语音缓存"_s);
    if (!message.isEmpty()) return Plugins::error(u"AUDIO_ERROR"_s, message);
    return {};
}

bool validAudio(const QByteArray& bytes)
{
    return (bytes.startsWith("RIFF") && bytes.mid(8, 4) == "WAVE") ||
           bytes.startsWith("ID3") || (bytes.size() >= 2 && uchar(bytes[0]) == 0xff &&
                                      (uchar(bytes[1]) & 0xe6) == 0xe2);
}
}

void PluginManager::stopAudio(const std::shared_ptr<Record>& record)
{
    if (record->audioRequest.isEmpty()) return;
    const auto plugin = record->manifest.id;
    if (record->downloading) {
        const auto id = record->audioRequest;
        const auto generation = record->generation;
        QMetaObject::invokeMethod(io_, [=] { io_->cancel(plugin, generation, u"audio/"_s + id); }, Qt::QueuedConnection);
        record->downloading = false;
        if (record->runtime) record->runtime->deliver(id, playbackError({}, true), {});
    } else if (audio_) {
        audio_->stopPlugin(plugin);
    }
    record->audioRequest.clear();
}

void PluginManager::downloaded(const QString& plugin, quint64 generation, const QString& transferId, const QByteArray& data)
{
    const auto id = transferId.mid(6);
    auto record = records_.value(plugin);
    if (!record || record->generation != generation || !record->runtime ||
        !record->downloading || record->audioRequest != id) return;
    record->downloading = false;
    if (!validAudio(data)) {
        record->audioRequest.clear();
        record->runtime->deliver(id, Plugins::error(u"AUDIO_ERROR"_s, u"仅支持 WAV 或 MP3 音频"_s), {});
        return;
    }
    AudioService::Clip clip;
    clip.data = data;
    clip.volume = record->audioVolume;
    audio_->playPlugin(plugin, clip, [record, generation, id](const QString& message, bool canceled) {
        if (record->generation != generation || record->audioRequest != id) return;
        record->audioRequest.clear();
        if (record->runtime) record->runtime->deliver(id, playbackError(message, canceled), {});
    });
}

void PluginManager::requestAudio(const std::shared_ptr<Record>& record, const QString& id, const QString& method,
                                 const QJsonObject& args, const QJsonObject& permissions, Completion reply)
{
    const auto plugin = record->manifest.id;
    const auto fail = [&](const QString& message) { reply(Plugins::error(u"INVALID_ARGUMENT"_s, message), {}); };
    if (method == u"audio.getSounds") {
        reply({}, QJsonArray{u"bell"_s, u"soft"_s, u"double"_s});
        return;
    }
    if (method == u"audio.getVoices") {
        QJsonArray list;
        for (const auto& voice : AudioService::voices())
            list.append(QJsonObject{{u"name"_s, voice.name()}, {u"locale"_s, voice.locale().name()}});
        reply({}, list);
        return;
    }
    if (method == u"audio.getState") {
        reply({}, record->downloading ? u"downloading"_s : audio_ ? audio_->state(plugin) : u"idle"_s);
        return;
    }
    if (method == u"audio.stop") {
        stopAudio(record);
        reply({}, {});
        return;
    }
    AudioService::Clip clip;
    if (args.contains(u"volume"_s)) clip.volume = args.value(u"volume"_s).toInt(-1);
    if (clip.volume < 0 || clip.volume > 100) return fail(u"音量必须为 0～100 的整数"_s);
    QString url, packageFile;
    if (method == u"audio.speak") {
        clip.strategy = args.contains(u"strategy"_s) ? args.value(u"strategy"_s).toString() : u"offline"_s;
        if (clip.strategy != u"offline" && clip.strategy != u"cacheOnly" && clip.strategy != u"preferOnline")
            return fail(u"未知朗读策略"_s);
        const bool online = permissions.value(u"onlineTts"_s).toBool() &&
            record->manifest.permissions.value(u"onlineTts"_s).toBool() &&
            ConfigManager::instance().config().reminderConfig.audio.edgeEnabled;
        if (!online && clip.strategy == u"cacheOnly") {
            reply(Plugins::error(u"PERMISSION_DENIED"_s, u"未授权在线朗读或未启用 Edge TTS"_s), {});
            return;
        }
        if (!online) clip.strategy = u"offline"_s;
        clip.text = args.value(u"text"_s).toString();
        clip.voice = args.value(u"voice"_s).toString();
        clip.locale = args.value(u"locale"_s).toString();
        if (args.contains(u"rate"_s)) clip.rate = args.value(u"rate"_s).toDouble(2);
        if (args.contains(u"pitch"_s)) clip.pitch = args.value(u"pitch"_s).toDouble(2);
        if (clip.text.trimmed().isEmpty() || clip.text.size() > 1000 ||
            qAbs(clip.rate) > 1 || qAbs(clip.pitch) > 1 ||
            (args.contains(u"voice"_s) && !args.value(u"voice"_s).isString()) ||
            (args.contains(u"locale"_s) && !args.value(u"locale"_s).isString()))
            return fail(u"请检查朗读文字、语音、语速或音调"_s);
    } else if (method == u"audio.play") {
        if (args.contains(u"builtin"_s) + args.contains(u"file"_s) + args.contains(u"url"_s) != 1)
            return fail(u"请指定唯一音源"_s);
        if (args.contains(u"builtin"_s)) {
            clip.file = AudioService::builtin(args.value(u"builtin"_s).toString());
            if (clip.file.isEmpty()) return fail(u"未知内置音效"_s);
        } else if (args.contains(u"file"_s)) {
            const auto path = QDir::fromNativeSeparators(args.value(u"file"_s).toString());
            const auto root = record->manifest.directory;
            if (path.isEmpty() || path.contains(u':') || path.contains(QChar::Null) ||
                !QDir::isRelativePath(path) || path.split(u'/').contains(u".."_s))
                return fail(u"必须使用包内音频相对路径"_s);
            const QFileInfo file(QDir(root).filePath(path));
            const auto ext = file.suffix().toLower();
            if ((ext != u"wav" && ext != u"mp3") || !file.isFile() || file.isSymLink() ||
                !Plugins::within(root, file.absoluteFilePath()) || file.size() > 16 * 1024 * 1024)
                return fail(u"包内音频不存在、越界或格式不支持"_s);
            packageFile = file.canonicalFilePath();
        } else {
            url = args.value(u"url"_s).toString();
            const auto origin = Plugins::origin(QUrl(url));
            if (origin.isEmpty()) return fail(u"无效音频地址"_s);
            if (!permissions.value(u"network"_s).toObject().value(u"origins"_s).toArray().contains(origin)) {
                reply(Plugins::error(u"PERMISSION_DENIED"_s, u"音频来源未授权"_s), {});
                return;
            }
        }
    } else return fail(u"未知声音操作"_s);

    if (record->lastAudio.isValid() && record->lastAudio.elapsed() < 500) {
        reply(Plugins::error(u"RATE_LIMITED"_s, u"两次播放请间隔至少 500 毫秒"_s), {});
        return;
    }
    record->lastAudio.start();
    if (previewMode_) {
        reply({}, QJsonObject{{u"simulated"_s, true}});
        return;
    }
    if (!audio_) return fail(u"声音服务不可用"_s);
    stopAudio(record);
    record->audioRequest = id;
    if (!url.isEmpty() || !packageFile.isEmpty()) {
        record->downloading = true;
        record->audioVolume = clip.volume;
        const auto generation = record->generation;
        const auto operation = url.isEmpty() ? u"audio.file"_s : u"http.request"_s;
        const auto options = url.isEmpty() ? QJsonObject{{u"file"_s, packageFile}}
                                           : QJsonObject{{u"url"_s, url}, {u"timeoutMs"_s, 15000}};
        QMetaObject::invokeMethod(io_, [=] {
            io_->request(plugin, generation, u"audio/"_s + id, operation, options, true);
        }, Qt::QueuedConnection);
        return;
    }
    audio_->playPlugin(plugin, clip, [record, id, reply](const QString& message, bool canceled) {
        if (record->audioRequest == id) record->audioRequest.clear();
        reply(playbackError(message, canceled), {});
    });
}
