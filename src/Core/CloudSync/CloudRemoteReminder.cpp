#include "CloudRemoteReminder.h"
#include "CloudEndpoint.h"

#include <QJsonDocument>
#include <QJsonParseError>
#include <QLoggingCategory>
#include <QRegularExpression>

namespace {
Q_LOGGING_CATEGORY(lcRemoteReminder, "ctx.cloud.reminder")

constexpr int kMinPollMs = 3000;
constexpr int kMaxPollMs = 120000;
constexpr int kMaxBackoffMs = 60000;
constexpr int kMaxSeenIds = 200;
constexpr int kMaxPendingReceipts = 200;

bool validEdgeVoice(const QString& voice)
{
    static const QRegularExpression pattern(QStringLiteral("\\Azh-CN-[A-Za-z0-9]+Neural\\z"));
    return pattern.match(voice).hasMatch();
}

bool validId(const QString& id)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    return pattern.match(id).hasMatch();
}

QJsonObject dataObject(const QByteArray& body)
{
    QJsonParseError error;
    const auto doc = QJsonDocument::fromJson(body, &error);
    if (error.error != QJsonParseError::NoError || !doc.isObject()) return {};
    const auto data = doc.object().value(QStringLiteral("data"));
    return data.isObject() ? data.toObject() : QJsonObject{};
}
} // namespace

CloudRemoteReminder::CloudRemoteReminder(QObject* parent) : QObject(parent), api_(this)
{
    timer_.setSingleShot(true);
    timer_.setObjectName(QStringLiteral("cloudRemoteReminderTimer"));
    connect(&timer_, &QTimer::timeout, this, &CloudRemoteReminder::tick);
}

CloudRemoteReminder::~CloudRemoteReminder()
{
    stop(true);
}

void CloudRemoteReminder::configure(const QString& origin, const QByteArray& bearer)
{
    if (origin.isEmpty() || bearer.isEmpty()) {
        stop(true);
        return;
    }
    const bool changed = origin_ != origin || bearer_ != bearer || !active_;
    origin_ = origin;
    bearer_ = bearer;
    active_ = true;
    if (changed) {
        ++epoch_;
        polling_ = false;
        api_.abortAll();
        backoffMs_ = 5000;
        schedulePoll(500);
    } else if (!polling_ && !timer_.isActive()) {
        schedulePoll(nextPollMs_);
    }
}

void CloudRemoteReminder::stop(bool clearPending)
{
    ++epoch_;
    active_ = false;
    polling_ = false;
    timer_.stop();
    api_.abortAll();
    if (clearPending) {
        origin_.clear();
        bearer_.clear();
        pendingReceipts_.clear();
        seenOrder_.clear();
        seenIds_.clear();
    }
}

void CloudRemoteReminder::reportResult(const QString& deliveryId, const QString& status, const QString& reason)
{
    if (!active_ || !validId(deliveryId)) return;
    pendingReceipts_.append(ReceiptItem{nextReceiptSeq_++, deliveryId, status, reason.left(1000)});
    while (pendingReceipts_.size() > kMaxPendingReceipts)
        pendingReceipts_.removeFirst();
    if (!polling_) {
        timer_.stop();
        schedulePoll(0);
    }
}

void CloudRemoteReminder::schedulePoll(int delayMs)
{
    if (!active_) return;
    timer_.start(qMax(0, delayMs));
}

bool CloudRemoteReminder::rememberSeen(const QString& deliveryId)
{
    if (seenIds_.contains(deliveryId)) return false;
    seenIds_.insert(deliveryId);
    seenOrder_.append(deliveryId);
    while (seenOrder_.size() > kMaxSeenIds)
        seenIds_.remove(seenOrder_.takeFirst());
    return true;
}

void CloudRemoteReminder::tick()
{
    if (!active_ || polling_) return;
    polling_ = true;
    flushNextReceipt([this] { doPoll(); });
}

void CloudRemoteReminder::flushNextReceipt(std::function<void()> done)
{
    if (!active_ || pendingReceipts_.isEmpty()) {
        done();
        return;
    }
    const auto item = pendingReceipts_.first();
    const quint64 token = epoch_;
    const QJsonObject body{{QStringLiteral("status"), item.status},
                           {QStringLiteral("reason"), item.reason}};
    const QString path = QStringLiteral("/device/reminders/%1/result").arg(item.deliveryId);
    api_.postJson(Cloud::apiUrl(origin_, path), bearer_, body,
                  [this, token, item, done = std::move(done)](const CloudApi::Reply& reply) mutable {
                      if (token != epoch_ || !active_) return;
                      if (reply.status == 401) {
                          stop(true);
                          emit unauthorized();
                          return;
                      }
                      const bool settled = reply.transportError.isEmpty() &&
                          (reply.ok() || reply.status == 404 || reply.status == 409 || reply.status == 422);
                      if (!settled) {
                          qCWarning(lcRemoteReminder) << "Failed to send reminder receipt, HTTP" << reply.status;
                          backoffMs_ = qMin(backoffMs_ * 2, kMaxBackoffMs);
                          // Do not let a transiently failing receipt permanently block reminder polling.
                          done();
                          return;
                      }
                      const quint64 seq = item.seq;
                      for (int i = 0; i < pendingReceipts_.size(); ++i) {
                          if (pendingReceipts_.at(i).seq == seq) {
                              pendingReceipts_.removeAt(i);
                              break;
                          }
                      }
                      flushNextReceipt(std::move(done));
                  });
}

void CloudRemoteReminder::doPoll()
{
    if (!active_) return;
    const quint64 token = epoch_;
    const QJsonObject body{{QStringLiteral("audio_supported"), true},
                           {QStringLiteral("tts_supported"), true},
                           {QStringLiteral("edge_tts_supported"), true}};
    api_.postJson(Cloud::apiUrl(origin_, QStringLiteral("/device/reminders/poll")), bearer_, body,
                  [this, token](const CloudApi::Reply& reply) {
                      if (token != epoch_ || !active_) return;
                      polling_ = false;
                      if (reply.status == 401) {
                          stop(true);
                          emit unauthorized();
                          return;
                      }
                      if (reply.status == 404) {
                          schedulePoll(60000);
                          return;
                      }
                      if (!reply.ok()) {
                          qCWarning(lcRemoteReminder) << "Reminder poll failed, HTTP" << reply.status;
                          backoffMs_ = qMin(backoffMs_ * 2, kMaxBackoffMs);
                          schedulePoll(backoffMs_);
                          return;
                      }
                      backoffMs_ = 5000;
                      const QJsonObject data = dataObject(reply.body);
                      nextPollMs_ = qBound(kMinPollMs / 1000,
                                           data.value(QStringLiteral("poll_after_seconds")).toInt(7),
                                           kMaxPollMs / 1000) * 1000;
                      bool queuedImmediateReceipt = false;
                      const QJsonObject item = data.value(QStringLiteral("reminder")).toObject();
                      if (!item.isEmpty()) {
                          const QString deliveryId = item.value(QStringLiteral("delivery_id")).toString();
                          if (validId(deliveryId) && rememberSeen(deliveryId)) {
                              RemoteReminderPayload payload;
                              payload.deliveryId = deliveryId;
                              payload.reminderId = item.value(QStringLiteral("reminder_id")).toString();
                              payload.title = item.value(QStringLiteral("title")).toString();
                              payload.message = item.value(QStringLiteral("message")).toString();
                              payload.ttsText = item.value(QStringLiteral("tts_text")).toString();
                              payload.displayMode = item.value(QStringLiteral("display_mode"))
                                                        .toString(QStringLiteral("course_bar"));
                              payload.durationSeconds = qBound(1, item.value(QStringLiteral("duration_seconds")).toInt(8), 300);
                              const auto audio = item.value(QStringLiteral("audio")).toObject();
                              payload.soundEnabled = audio.value(QStringLiteral("soundEnabled")).toBool(false);
                              payload.sound = audio.value(QStringLiteral("sound")).toString(QStringLiteral("bell"));
                              payload.soundVolume = qBound(0, audio.value(QStringLiteral("soundVolume")).toInt(80), 100);
                              payload.ttsEnabled = audio.value(QStringLiteral("ttsEnabled")).toBool(false);
                              payload.ttsVolume = qBound(0, audio.value(QStringLiteral("ttsVolume")).toInt(80), 100);
                              payload.edgeEnabled = audio.value(QStringLiteral("edgeEnabled")).toBool(true);
                              const QString edgeVoice = audio.value(QStringLiteral("edgeVoice"))
                                                            .toString(QStringLiteral("zh-CN-XiaoxiaoNeural"));
                              payload.edgeVoice = validEdgeVoice(edgeVoice)
                                                      ? edgeVoice
                                                      : QStringLiteral("zh-CN-XiaoxiaoNeural");
                              payload.voice = audio.value(QStringLiteral("voice")).toString();
                              payload.rate = qBound(-1.0, audio.value(QStringLiteral("rate")).toDouble(0.0), 1.0);
                              payload.pitch = qBound(-1.0, audio.value(QStringLiteral("pitch")).toDouble(0.0), 1.0);
                              payload.expiresAtUtc = QDateTime::fromString(
                                  item.value(QStringLiteral("expires_at")).toString(), Qt::ISODate);
                              if (!payload.expiresAtUtc.isValid() ||
                                  payload.expiresAtUtc <= QDateTime::currentDateTimeUtc()) {
                                  reportResult(deliveryId, QStringLiteral("expired"), tr("提醒到达时已过期"));
                                  queuedImmediateReceipt = true;
                              } else {
                                  emit reminderReceived(payload);
                              }
                          }
                      }
                      if (!queuedImmediateReceipt && !timer_.isActive())
                          schedulePoll(nextPollMs_);
                  });
}
