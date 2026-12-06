#include "CloudSyncService.h"

#include "CloudEndpoint.h"
#include "../ConfigManager/ConfigManager.h"
#include "../Plugins/MarketPackageDownload.h"
#include "../Plugins/PluginWorkspace.h"
#include "../Update/CurlTransfer.h"

#include <QRegularExpression>
#include <QTimer>
#include <QUuid>

namespace {
bool hexId(const QString& value)
{
    static const QRegularExpression pattern(QStringLiteral("\\A[a-f0-9]{32}\\z"));
    return pattern.match(value).hasMatch();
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
    const auto allowed = [this, grant, epoch = pluginInstallEpoch_] {
        return epoch == pluginInstallEpoch_ && pluginInstallAllowed(grant);
    };
    const auto result = [this, token, id](const QString& status, const QString& reason = {}) {
        if (token == cycleToken_) sendOperationResult(token, id, status, reason);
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
    if (!pluginDownload_->start(Cloud::apiUrl(state_.origin, path), {}, false, 20000,
        [this, token, allowed, transfer](int status, const QByteArray&, QByteArrayView bytes) {
            return token == cycleToken_ && allowed() && status == 200 && transfer->write(bytes);
        },
        [this, token, id, grant, allowed, result, transfer, pending, plugin, version, sha](const CurlTransfer::Result& reply) {
            *pending = false;
            if (token != cycleToken_) return;
            if (!allowed())
                return result(QStringLiteral("failed"), tr("静默安装授权已停止。"));
            if (reply.stalled || reply.status != 200 || !transfer->verify(sha.toLatin1()))
                return result(QStringLiteral("failed"), tr("插件包下载失败或完整性校验未通过。"));
            transfer->file->close();
            const auto authorize = QStringLiteral("/device/operations/%1/authorize-plugin-install").arg(id);
            api_->postJson(Cloud::apiUrl(state_.origin, authorize), bearer(), {{QStringLiteral("grant"), grant}},
                [this, token, id, allowed, result, transfer, plugin, version](const CloudApi::Reply& reply) {
                    if (token != cycleToken_) return;
                    if (reply.status == 401) return handleUnauthorized();
                    if (!allowed())
                        return result(QStringLiteral("failed"), tr("静默安装授权已停止。"));
                    if (!reply.ok())
                        return result(QStringLiteral("failed"), reply.message.isEmpty()
                            ? tr("无法确认安装任务仍有效。") : reply.message);
                    auto* workspace = plugins_->workspace();
                    if (!plugins_->acceptingWork() || workspace->busy() || workspace->agentBusy())
                        return result(QStringLiteral("blocked"), tr("设备正在处理另一项插件操作。"));
                    QString error;
                    const auto reviewed = workspace->prepareInstall(transfer->file->fileName(), false, &error);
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
                    auto next = state_;
                    next.pluginInstallJournal = {{QStringLiteral("id"), id}, {QStringLiteral("plugin"), plugin},
                        {QStringLiteral("fingerprint"), QString::fromLatin1(manifest.fingerprint)}};
                    if (!persist(next, &error)) return finishCycle(token, error, backoffMs_);
                    if (!workspace->install(reviewed, false, [result](const QString& failure) {
                            result(failure.isEmpty() ? QStringLiteral("applied") : QStringLiteral("failed"), failure);
                        }, &error, hasPreference))
                        result(QStringLiteral("failed"), error);
                });
        }))
        return result(QStringLiteral("failed"), tr("无法开始下载插件包。"));

    QTimer::singleShot(120000, this, [this, token, pending, result] {
        if (token != cycleToken_ || !*pending) return;
        *pending = false;
        pluginDownload_->cancel();
        result(QStringLiteral("failed"), tr("插件包下载超时。"));
    });
}
