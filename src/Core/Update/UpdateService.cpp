#include "UpdateService.h"
#include <QLoggingCategory>
#include "CurlTransfer.h"

#include <BuildInfo.h>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <chrono>

#ifdef Q_OS_WIN
#include "../../Utils/Update/UpdatePlatform.h"
#endif

namespace {
Q_LOGGING_CATEGORY(lcUpdate, "ctx.update")

constexpr auto FirstAutomaticCheck = std::chrono::seconds(15);
constexpr auto AutomaticCheckInterval = std::chrono::hours(6);
constexpr int MaxDownloadAttempts = 3;
constexpr int MaxDownloadRedirects = 3;
constexpr qint64 MinimumRangeBytes = 256 * 1024;
constexpr qint64 InitialRangeBytes = 2 * 1024 * 1024;
constexpr qint64 MaximumRangeBytes = 8 * 1024 * 1024;
constexpr qint64 TargetRangeTimeMs = 2500;
constexpr auto DownloadProgressTimeout = std::chrono::seconds(20);
constexpr auto DownloadTimeLimit = std::chrono::minutes(15);
constexpr qint64 MaxJsonBytes = 64 * 1024;
constexpr qint64 MaxInstallerBytes = 256 * 1024 * 1024;
constexpr auto Host = "autobuild.aero8m.cn";
const QString Directory = QStringLiteral("/ClassTopLand-Next/");

bool isMirrorUrl(const QUrl& url)
{
    return url.isValid() && url.scheme() == QStringLiteral("https") && url.host() == QLatin1String(Host)
        && url.port(443) == 443 && url.userInfo().isEmpty() && !url.hasFragment();
}

QNetworkRequest requestFor(const QUrl& url)
{
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("ClassTopLand-Next-Updater/1"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    request.setAttribute(QNetworkRequest::CacheLoadControlAttribute, QNetworkRequest::AlwaysNetwork);
    request.setMaximumRedirectsAllowed(3);
    request.setTransferTimeout(15000);
    return request;
}

int httpStatus(QNetworkReply* reply)
{
    return reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
}

bool ok(QNetworkReply* reply)
{
    return reply->error() == QNetworkReply::NoError && httpStatus(reply) == 200;
}
}

struct UpdateService::Download {
    explicit Download(const QString& path) : file(path) {}
    QFile file;
    QCryptographicHash hash{QCryptographicHash::Sha256};
    QElapsedTimer rangeTimer;
    qint64 received = 0;
    qint64 rangeSize = InitialRangeBytes;
    qint64 rangeLimit = MaximumRangeBytes;
    qint64 requestStart = 0;
    qint64 requestEnd = 0;
    qint64 responseEnd = 0;
    int attempts = 0;
    bool writeFailed = false;
    bool responseRejected = false;
    bool retrying = false;
    int redirects = 0;
};

UpdateService::UpdateService(QObject* parent)
    : QObject(parent), network_(new QNetworkAccessManager(this)),
      automaticTimer_(new QTimer(this)), retryTimer_(new QTimer(this)), downloadDeadline_(new QTimer(this))
{
    downloadDeadline_->setSingleShot(true);
    connect(downloadDeadline_, &QTimer::timeout, this, [this] {
        stopRequest();
        fail(tr("安装包下载超过 15 分钟。可以重新检查更新或重试下载。"), "download_deadline");
    });
    retryTimer_->setSingleShot(true);
    connect(retryTimer_, &QTimer::timeout, this, &UpdateService::requestDownload);
    automaticTimer_->setSingleShot(true);
    connect(automaticTimer_, &QTimer::timeout, this, [this] {
        if (!automaticUpdates_) return;
        automaticTimer_->start(AutomaticCheckInterval);
        checkForUpdate(true);
    });
}

UpdateService::~UpdateService()
{
    stopRequest();
}

int UpdateService::currentBuild()
{
    return CTX_UPDATE_BUILD_NUMBER;
}

QUrl UpdateService::mirrorPage()
{
    return QUrl(QStringLiteral("https://autobuild.aero8m.cn/ClassTopLand-Next"));
}

bool UpdateService::supported() const
{
#ifdef Q_OS_WIN
    return UpdatePlatform::supported();
#else
    return false;
#endif
}

QString UpdateService::installationError(const QString& stageName)
{
#ifdef Q_OS_WIN
    return UpdatePlatform::installationError(stageName);
#else
    Q_UNUSED(stageName);
    return tr("当前平台不支持安装更新。");
#endif
}

void UpdateService::setState(State state, const QString& message)
{
    state_ = state;
    message_ = message;
    emit changed();
}

void UpdateService::fail(const QString& message, const char* reason, int status, int networkError)
{
    qCWarning(lcUpdate) << "Update failed, reason" << reason << "build" << build_
                       << "HTTP status" << status << "transport code" << networkError;
    discardDownload();
    installer_.path.clear();
    setState(state_ == State::Downloading ? State::Available : State::Failed, message);
}

void UpdateService::setAutomaticUpdates(bool enabled)
{
    if (automaticUpdates_ == enabled || (enabled && !supported())) return;
    automaticUpdates_ = enabled;
    if (enabled) {
        automaticTimer_->start(FirstAutomaticCheck);
    } else {
        automaticTimer_->stop();
        if (automaticRequest_ && state_ == State::Downloading) {
            cancelDownload();
            return;
        }
        if (automaticRequest_ && state_ == State::Checking) {
            stopRequest();
            setState(State::Idle);
            return;
        }
    }
    if (state_ == State::Ready) setState(State::Ready, readyMessage());
    else emit changed();
}

QString UpdateService::readyMessage() const
{
    if (managedUpdate_) return tr("安装包已校验，正在等待远程更新确认。");
    return automaticUpdates_ ? tr("安装包已校验，将在退出时安装。")
                             : tr("安装包已校验，可以安装更新。");
}

void UpdateService::installOnQuit()
{
    if (readyToInstallOnQuit()) requestInstall(false);
}

void UpdateService::check()
{
    if (!managedUpdate_) checkForUpdate(false);
}

bool UpdateService::checkManaged()
{
    if (!supported() || managedUpdate_ || state_ == State::Checking || state_ == State::Downloading
        || state_ == State::Ready || state_ == State::Preparing) return false;
    managedUpdate_ = true;
    checkForUpdate(false);
    return true;
}

void UpdateService::downloadManaged()
{
    if (managedUpdate_ && state_ == State::Available) startDownload(false);
}

void UpdateService::installManaged()
{
    if (managedUpdate_ && state_ == State::Ready) requestInstall(true);
}

void UpdateService::finishManaged()
{
    if (!managedUpdate_) return;
    managedUpdate_ = false;
    if (state_ == State::Checking || state_ == State::Downloading || state_ == State::Ready || state_ == State::Preparing) {
        stopRequest();
        fail(tr("远程更新已停止。"), "managed_update_stopped");
    } else {
        emit changed();
    }
}

void UpdateService::checkForUpdate(bool automatic)
{
    if (!supported() || state_ == State::Checking || state_ == State::Preparing
        || (automatic && (managedUpdate_ || state_ == State::Downloading || state_ == State::Ready))) return;
    stopRequest();
    discardDownload();
    automaticRequest_ = automatic;
    installer_ = {};
    filename_.clear();
    notes_.clear();
    build_ = 0;
    qCInfo(lcUpdate) << "Checking for an update, installed build" << currentBuild()
                     << "automatic" << automatic << "managed" << managedUpdate_;
    setState(State::Checking, tr("正在检查更新…"));
    resolve(QStringLiteral("update.json"), [this](const QUrl& url) {
        getSmall(url, {}, [this](const QByteArray& data) { readManifest(data); });
    });
}

void UpdateService::resolve(const QString& filename, std::function<void(const QUrl&)> handler)
{
    const QString path = Directory + filename;
    const auto body = QJsonDocument(QJsonObject{{QStringLiteral("path"), path}}).toJson(QJsonDocument::Compact);
    const QUrl endpoint(QStringLiteral("https://autobuild.aero8m.cn/api/fs/get"));
    getSmall(endpoint, body, [this, path, handler = std::move(handler)](const QByteArray& contents) {
        const auto response = QJsonDocument::fromJson(contents).object();
        const int code = response.value(QStringLiteral("code")).toInt();
        if (code == 404 || (code == 500 && response.value(QStringLiteral("message")).toString()
                            .endsWith(QStringLiteral("object not found"), Qt::CaseInsensitive))) {
            fail(tr("镜像暂未提供所请求的更新文件。"), "missing_mirror_target");
            return;
        }
        const auto data = response.value(QStringLiteral("data")).toObject();
        const QUrl url(data.value(QStringLiteral("raw_url")).toString(), QUrl::StrictMode);
        const QString returnedPath = url.path();
        if (code != 200 || !isMirrorUrl(url)
            || (returnedPath != QStringLiteral("/p") + path && returnedPath != QStringLiteral("/d") + path)) {
            fail(tr("镜像返回了无效的下载地址。"), "invalid_download_location");
            return;
        }
        handler(url);
    });
}

void UpdateService::getSmall(const QUrl& url, const QByteArray& body, JsonHandler handler)
{
    auto request = requestFor(url);
    request.setRawHeader("Cache-Control", "no-cache");
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    auto* reply = body.isEmpty() ? network_->get(request) : network_->post(request, body);
    reply->setReadBufferSize(MaxJsonBytes + 1);
    reply_ = reply;
    auto data = std::make_shared<QByteArray>();
    connect(reply, &QIODevice::readyRead, this, [reply, data] {
        data->append(reply->read(MaxJsonBytes + 1 - data->size()));
        if (data->size() > MaxJsonBytes) reply->abort();
    });
    QTimer::singleShot(30000, reply, [reply] { if (reply->isRunning()) reply->abort(); });
    connect(reply, &QNetworkReply::finished, this, [this, reply, data, handler = std::move(handler)] {
        reply_ = nullptr;
        reply->deleteLater();
        if (data->size() <= MaxJsonBytes && reply->bytesAvailable() > 0)
            data->append(reply->read(MaxJsonBytes + 1 - data->size()));
        const int status = httpStatus(reply);
        const int networkError = reply->error();
        if (data->size() > MaxJsonBytes) {
            fail(tr("镜像返回的数据过大。"), "metadata_too_large", status, networkError);
        } else if (status == 404) {
            fail(tr("镜像暂未提供所请求的更新文件。"), "metadata_not_found", status, networkError);
        } else if (!ok(reply)) {
            if (state_ == State::Downloading)
                retryDownload(tr("暂时无法获取镜像下载地址。"), "mirror_lookup", status, networkError);
            else
                fail(tr("无法读取 Autobuild 镜像，请稍后重试。"), "mirror_lookup", status, networkError);
        } else {
            handler(*data);
        }
    });
}

void UpdateService::readManifest(const QByteArray& contents)
{
    const auto value = QJsonDocument::fromJson(contents).object();
    const QString commit = value.value(QStringLiteral("commit")).toString();
    const QString filename = value.value(QStringLiteral("installerFile")).toString();
    const QString digest = value.value(QStringLiteral("sha256")).toString();
    const auto notes = value.value(QStringLiteral("releaseNotes"));
    const int build = value.value(QStringLiteral("buildNumber")).toInt();
    const auto size = value.value(QStringLiteral("installerSize")).toInteger();
    static const QRegularExpression commitPattern(QStringLiteral("\\A[0-9a-f]{7,40}\\z"));
    static const QRegularExpression digestPattern(QStringLiteral("\\A[0-9a-f]{64}\\z"));
    if (value.value(QStringLiteral("schemaVersion")).toInt() != 1 || build <= 0
        || size <= 0 || size > MaxInstallerBytes || !notes.isString()
        || !commitPattern.match(commit).hasMatch() || !digestPattern.match(digest).hasMatch()
        || filename != QStringLiteral("ClassTopLand-Next-setup_build_%1-amd64.exe").arg(commit)) {
        fail(tr("更新清单格式无效或版本不受支持。"), "invalid_manifest");
        return;
    }
    build_ = build;
    int installedBuild = currentBuild();
    QString installedCommit = QString::fromLatin1(CTX_BUILD_COMMIT);
#ifdef Q_OS_WIN
    // A registered installation is the update target even when another copy is running.
    if (const auto registeredCommit = UpdatePlatform::otherInstalledCommit()) {
        installedBuild = 0;
        installedCommit = *registeredCommit;
    }
#endif
    const auto prefixLength = qMin(commit.size(), installedCommit.size());
    const bool sameCommit = commitPattern.match(installedCommit).hasMatch()
        && commit.first(prefixLength) == installedCommit.first(prefixLength);
    if (installedBuild > 0 ? build <= installedBuild : sameCommit) {
        qCInfo(lcUpdate) << "No newer update available, mirror build" << build;
        setState(State::Current, tr("当前已是最新版本。"));
        return;
    }
    filename_ = filename;
    notes_ = notes.toString();
    installer_ = {{}, QByteArray::fromHex(digest.toLatin1()), size};
    qCInfo(lcUpdate) << "Update available, build" << build_;
    setState(State::Available, installedBuild > 0 ? tr("发现新版本，构建 %1。").arg(build)
                                                   : tr("镜像提供构建 %1。").arg(build));
    if (automaticRequest_ && automaticUpdates_) startDownload(true);
}

void UpdateService::downloadAndInstall()
{
    if (managedUpdate_) return;
    if (state_ == State::Ready) requestInstall(true);
    else if (state_ == State::Available) startDownload(false);
}

void UpdateService::startDownload(bool automatic)
{
    automaticRequest_ = automatic;
    percent_ = 0;
    qCInfo(lcUpdate) << "Downloading update, build" << build_ << "bytes" << installer_.size;
    setState(State::Downloading, tr("正在下载安装包…"));
    stage_ = std::make_unique<QTemporaryDir>(QDir::temp().filePath(QStringLiteral("ClassTopLand-Next-update-XXXXXX")));
    if (!stage_->isValid()) {
        fail(tr("无法为更新创建暂存目录。"), "create_staging_directory");
        return;
    }
    download_ = std::make_unique<Download>(stage_->filePath(filename_ + QStringLiteral(".part")));
    if (!download_->file.open(QIODevice::WriteOnly)) {
        fail(tr("无法写入安装包，请检查暂存目录权限和磁盘空间。"), "open_installer");
        return;
    }
    downloadDeadline_->start(DownloadTimeLimit);
    requestDownload();
}

void UpdateService::cancelDownload()
{
    if (state_ != State::Downloading) return;
    stopRequest();
    discardDownload();
    setState(State::Available, tr("下载已取消。"));
}

void UpdateService::stopRequest()
{
    if (transfer_) transfer_->cancel();
    if (!reply_) return;
    auto* reply = reply_;
    reply_ = nullptr;
    disconnect(reply, nullptr, this, nullptr);
    reply->abort();
    reply->deleteLater();
}

void UpdateService::discardDownload()
{
    retryTimer_->stop();
    downloadDeadline_->stop();
    download_.reset();
    stage_.reset();
}

void UpdateService::requestDownload()
{
    if (state_ != State::Downloading || !download_ || reply_) return;
    if (download_->attempts++ > 0) network_->clearConnectionCache();
    download_->redirects = 0;
    resolve(filename_, [this](const QUrl& url) { download(url); });
}

void UpdateService::download(const QUrl& url)
{
    auto& output = *download_;
    output.requestStart = output.received;
    output.requestEnd = qMin(output.requestStart + output.rangeSize, installer_.size);
    output.responseEnd = 0;
    output.responseRejected = false;
    if (!transfer_) transfer_ = std::make_unique<CurlTransfer>();
    const auto range = QByteArray::number(output.requestStart) + '-' + QByteArray::number(output.requestEnd - 1);
    output.rangeTimer.start();
    if (!transfer_->start(url, range, output.attempts > 1,
            std::chrono::duration_cast<std::chrono::milliseconds>(DownloadProgressTimeout).count(),
            [this](int status, const QByteArray& contentRange, QByteArrayView bytes) {
                return readDownload(status, contentRange, bytes);
            },
            [this, url](const CurlTransfer::Result& result) {
                finishDownload(url, result.status, result.redirect, result.stalled, result.code);
            }))
        fail(tr("无法启动 libcurl 下载。可以从 Autobuild 手动下载安装包。"), "start_transfer");
}

bool UpdateService::beginDownloadResponse(int status, const QByteArray& contentRange)
{
    auto& output = *download_;
    if (status == 200) {
        // A server that ignores Range is sending a new full copy.
        if (output.received > 0) {
            if (!output.file.resize(0) || !output.file.seek(0)) {
                output.writeFailed = true;
                return false;
            }
            output.received = 0;
            output.hash.reset();
        }
        output.responseEnd = installer_.size;
        return true;
    }
    if (status != 206) return false;
    static const QRegularExpression range(QStringLiteral("\\Abytes ([0-9]+)-([0-9]+)/([0-9]+)\\z"));
    const auto match = range.match(QString::fromLatin1(contentRange));
    if (!match.hasMatch()) return false;
    bool startOk = false, endOk = false, totalOk = false;
    const auto start = match.capturedView(1).toLongLong(&startOk);
    const auto end = match.capturedView(2).toLongLong(&endOk);
    const auto total = match.capturedView(3).toLongLong(&totalOk);
    if (!startOk || !endOk || !totalOk || start != output.received
        || start > end || end >= output.requestEnd || total != installer_.size
        || end - start + 1 < qMin(MinimumRangeBytes, output.requestEnd - start)) return false;
    output.responseEnd = end + 1;
    return true;
}

bool UpdateService::readDownload(int status, const QByteArray& contentRange, QByteArrayView bytes)
{
    auto& output = *download_;
    if (output.writeFailed || output.responseRejected) return false;
    if ((!output.responseEnd && !beginDownloadResponse(status, contentRange))
        || bytes.size() > output.responseEnd - output.received) {
        output.responseRejected = true;
        return false;
    }
    if (output.file.write(bytes.data(), bytes.size()) != bytes.size()) {
        output.writeFailed = true;
        return false;
    }
    output.received += bytes.size();
    output.hash.addData(bytes);
    scheduleDownloadProgress();
    return true;
}

void UpdateService::scheduleDownloadProgress()
{
    if (progressPending_) return;
    progressPending_ = true;
    // Slots can cancel or restart a download. Invoke them outside the libcurl callback.
    QTimer::singleShot(0, this, [this] {
        progressPending_ = false;
        if (!download_ || state_ != State::Downloading) return;
        const int progress = int(download_->received * 100 / installer_.size);
        const bool resumed = download_->retrying && !retryTimer_->isActive() && !reply_;
        if (resumed) {
            download_->retrying = false;
            message_ = tr("正在下载安装包…");
        }
        if (progress != percent_ || resumed) {
            percent_ = progress;
            emit changed();
        }
    });
}

void UpdateService::finishDownload(const QUrl& url, int status, const QUrl& redirect, bool stalled, int curlCode)
{
    auto& output = *download_;
    if (status >= 300 && status < 400) {
        const auto target = url.resolved(redirect);
        if (redirect.isEmpty() || !isMirrorUrl(target) || ++output.redirects > MaxDownloadRedirects) {
            fail(tr("镜像返回了无法使用的下载重定向。"), "download_redirect", status);
            return;
        }
        download(target);
        return;
    }
    const bool validResponse = output.responseEnd && !output.responseRejected;
    if (output.writeFailed) {
        fail(tr("写入安装包失败，请检查磁盘空间。"), "write_installer", status);
        return;
    }
    const qint64 rangeBytes = output.received - output.requestStart;
    if (validResponse && output.received == output.responseEnd && output.received < installer_.size) {
        if (output.responseEnd < output.requestEnd)
            output.rangeLimit = qMin(output.rangeLimit, rangeBytes);
        const qint64 estimated = rangeBytes * TargetRangeTimeMs / qMax(qint64(1), output.rangeTimer.elapsed());
        const qint64 smallest = qMin(output.rangeLimit, qMax(MinimumRangeBytes, output.rangeSize / 2));
        const qint64 largest = qMin(output.rangeLimit, output.rangeSize * 2);
        output.rangeSize = qBound(smallest, estimated, largest);
        output.attempts = 1;
        output.redirects = 0;
        download(url);
        return;
    }
    if (!validResponse || output.received != installer_.size) {
        // Use the bytes actually delivered before an incomplete range as a ceiling for this download.
        if (status == 206 && validResponse && rangeBytes > 0)
            output.rangeLimit = qMin(output.rangeLimit, qMax(MinimumRangeBytes, rangeBytes));
        output.rangeSize = qBound(MinimumRangeBytes, output.rangeSize / 2, output.rangeLimit);
        if (stalled)
            retryDownload(tr("%1 秒未收到新的安装包数据。").arg(DownloadProgressTimeout.count()), "transfer_stalled", status);
        else if (status != 0 && status != 200 && status != 206)
            retryDownload(tr("镜像下载请求失败（HTTP %1）。").arg(status), "transfer_http_error", status, curlCode);
        else
            retryDownload(tr("安装包传输中断或镜像响应不完整。"), "transfer_incomplete", status, curlCode);
        return;
    }
    if (output.hash.result() != installer_.sha256) {
        fail(tr("安装包 SHA-256 校验失败。请重新检查更新。"), "sha256_mismatch", status);
        return;
    }
    const QString path = stage_->filePath(filename_);
    if (!output.file.flush() || !output.file.rename(path)) {
        fail(tr("无法保存已下载的安装包。"), "save_installer");
        return;
    }
    downloadDeadline_->stop();
    download_.reset();
    percent_ = 100;
    installer_.path = path;
    qCInfo(lcUpdate) << "Update installer verified, build" << build_;
    if (managedUpdate_ || automaticRequest_) setState(State::Ready, readyMessage());
    else requestInstall(true);
}

void UpdateService::retryDownload(const QString& message, const char* reason, int status, int networkError)
{
    if (download_->attempts >= MaxDownloadAttempts || download_->received == installer_.size) {
        fail(tr("%1 可以重新检查更新或重试下载。").arg(message), reason, status, networkError);
        return;
    }
    qCWarning(lcUpdate) << "Retrying update download, build" << build_ << "attempt" << download_->attempts + 1
                       << "of" << MaxDownloadAttempts << "reason" << reason << "HTTP status" << status
                       << "transport code" << networkError;
    download_->retrying = true;
    retryTimer_->start(1000 * download_->attempts);
    setState(State::Downloading, tr("%1 正在重试下载（%2/%3）…")
        .arg(message).arg(download_->attempts + 1).arg(MaxDownloadAttempts));
}

void UpdateService::requestInstall(bool restartAfterInstall)
{
    qCInfo(lcUpdate) << "Preparing update installation, build" << build_ << "restart" << restartAfterInstall;
    setState(State::Preparing, tr("正在准备退出并安装…"));
    emit installRequested(restartAfterInstall);
}

void UpdateService::installationDeferred(const QString& message, const char* reason)
{
    if (state_ != State::Preparing) return;
    if (managedUpdate_) {
        fail(message, reason);
    } else {
        qCWarning(lcUpdate) << "Update installation deferred, build" << build_ << "reason" << reason;
        setState(State::Ready, message);
    }
}

void UpdateService::transferInstaller()
{
    stage_->setAutoRemove(false);
}
