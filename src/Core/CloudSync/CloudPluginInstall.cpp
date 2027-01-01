#include "CloudSyncService.h"

#include "CloudEndpoint.h"
#include "../ConfigManager/ConfigManager.h"
#include "../Plugins/MarketPackageDownload.h"
#include "../Plugins/PluginWorkspace.h"
#include "../Update/CurlTransfer.h"

#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPointer>
#include <QRegularExpression>
#include <QTimer>
#include <QUuid>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
Q_LOGGING_CATEGORY(lcCloudInstall, "ctx.cloud.install")

constexpr int MaxDownloadRedirects = 5;

bool isRedirectStatus(int status)
{
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

bool isSafeRedirectTarget(const QUrl& current, const QUrl& rawRedirect, QUrl* resolved)
{
    if (rawRedirect.isEmpty()) return false;
    const QUrl target = current.resolved(rawRedirect);
    if (!target.isValid()) return false;
    const QString scheme = target.scheme().toLower();
    if (scheme != QLatin1String("http") && scheme != QLatin1String("https")) return false;
    if (current.scheme().compare(QLatin1String("https"), Qt::CaseInsensitive) == 0 &&
        scheme == QLatin1String("http"))
        return false;
    if (resolved) *resolved = target;
    return true;
}

QString sanitizeInstallUrl(const QUrl& url)
{
    return url.toString(QUrl::RemoveUserInfo | QUrl::RemoveQuery | QUrl::RemoveFragment);
}

bool hexId(const QString& value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    return pattern.match(value).hasMatch();
}

struct PackageReadLock
{
#ifdef Q_OS_WIN
    HANDLE handle = INVALID_HANDLE_VALUE;
    ~PackageReadLock() { if (handle != INVALID_HANDLE_VALUE) CloseHandle(handle); }
    bool acquire(const QString& path)
    {
        handle = CreateFileW(QDir::toNativeSeparators(path).toStdWString().c_str(),
                             GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                             FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
        if (handle == INVALID_HANDLE_VALUE) return false;
        BY_HANDLE_FILE_INFORMATION info{};
        if (!GetFileInformationByHandle(handle, &info) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ||
            (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
            CloseHandle(handle);
            handle = INVALID_HANDLE_VALUE;
            return false;
        }
        return true;
    }
#else
    bool acquire(const QString&) { return true; }
#endif
};

bool verifyPackageFile(const QString& path, qint64 expectedSize, const QByteArray& expectedSha)
{
    const QFileInfo info(path);
    if (!info.isFile() || info.isSymLink() || info.isJunction()) return false;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() != expectedSize) return false;
    QCryptographicHash hash(QCryptographicHash::Sha256);
    if (!hash.addData(&file) || file.error() != QFileDevice::NoError) return false;
    return hash.result().toHex() == expectedSha;
}
}

void CloudSyncService::setPluginManager(PluginManager* plugins)
{
    plugins_ = plugins;
}

bool CloudSyncService::setPluginInstallAllowed(bool allowed, QString* error)
{
    if (error) error->clear();
    if (!started_ || !lockHeld_ || !state_.bound() || pairing_ ||
        status_ == Cloud::Status::Corrupt || status_ == Cloud::Status::Revoked) {
        if (error) *error = tr("请先连接集控服务器。");
        return false;
    }
    if (allowed == !state_.pluginInstallGrant.isEmpty()) return true;
    auto next = state_;
    next.pluginInstallGrant = allowed ? QUuid::createUuid().toString(QUuid::Id128) : QString();
    if (!persist(next, error)) return false;
    if (state_.enabled && !inFlight_) scheduleNext(0);
    emit stateChanged();
    return true;
}

bool CloudSyncService::pluginInstallAllowed(const QString& grant) const
{
    return qtPluginInstallEnabled_ && state_.enabled && state_.bound() && !pairing_
        && hexId(grant) && grant == state_.pluginInstallGrant && plugins_ && !plugins_->recovery()
        && !ConfigManager::instance().config().pluginConfig.recoveryNextStart;
}

bool CloudSyncService::recoverPluginInstall(quint64 token)
{
    const auto journal = state_.pluginInstallJournal;
    if (journal.isEmpty() || !plugins_) return false;
    const auto id = journal.value(QStringLiteral("id")).toString();
    const auto plugin = journal.value(QStringLiteral("plugin")).toString();
    const auto fingerprint = journal.value(QStringLiteral("fingerprint")).toString().toLatin1();
    if (hexId(id) && Plugins::validId(plugin) && !fingerprint.isEmpty() &&
        plugins_->workspace()->installedFingerprint(plugin) == fingerprint) {
        sendOperationResult(token, id, QStringLiteral("applied"), {});
        return true;
    }
    // An incomplete workspace transaction was rolled back at startup. The
    // server can deliver the original task again while it is still valid.
    auto next = state_;
    next.pluginInstallJournal = {};
    QString error;
    if (persist(next, &error)) return false;
    finishCycle(token, error, backoffMs_);
    return true;
}

void CloudSyncService::executePluginInstall(quint64 token, const QString& id, const QJsonObject& task)
{
    const QString grant = state_.pluginInstallGrant;
    const QPointer<CloudSyncService> self(this);
    const auto allowed = [self, grant, epoch = pluginInstallEpoch_] {
        return self && epoch == self->pluginInstallEpoch_ && self->pluginInstallAllowed(grant);
    };
    const auto result = [self, token, id](const QString& status, const QString& reason = {}) {
        if (self && token == self->cycleToken_) self->sendOperationResult(token, id, status, reason);
    };
    if (!allowed())
        return result(QStringLiteral("failed"), tr("设备未授权静默安装，或插件处于恢复模式。"));

    const auto operation = task.value(QStringLiteral("operation")).toObject().value(QStringLiteral("plugin")).toObject();
    const auto package = task.value(QStringLiteral("plugin_package")).toObject();
    const auto plugin = operation.value(QStringLiteral("plugin_id")).toString();
    const auto release = operation.value(QStringLiteral("release_id")).toString();
    const auto version = package.value(QStringLiteral("package_version")).toString();
    const auto sha = package.value(QStringLiteral("sha256")).toString();
    const auto size = package.value(QStringLiteral("size")).toInteger();
    static const QRegularExpression shaPattern(QStringLiteral("\\A[a-f0-9]{64}\\z"));
    const auto path = QStringLiteral("/plugin-market/catalog/%1/releases/%2/download").arg(plugin, release);
    if (!Plugins::validId(plugin) || !hexId(release) || package.value(QStringLiteral("id")).toString() != release ||
        version.isEmpty() || size <= 0 || size > Plugins::maxMarketPackage || !shaPattern.match(sha).hasMatch() ||
        package.value(QStringLiteral("download_path")).toString() != QStringLiteral("/api/v1") + path)
        return result(QStringLiteral("failed"), tr("服务器返回的安装包信息无效。"));

    auto transfer = std::make_shared<Plugins::MarketPackageDownload>(size);
    if (!transfer->file->open())
        return result(QStringLiteral("failed"), tr("无法创建插件包临时文件。"));
    if (!pluginDownload_) pluginDownload_ = std::make_unique<CurlTransfer>();
    const auto pending = std::make_shared<bool>(true);
    struct InstallAttempt {
        std::function<void(const QUrl&, int)> run;
    };
    const auto attempt = std::make_shared<InstallAttempt>();
    const std::weak_ptr<InstallAttempt> weakAttempt = attempt;
    attempt->run = [self, weakAttempt, token, id, grant, allowed, result, transfer, pending,
                    plugin, version, sha, size](const QUrl& currentUrl, int redirects) {
        const auto selfAttempt = weakAttempt.lock();
        if (!selfAttempt || !self) return;
        if (!self->pluginDownload_->start(currentUrl, {}, false, 20000,
            [self, token, allowed, transfer](int status, const QByteArray&, QByteArrayView bytes) {
                return self && token == self->cycleToken_ && allowed() && status == 200 && transfer->write(bytes);
            },
            [self, selfAttempt, token, id, grant, allowed, result, transfer, pending,
             plugin, version, sha, size, currentUrl, redirects](const CurlTransfer::Result& reply) {
                if (!self || token != self->cycleToken_) {
                    selfAttempt->run = {};
                    *pending = false;
                    return;
                }
                if (!allowed()) {
                    selfAttempt->run = {};
                    *pending = false;
                    return result(QStringLiteral("failed"), tr("静默安装授权已停止。"));
                }
                if (!reply.stalled && isRedirectStatus(reply.status)) {
                    QUrl target;
                    if (redirects >= MaxDownloadRedirects || !isSafeRedirectTarget(currentUrl, reply.redirect, &target)) {
                        qCWarning(lcCloudInstall) << "Rejected plugin install redirect from"
                                                  << sanitizeInstallUrl(currentUrl)
                                                  << "status=" << reply.status
                                                  << "redirects=" << redirects;
                        selfAttempt->run = {};
                        *pending = false;
                        return result(QStringLiteral("failed"), tr("插件包下载重定向无效或次数过多。"));
                    }
                    if (!transfer->reset()) {
                        qCWarning(lcCloudInstall) << "Failed to reset temporary file before redirect";
                        selfAttempt->run = {};
                        *pending = false;
                        return result(QStringLiteral("failed"), tr("无法重置插件包临时文件。"));
                    }
                    qCInfo(lcCloudInstall) << "Following plugin install redirect" << (redirects + 1)
                                           << "from" << sanitizeInstallUrl(currentUrl)
                                           << "to" << sanitizeInstallUrl(target);
                    selfAttempt->run(target, redirects + 1);
                    return;
                }
                selfAttempt->run = {};
                *pending = false;
                if (reply.stalled || reply.code != CURLE_OK || reply.status != 200 || !transfer->verify(sha.toLatin1())) {
                    qCWarning(lcCloudInstall) << "Plugin install download failed:" << plugin << version
                                              << "url=" << sanitizeInstallUrl(currentUrl)
                                              << "stalled=" << reply.stalled
                                              << "status=" << reply.status
                                              << "code=" << int(reply.code)
                                              << "error=" << reply.error;
                    if (reply.stalled)
                        return result(QStringLiteral("failed"), tr("插件包下载超时。"));
                    if (reply.status != 0 && reply.status != 200)
                        return result(QStringLiteral("failed"), tr("插件包下载请求失败（HTTP %1）。").arg(reply.status));
                    if (reply.code != CURLE_OK)
                        return result(QStringLiteral("failed"), tr("插件包下载失败（错误码 %1）。").arg(int(reply.code)));
                    return result(QStringLiteral("failed"), tr("插件包下载失败或完整性校验未通过。"));
                }
                transfer->file->close();
                const auto authorize = QStringLiteral("/device/operations/%1/authorize-plugin-install").arg(id);
                self->api_->postJson(Cloud::apiUrl(self->state_.origin, authorize), self->bearer(), {{QStringLiteral("grant"), grant}},
                    [self, token, id, allowed, result, transfer, plugin, version, sha, size](const CloudApi::Reply& authReply) {
                        if (!self || token != self->cycleToken_) return;
                        if (authReply.status == 401) return self->handleUnauthorized();
                        if (!allowed())
                            return result(QStringLiteral("failed"), tr("静默安装授权已停止。"));
                        if (!authReply.ok())
                            return result(QStringLiteral("failed"), authReply.message.isEmpty()
                                ? tr("无法确认安装任务仍有效。") : authReply.message);
                        auto* workspace = self->plugins_->workspace();
                        if (!self->plugins_->acceptingWork() || workspace->busy() || workspace->agentBusy())
                            return result(QStringLiteral("blocked"), tr("设备正在处理另一项插件操作。"));
                        const QString packagePath = transfer->file->fileName();
                        PackageReadLock readLock;
                        if (!readLock.acquire(packagePath) || !verifyPackageFile(packagePath, size, sha.toLatin1()))
                            return result(QStringLiteral("failed"), tr("插件包在授权期间发生变化或校验未通过。"));
                        QString error;
                        const auto reviewed = workspace->prepareInstall(packagePath, false, &error);
                        if (!reviewed.package.directory)
                            return result(QStringLiteral("failed"), error);
                        const auto& manifest = reviewed.package.manifest;
                        if (manifest.id != plugin || manifest.version != version)
                            return result(QStringLiteral("failed"), tr("插件清单与市场发布不一致。"));
                        if (reviewed.replacing) {
                            if (workspace->installedFingerprint(plugin) == manifest.fingerprint)
                                return result(QStringLiteral("applied"), tr("相同插件包已安装。"));
                            return result(QStringLiteral("conflict"), tr("设备已有不同的插件包，请在本机处理替换。"));
                        }
                        const bool hasPreference = ConfigManager::instance().config().pluginConfig.plugins.contains(plugin);
                        auto next = self->state_;
                        next.pluginInstallJournal = {{QStringLiteral("id"), id}, {QStringLiteral("plugin"), plugin},
                            {QStringLiteral("fingerprint"), QString::fromLatin1(manifest.fingerprint)}};
                        if (!self->persist(next, &error)) return self->finishCycle(token, error, self->backoffMs_);
                        if (!workspace->install(reviewed, false, [result](const QString& failure) {
                                result(failure.isEmpty() ? QStringLiteral("applied") : QStringLiteral("failed"), failure);
                            }, &error, hasPreference))
                            result(QStringLiteral("failed"), error);
                    });
            })) {
            qCWarning(lcCloudInstall) << "Failed to start libcurl download for" << plugin << version
                                      << "url=" << sanitizeInstallUrl(currentUrl);
            selfAttempt->run = {};
            *pending = false;
            return result(QStringLiteral("failed"), tr("无法开始下载插件包。"));
        }
    };
    attempt->run(Cloud::apiUrl(state_.origin, path), 0);

    QTimer::singleShot(120000, this, [self, token, pending, result] {
        if (!self || token != self->cycleToken_ || !*pending) return;
        *pending = false;
        self->pluginDownload_->cancel();
        result(QStringLiteral("failed"), tr("插件包下载超时。"));
    });
}
