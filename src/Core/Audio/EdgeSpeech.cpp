#include "EdgeSpeech.h"
#include "EdgeSpeechAuth.h"

#include <QAudioDecoder>
#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>
#include <QWebSocket>
#include <QXmlStreamWriter>
#include <QtEndian>

using namespace Qt::StringLiterals;

namespace {
QString requestId()
{
    return QUuid::createUuid().toString(QUuid::Id128);
}

QString adjustment(int value)
{
    return (value >= 0 ? u"+"_s : QString()) + QString::number(value);
}

QString ssml(const SpeechRequest& request)
{
    static const QRegularExpression voicePattern(QStringLiteral("\\Azh-CN-[A-Za-z0-9]+Neural\\z"));
    const QString voice = voicePattern.match(request.voice).hasMatch()
        ? request.voice
        : QStringLiteral("zh-CN-XiaoxiaoNeural");
    const auto name = voice.section(u'-', 2);
    QString xml;
    QXmlStreamWriter writer(&xml);
    writer.setAutoFormatting(false);
    writer.writeStartElement(QStringLiteral("speak"));
    writer.writeAttribute(QStringLiteral("version"), QStringLiteral("1.0"));
    writer.writeAttribute(QStringLiteral("xmlns"), QStringLiteral("http://www.w3.org/2001/10/synthesis"));
    writer.writeAttribute(QStringLiteral("xml:lang"), QStringLiteral("zh-CN"));
    writer.writeStartElement(QStringLiteral("voice"));
    writer.writeAttribute(QStringLiteral("name"),
                          QStringLiteral("Microsoft Server Speech Text to Speech Voice (zh-CN, %1)").arg(name));
    writer.writeStartElement(QStringLiteral("prosody"));
    writer.writeAttribute(QStringLiteral("rate"), adjustment(qRound(request.rate * 100)) + u'%');
    writer.writeAttribute(QStringLiteral("pitch"), adjustment(qRound(request.pitch * 50)) + u"Hz"_s);
    writer.writeAttribute(QStringLiteral("volume"), QStringLiteral("+0%"));
    writer.writeCharacters(request.text);
    writer.writeEndElement();
    writer.writeEndElement();
    writer.writeEndElement();
    return xml;
}
}

QString SpeechRequest::key() const
{
    const auto id = QJsonDocument(QJsonArray{u"edge-mp3-v1"_s, voice, rate, pitch, text}).toJson(QJsonDocument::Compact);
    return QString::fromLatin1(QCryptographicHash::hash(id, QCryptographicHash::Sha256).toHex());
}

EdgeSpeech::EdgeSpeech(QObject* parent) : QObject(parent)
{
}

void EdgeSpeech::start(const SpeechRequest& request, int timeoutMs)
{
    request_ = request;
    QTimer::singleShot(timeoutMs, Qt::PreciseTimer, this, [this] { finish(tr("在线语音合成超时")); });
    openSocket();
}

void EdgeSpeech::openSocket()
{
    audio_.clear();
    decoded_ = false;
    ended_ = false;
    connected_ = false;

    auto* socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    socket_ = socket;
    socket->setMaxAllowedIncomingMessageSize(4 * 1024 * 1024);
    connect(socket, &QWebSocket::connected, this, [this, socket] {
        if (done_ || socket_ != socket) return;
        connected_ = true;
        const auto date = QLocale::c().toString(QDateTime::currentDateTimeUtc(), u"ddd MMM dd yyyy HH:mm:ss"_s)
            + u" GMT+0000 (Coordinated Universal Time)"_s;
        const auto config = u"X-Timestamp:"_s + date +
            u"\r\nContent-Type:application/json; charset=utf-8\r\nPath:speech.config\r\n\r\n"_s +
            uR"({"context":{"synthesis":{"audio":{"metadataoptions":{"sentenceBoundaryEnabled":"false","wordBoundaryEnabled":"false"},"outputFormat":"audio-24khz-48kbitrate-mono-mp3"}}}})"_s +
            u"\r\n"_s;
        socket->sendTextMessage(config);
        socket->sendTextMessage(u"X-RequestId:"_s + requestId() + u"\r\nContent-Type:application/ssml+xml\r\nX-Timestamp:"_s
                                 + date + u"Z\r\nPath:ssml\r\n\r\n"_s + ssml(request_));
    });
    connect(socket, &QWebSocket::errorOccurred, this, [this, socket](QAbstractSocket::SocketError error) {
        if (done_ || ended_ || socket_ != socket) return;
        if (connected_) return finish(tr("Edge TTS 连接失败或认证被拒绝"));
        if (error == QAbstractSocket::SslHandshakeFailedError)
            return finish(tr("Edge TTS 安全连接验证失败"));
        if (clockRecoveryStarted_) return finish(tr("Edge TTS 连接失败或认证被拒绝"));
        recoverClock();
    });
    connect(socket, &QWebSocket::disconnected, this, [this, socket] {
        if (done_ || socket_ != socket || ended_) return;
        if (!connected_) {
            if (!clockRecoveryStarted_) recoverClock();
            return;
        }
        finish(tr("语音连接意外中断"));
    });
    connect(socket, &QWebSocket::binaryMessageReceived, this, [this, socket](const QByteArray& packet) {
        if (done_ || socket_ != socket || ended_) return;
        if (packet.size() < 2) return finish(tr("音频帧不完整"));
        const int offset = 2 + qFromBigEndian<quint16>(packet.constData());
        if (offset > packet.size() || !packet.mid(2, offset - 2).contains("Path:audio"))
            return finish(tr("无效的音频帧"));
        if (audio_.size() + packet.size() - offset > 4 * 1024 * 1024)
            return finish(tr("单条语音过长"));
        audio_.append(packet.constData() + offset, packet.size() - offset);
    });
    connect(socket, &QWebSocket::textMessageReceived, this, [this, socket](const QString& data) {
        if (done_ || socket_ != socket || ended_
            || !data.section(u"\r\n\r\n"_s, 0, 0).split(u"\r\n"_s).contains(u"Path:turn.end"_s)) return;
        ended_ = true;
        socket->close();
        decode();
    });

    const double now = EdgeSpeechAuth::unixTime();
    attemptedToken_ = EdgeSpeechAuth::secMsGec(now);
    QNetworkRequest request(EdgeSpeechAuth::webSocketUrl(requestId(), now));
    EdgeSpeechAuth::setWebSocketHeaders(request, EdgeSpeechAuth::newMuid());
    socket->open(request);
}

void EdgeSpeech::recoverClock()
{
    clockRecoveryStarted_ = true;
    discardSocket();
    if (!network_) {
        network_ = new QNetworkAccessManager(this);
        network_->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
    }
    QNetworkRequest request(QUrl(u"https://speech.platform.bing.com/consumer/speech/synthesize/readaloud/edge/v1"_s));
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setRawHeader("Cache-Control", "no-cache");
    clockReply_ = network_->head(request);
    connect(clockReply_, &QNetworkReply::finished, this, [this] {
        auto* reply = clockReply_;
        if (!reply || done_) return;
        clockReply_ = nullptr;
        reply->deleteLater();

        const QVariant statusValue = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute);
        const int status = statusValue.toInt();
        const bool finalResponse = statusValue.isValid() && status >= 200 && status < 600
            && (status < 300 || status >= 400);
        double serverTime = 0;
        if (!finalResponse || !EdgeSpeechAuth::parseHttpDate(reply->rawHeader("Date"), &serverTime))
            return finish(tr("Edge TTS 连接失败或认证被拒绝"));

        EdgeSpeechAuth::adjustClock(serverTime);
        if (EdgeSpeechAuth::secMsGec(EdgeSpeechAuth::unixTime()) == attemptedToken_)
            return finish(tr("Edge TTS 连接失败或认证被拒绝"));
        openSocket();
    });
}

void EdgeSpeech::discardSocket()
{
    auto* socket = socket_;
    socket_ = nullptr;
    if (!socket) return;
    socket->abort();
    socket->deleteLater();
}

void EdgeSpeech::decode()
{
    if (audio_.size() < 4 || !(audio_.startsWith("ID3") ||
        (uchar(audio_[0]) == 0xff && (uchar(audio_[1]) & 0xe6) == 0xe2)))
        return finish(tr("服务未返回 MP3 音频"));
    auto* decoder = new QAudioDecoder(this);
    auto* source = new QBuffer(decoder);
    source->setData(audio_);
    source->open(QIODevice::ReadOnly);
    connect(decoder, &QAudioDecoder::bufferReady, this, [this, decoder] {
        if (decoder->read().byteCount() > 0) decoded_ = true;
    });
    connect(decoder, &QAudioDecoder::finished, this, [this] {
        finish(decoded_ ? QString() : tr("合成音频为空"));
    });
    connect(decoder, qOverload<QAudioDecoder::Error>(&QAudioDecoder::error), this,
            [this] { finish(tr("合成音频无法解码")); });
    decoder->setSourceDevice(source);
    decoder->start();
}

void EdgeSpeech::cancel()
{
    if (done_) return;
    done_ = true;
    discardSocket();
    if (clockReply_) {
        auto* reply = clockReply_;
        clockReply_ = nullptr;
        reply->abort();
        reply->deleteLater();
    }
    deleteLater();
}

void EdgeSpeech::finish(const QString& error)
{
    if (done_) return;
    cancel();
    emit completed(error.isEmpty() ? audio_ : QByteArray(), error);
}
