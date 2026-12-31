#include "AudioService.h"
#include "SpeechCache.h"
#include "../ConfigManager/ConfigManager.h"

#include <QAudioOutput>
#include <QBuffer>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QTextToSpeech>
#include <QTimer>
#include <algorithm>
#include <memory>

namespace {
QString engine()
{
#ifdef Q_OS_WIN
    if (QTextToSpeech::availableEngines().contains(QStringLiteral("sapi")))
        return QStringLiteral("sapi");
#endif
    return {};
}
}

AudioService::AudioService(QObject* parent) : QObject(parent) {}

void AudioService::initializeCache(const QString& directory, CourseRefreshService* courses)
{
    cache_ = new SpeechCache(directory, courses, this);
}

QString AudioService::builtin(const QString& name)
{
    if (name != QStringLiteral("bell") && name != QStringLiteral("soft") && name != QStringLiteral("double"))
        return {};
    return QStringLiteral(":/res/audio/%1.wav").arg(name);
}

QList<QVoice> AudioService::voices()
{
    QTextToSpeech speech(engine());
    return speech.findVoices();
}

void AudioService::reminder(const QString& key, const ReminderAudio& a, int index, const QString& text)
{
    const auto& t = a.types.at(index);
    if (key.isEmpty()) stopPreview();
    if (!t.soundEnabled && !t.ttsEnabled) return;
    if (!key.isEmpty()) {
        stopPreview();
        if (active_ && queue_.first().source == Source::Plugin) finish({}, true);
    }
    // Keep a reminder's sound and speech together, ahead of waiting plugins.
    int pos = 0;
    while (pos < queue_.size() && (queue_[pos].source == Source::Reminder || queue_[pos].source == Source::Remote))
        ++pos;
    if (active_ && pos == 0) ++pos;
    const Source source = key.isEmpty() ? Source::Preview : Source::Reminder;
    if (t.soundEnabled) {
        Clip clip;
        clip.volume = a.soundVolume;
        clip.file = t.sound == QStringLiteral("custom") ? t.customFile : builtin(t.sound);
        queue_.insert(pos++, Job{source, {}, key, clip, {}});
    }
    if (t.ttsEnabled && !text.trimmed().isEmpty()) {
        Clip clip;
        clip.text = text;
        clip.voice = a.voice;
        clip.volume = a.ttsVolume;
        clip.rate = a.rate;
        clip.pitch = a.pitch;
        if (cache_ && a.edgeEnabled) {
            const SpeechRequest request{text, a.edgeVoice, a.rate, a.pitch};
            clip.data = cache_->lookup(request);
            if (!clip.data.isEmpty()) clip.text.clear();
            else if (key.isEmpty()) {
                cache_->fetch(QStringLiteral("@preview"), request, [this, clip](const QByteArray& data,
                        const QString& error, bool canceled) mutable {
                    if (canceled) return;
                    if (data.isEmpty()) {
                        emit previewFailed(tr("%1，将使用系统语音试听。").arg(error));
                    } else {
                        clip.data = data;
                        clip.text.clear();
                    }
                    queue_.append(Job{Source::Preview, {}, {}, clip, {}});
                    pump();
                });
                pump();
                return;
            }
        }
        queue_.insert(pos, Job{source, {}, key, clip, {}});
    }
    pump();
}

void AudioService::playRemoteNotice(const QString& key, const RemoteNoticeAudio& a,
                                    const QString& text, Completion done)
{
    stopRemote(key);
    const bool wantSound = a.soundEnabled && !builtin(a.sound).isEmpty();
    const bool wantSpeech = a.ttsEnabled && !text.trimmed().isEmpty();
    if (!wantSound && !wantSpeech) {
        if (done) done({}, false);
        return;
    }
    stopPreview();
    if (active_ && queue_.first().source == Source::Plugin) finish({}, true);

    const QString owner = QStringLiteral("@remote/") + key;
    struct Batch {
        bool canceled = false;
        bool soundDone = false;
        bool speechQueued = false;
        bool speechDone = false;
        bool reported = false;
        QString soundError;
        QString fallbackNote;
        QString speechError;
        Completion done;
    };
    auto batch = std::make_shared<Batch>();
    batch->soundDone = !wantSound;
    batch->speechDone = !wantSpeech;
    batch->done = std::move(done);

    const auto settle = [this, key, batch](bool canceled) {
        if (batch->reported) return;
        if (!canceled && (!batch->soundDone || !batch->speechDone)) return;
        batch->reported = true;
        remoteDone_.remove(key);
        QStringList notes;
        if (!batch->soundError.isEmpty()) notes.append(QStringLiteral("sound_failed: ") + batch->soundError);
        if (!batch->speechError.isEmpty()) notes.append(QStringLiteral("tts_failed: ") + batch->speechError);
        else if (!batch->fallbackNote.isEmpty()) notes.append(batch->fallbackNote);
        if (batch->done) batch->done(canceled ? QString() : notes.join(QStringLiteral("; ")), canceled);
    };

    remoteDone_.insert(key, [batch, settle](const QString&, bool canceled) {
        if (canceled) {
            batch->canceled = true;
            settle(true);
        }
    });

    int pos = 0;
    while (pos < queue_.size() && (queue_[pos].source == Source::Reminder || queue_[pos].source == Source::Remote))
        ++pos;
    if (active_ && pos == 0) ++pos;

    if (wantSound) {
        Clip clip;
        clip.volume = qBound(0, a.soundVolume, 100);
        clip.file = builtin(a.sound);
        queue_.insert(pos++, Job{Source::Remote, owner, key, clip, [batch, settle](const QString& err, bool canceled) {
            if (canceled || batch->canceled) return settle(true);
            batch->soundDone = true;
            batch->soundError = err;
            settle(false);
        }});
    }

    if (wantSpeech) {
        Clip speechClip;
        speechClip.text = text;
        speechClip.voice = a.voice;
        speechClip.volume = qBound(0, a.ttsVolume, 100);
        speechClip.rate = qBound(-1.0, a.rate, 1.0);
        speechClip.pitch = qBound(-1.0, a.pitch, 1.0);
        const auto enqueueSpeech = [this, owner, key, batch, settle](const Clip& clip) {
            if (batch->canceled || batch->speechQueued) return;
            batch->speechQueued = true;
            int insertPos = 0;
            while (insertPos < queue_.size() &&
                   (queue_[insertPos].source == Source::Reminder || queue_[insertPos].source == Source::Remote)) {
                ++insertPos;
            }
            if (active_ && insertPos == 0) ++insertPos;
            // Keep speech directly after its own sound job when still queued/playing.
            for (int i = 0; i < queue_.size(); ++i) {
                if (queue_[i].source == Source::Remote && queue_[i].key == key) {
                    insertPos = i + 1;
                    break;
                }
            }
            queue_.insert(insertPos, Job{Source::Remote, owner, key, clip,
                [batch, settle](const QString& err, bool canceled) {
                    if (canceled || batch->canceled) return settle(true);
                    batch->speechDone = true;
                    batch->speechError = err;
                    settle(false);
                }});
            pump();
        };

        if (cache_ && a.edgeEnabled) {
            const SpeechRequest request{text, a.edgeVoice, speechClip.rate, speechClip.pitch};
            const QByteArray cached = cache_->lookup(request, true);
            if (!cached.isEmpty()) {
                speechClip.data = cached;
                speechClip.text.clear();
                enqueueSpeech(speechClip);
            } else {
                // Start sound immediately while Edge TTS synthesizes in parallel.
                pump();
                cache_->fetch(owner, request, [batch, speechClip, enqueueSpeech, settle](
                        const QByteArray& data, const QString& err, bool canceled) mutable {
                    if (batch->canceled) return;
                    if (canceled) {
                        batch->canceled = true;
                        settle(true);
                        return;
                    }
                    if (!data.isEmpty()) {
                        speechClip.data = data;
                        speechClip.text.clear();
                    } else {
                        batch->fallbackNote = QStringLiteral("tts_fallback: ") +
                            (err.isEmpty() ? QStringLiteral("在线语音合成失败") : err);
                    }
                    enqueueSpeech(speechClip);
                }, 6000, true);
                return;
            }
        } else {
            enqueueSpeech(speechClip);
        }
    }
    pump();
}

void AudioService::stopRemote(const QString& key)
{
    if (key.isEmpty()) return;
    if (cache_) cache_->cancel(QStringLiteral("@remote/") + key);
    cancel([&](const Job& job) { return job.source == Source::Remote && job.key == key; });
    if (auto notify = remoteDone_.take(key)) notify({}, true);
}

void AudioService::playPlugin(const QString& owner, Clip clip, Completion done)
{
    stopPlugin(owner);
    const auto& settings = ConfigManager::instance().config().reminderConfig.audio;
    if (cache_ && settings.edgeEnabled && !clip.text.isEmpty() &&
        (clip.strategy == QStringLiteral("preferOnline") || clip.strategy == QStringLiteral("cacheOnly"))) {
        SpeechRequest request{clip.text, settings.edgeVoice, clip.rate, clip.pitch};
        clip.data = cache_->lookup(request);
        if (!clip.data.isEmpty()) clip.text.clear();
        else if (clip.strategy == QStringLiteral("cacheOnly")) {
            done(QStringLiteral("CACHE_MISS"), false);
            return;
        } else {
            cache_->fetch(owner, request, [this, owner, clip, done = std::move(done)](
                    const QByteArray& data, const QString&, bool canceled) mutable {
                if (canceled) return done({}, true);
                if (!data.isEmpty()) {
                    clip.data = data;
                    clip.text.clear();
                }
                queue_.append(Job{Source::Plugin, owner, {}, std::move(clip), std::move(done)});
                pump();
            });
            return;
        }
    } else if (clip.strategy == QStringLiteral("cacheOnly")) {
        done(QStringLiteral("CACHE_MISS"), false);
        return;
    }
    queue_.append(Job{Source::Plugin, owner, {}, std::move(clip), std::move(done)});
    pump();
}

QString AudioService::state(const QString& owner) const
{
    if (cache_ && cache_->pending(owner)) return QStringLiteral("queued");
    for (int i = 0; i < queue_.size(); ++i)
        if (queue_[i].source == Source::Plugin && queue_[i].owner == owner)
            return !i && active_ ? QStringLiteral("playing") : QStringLiteral("queued");
    return QStringLiteral("idle");
}

void AudioService::cancel(const std::function<bool(const Job&)>& matches)
{
    bool cancelActive = false;
    QList<Completion> callbacks;
    for (int i = int(queue_.size()) - 1; i >= 0; --i) {
        if (!matches(queue_[i])) continue;
        if (i == 0 && active_) {
            cancelActive = true;
        } else {
            auto done = queue_.takeAt(i).done;
            if (done) callbacks.append(std::move(done));
        }
    }
    if (cancelActive) finish({}, true);
    for (auto& done : callbacks) done({}, true);
}

void AudioService::stopPlugin(const QString& owner)
{
    if (cache_) cache_->cancel(owner);
    if (!owner.isEmpty()) cancel([&](const Job& job) { return job.source == Source::Plugin && job.owner == owner; });
}

void AudioService::stopPreview()
{
    if (cache_) cache_->cancel(QStringLiteral("@preview"));
    cancel([](const Job& job) { return job.source == Source::Preview; });
}

void AudioService::invalidate(const QStringList& keys)
{
    if (keys.contains(QStringLiteral("*"))) stopPreview();
    cancel([&](const Job& job) {
        return job.source == Source::Reminder && (keys.contains(QStringLiteral("*")) || keys.contains(job.key));
    });
}

void AudioService::finish(const QString& error, bool canceled)
{
    if (!active_) return;
    active_ = false;
    ++serial_;
    if (player_) {
        player_->disconnect(this);
        player_->stop();
        player_->deleteLater();
        player_ = nullptr;
    }
    if (speech_) {
        speech_->disconnect(this);
        speech_->stop(QTextToSpeech::BoundaryHint::Immediate);
        speech_->deleteLater();
        speech_ = nullptr;
    }
    auto job = queue_.takeFirst();
    QTimer::singleShot(0, this, &AudioService::pump);
    if (job.done) job.done(error, canceled);
    else if (!error.isEmpty()) {
        qWarning() << "Reminder audio:" << error;
        if (job.key.isEmpty()) emit previewFailed(error);
    }
}

void AudioService::pump()
{
    if (active_ || queue_.isEmpty()) return;
    active_ = true;
    const auto token = ++serial_;
    const auto clip = queue_.first().clip;
    const auto complete = [this, token](const QString& error) {
        if (token == serial_) finish(error);
    };
    if (!clip.text.isEmpty()) {
        speech_ = new QTextToSpeech(engine(), this);
        if (speech_->state() == QTextToSpeech::Error || speech_->engine() == QStringLiteral("mock"))
            return finish(tr("系统语音引擎不可用"));
        if (!clip.locale.isEmpty() || !clip.voice.isEmpty()) {
            const auto voices = speech_->findVoices();
            auto match = std::find_if(voices.begin(), voices.end(), [&](const QVoice& v) {
                return (clip.voice.isEmpty() || v.name() == clip.voice) &&
                       (clip.locale.isEmpty() || v.locale() == QLocale(clip.locale));
            });
            if (match == voices.end()) return finish(tr("未安装所选朗读语音"));
            speech_->setLocale(match->locale());
            speech_->setVoice(*match);
        }
        speech_->setRate(clip.rate);
        speech_->setPitch(clip.pitch);
        speech_->setVolume(clip.volume / 100.0);
        connect(speech_, &QTextToSpeech::stateChanged, this, [complete](QTextToSpeech::State state) {
            if (state == QTextToSpeech::Ready) complete({});
            if (state == QTextToSpeech::Error) complete(tr("语音朗读失败"));
        }, Qt::QueuedConnection);
        connect(speech_, &QTextToSpeech::errorOccurred, this,
                [complete] { complete(tr("语音朗读失败")); }, Qt::QueuedConnection);
        QTimer::singleShot(300000, speech_, [complete] { complete(tr("语音朗读超时")); });
        speech_->say(clip.text);
        return;
    }
    if (clip.data.isEmpty() && !QFileInfo(clip.file).isFile())
        return finish(tr("找不到提示音文件，请重新选择"));
    player_ = new QMediaPlayer(this);
    auto* output = new QAudioOutput(player_);
    output->setVolume(float(clip.volume) / 100);
    player_->setAudioOutput(output);
    connect(player_, &QMediaPlayer::mediaStatusChanged, this, [complete](QMediaPlayer::MediaStatus state) {
        if (state == QMediaPlayer::EndOfMedia) complete({});
        if (state == QMediaPlayer::InvalidMedia) complete(tr("无法解码音频"));
    }, Qt::QueuedConnection);
    connect(player_, &QMediaPlayer::errorOccurred, this,
            [complete] { complete(tr("音频播放失败，请检查文件格式和输出设备")); }, Qt::QueuedConnection);
    if (!clip.data.isEmpty()) {
        auto* buffer = new QBuffer(player_);
        buffer->setData(clip.data);
        buffer->open(QIODevice::ReadOnly);
        player_->setSourceDevice(buffer);
    } else {
        player_->setSource(clip.file.startsWith(QStringLiteral(":/"))
            ? QUrl(QStringLiteral("qrc") + clip.file) : QUrl::fromLocalFile(clip.file));
    }
    QTimer::singleShot(15000, player_, [this, token, complete] {
        if (serial_ == token && player_->playbackState() != QMediaPlayer::PlayingState)
            complete(tr("音频启动超时"));
    });
    player_->play();
}
