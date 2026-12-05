#include "AppComposer.h"
#include "../Agent/AgentService.h"
#include "../CloudSync/CloudEndpoint.h"
#include "../CloudSync/CloudSyncService.h"
#include "../ThemeManager/ThemeManager.h"
#include "../WindowInterception/WindowInterceptionService.h"
#include "../../DesktopCountdown/DesktopCountdown.h"
#include "../../SettingsWindow/SettingsWindow.h"
#include "../../Utils/UiAccess/UiAccess.h"

#include <QFileInfo>
#include <optional>
#include <utility>

namespace
{
using namespace Qt::StringLiterals;

QJsonObject revision(quint64 value)
{
    return {{u"revision"_s, QString::number(value)}};
}

QJsonObject cloudSettings(const CloudSyncService& cloud)
{
    const auto snapshot = cloud.snapshot();
    return {{u"revision"_s, QString::number(cloud.settingsRevision())}, {u"origin"_s, Cloud::normalizeOrigin(snapshot.origin)},
            {u"enabled"_s, snapshot.enabled}, {u"busy"_s, snapshot.busy},
            {u"bound"_s, !snapshot.deviceId.isEmpty()}, {u"hasCredential"_s, snapshot.hasCredential},
            {u"profileId"_s, snapshot.cloudProfileExists ? snapshot.cloudProfileId : QString()}};
}

bool validProvider(const QJsonObject& provider)
{
    if ((!provider.value(u"id"_s).isUndefined() && !provider.value(u"id"_s).isString()) ||
        !provider.value(u"name"_s).isString() || !provider.value(u"preset"_s).isString() ||
        !provider.value(u"baseUrl"_s).isString() || !provider.value(u"models"_s).isArray()) return false;
    for (const auto& value : provider.value(u"models"_s).toArray()) {
        const auto model = value.toObject();
        const auto window = model.value(u"contextWindow"_s);
        if (!model.value(u"id"_s).isString() || !model.value(u"name"_s).isString() ||
            !window.isDouble() || window.toInt(-1) < 0) return false;
    }
    return true;
}
}

QJsonObject AppComposer::pluginRestrictedSettings() const
{
    const auto& config = ConfigManager::instance().config();
    QJsonArray profiles;
    for (const auto& profile : ProfileManager::instance().listProfiles())
        profiles.append(QJsonObject{{u"id"_s, profile.id}, {u"name"_s, profile.name},
                                     {u"valid"_s, profile.isValid()}, {u"current"_s, profile.current}});
    QJsonArray providers;
    for (const auto& provider : AgentService::providers()) {
        auto item = provider.toJson();
        const auto connection = provider.connection();
        if (connection.endpoint().isEmpty()) item.insert(u"baseUrl"_s, QString());
        item.insert(u"hasApiKey"_s, !AgentService::storedKey(connection).isEmpty());
        providers.append(item);
    }
    auto paths = AgentService::workspaces();
    auto defaultPath = AgentService::defaultWorkspace();
    if (!config.agentConfig.contains(u"workspaces"_s) && !config.agentConfig.contains(u"defaultWorkspace"_s)) {
        const auto canonical = QFileInfo(QDir::homePath()).canonicalFilePath();
        defaultPath = canonical.isEmpty() ? QDir::cleanPath(QDir::homePath()) : canonical;
        paths.append(defaultPath);
    }
    const auto model = AgentService::defaultModel();
    const QJsonObject agent{{u"providers"_s, providers}, {u"defaultProvider"_s, model.id}, {u"defaultModel"_s, model.model},
        {u"workspaces"_s, QJsonArray::fromStringList(paths)}, {u"defaultWorkspace"_s, defaultPath},
        {u"saveHistory"_s, config.agentConfig.value(u"saveHistory"_s).toBool(true)}};
    return {{u"profileId"_s, config.profileName}, {u"profiles"_s, profiles},
            {u"uiAccessEnabled"_s, config.courseBarConfig.uiAccessEnabled}, {u"uiAccessActive"_s, UiAccess::enabled()},
            {u"agent"_s, agent}, {u"cloud"_s, cloudSettings(*cloud_)}};
}

QString AppComposer::applyPluginHostSettings(const QJsonObject& changed)
{
    QStringList errors;
    if (changed.value(u"appearanceConfig"_s).toObject().contains(u"windowEffect"_s)) {
        const auto effect = ConfigManager::instance().config().appearanceConfig.windowEffect;
        const auto reason = ThemeManager::instance().windowEffectUnavailableReason(effect);
        if (!reason.isEmpty()) errors.append(reason);
    }
    if (changed.contains(u"desktopCountdownConfig"_s) && desktopCountdown_) desktopCountdown_->reloadConfig();
    if (changed.contains(u"windowInterceptionConfig"_s) && windowInterception_) {
        QString error;
        if (!windowInterception_->reloadFromConfig(&error)) errors.append(error);
    }
    return errors.join(u'\n');
}

void AppComposer::managePluginHostSettings(const QJsonObject& args,
                                          std::function<void(const QJsonObject&, const QJsonValue&)> reply)
{
    auto& manager = ConfigManager::instance();
    const auto op = args.value(u"op"_s).toString();
    const auto fail = [&](const QString& code, const QString& message) {
        reply(Plugins::error(code, message), revision(manager.revision()));
    };
    const auto invalid = [&] { fail(u"INVALID_ARGUMENT"_s, tr("未知的管理操作或参数无效")); };
    QString message;
    if (op.startsWith(u"cloud."_s)) {
        const auto status = [&] { return cloudSettings(*cloud_); };
        const auto failCloud = [&](const QString& code, const QString& error) {
            reply(Plugins::error(code, error), status());
        };
        if (args.value(u"expectedRevision"_s) != status().value(u"revision"_s))
            return failCloud(u"CONFLICT"_s, tr("集控设置已变化，请重新读取"));
        if (cloud_->busy()) return failCloud(u"BUSY"_s, tr("集控正在执行另一项操作"));
        if (op == u"cloud.pair"_s && args.value(u"code"_s).isString()) {
            const auto code = args.value(u"code"_s).toString();
            auto normalized = code.trimmed();
            normalized.remove(u' ');
            if (normalized.size() != 12) return failCloud(u"INVALID_ARGUMENT"_s, tr("配对码应为 12 位字符"));
            auto* cloud = cloud_.get();
            cloud->pair(code, [cloud, reply = std::move(reply)](bool ok, const QString& error) {
                reply(ok ? QJsonObject{} : Plugins::error(u"APPLY_FAILED"_s, error), cloudSettings(*cloud));
            });
            return;
        }
        bool saved = false;
        if (op == u"cloud.setOrigin"_s && args.value(u"origin"_s).isString()) {
            if (!cloud_->snapshot().deviceId.isEmpty())
                return failCloud(u"INVALID_ARGUMENT"_s, tr("已绑定设备，请先解除绑定再修改服务器地址"));
            const auto origin = Cloud::normalizeOrigin(args.value(u"origin"_s).toString(), &message);
            if (origin.isEmpty()) return failCloud(u"INVALID_ARGUMENT"_s, message);
            saved = cloud_->setOrigin(origin, &message);
        } else if (op == u"cloud.setEnabled"_s && args.value(u"enabled"_s).isBool()) {
            saved = cloud_->setEnabled(args.value(u"enabled"_s).toBool(), &message);
        } else if (op == u"cloud.unbind"_s) {
            saved = cloud_->unbind(&message);
        } else {
            return failCloud(u"INVALID_ARGUMENT"_s, tr("未知的集控操作或参数无效"));
        }
        if (!saved) return failCloud(u"SAVE_FAILED"_s, message);
        reply({}, status());
        return;
    }

    if (op == u"profile.select"_s || op == u"uiAccess.set"_s || op == u"plugin.recover"_s) {
        QString profileId;
        std::optional<bool> uiAccess;
        const bool recovery = op == u"plugin.recover"_s;
        if (op == u"profile.select"_s) {
            profileId = args.value(u"profileId"_s).toString();
            Profile target;
            if (profileId.isEmpty() || !ProfileManager::instance().readProfile(profileId, target, &message))
                return fail(u"INVALID_ARGUMENT"_s, message.isEmpty() ? tr("档案 ID 无效") : message);
            if (QFileInfo(ProfileManager::instance().filePath()).completeBaseName().compare(profileId, Qt::CaseInsensitive) == 0) {
                reply({}, revision(manager.revision()));
                return;
            }
        } else if (op == u"uiAccess.set"_s) {
            if (!args.value(u"enabled"_s).isBool()) return invalid();
            if (!UiAccess::supported()) return fail(u"UNAVAILABLE"_s, tr("当前环境不支持增强置顶"));
            uiAccess = args.value(u"enabled"_s).toBool();
            if (*uiAccess == manager.config().courseBarConfig.uiAccessEnabled && *uiAccess == UiAccess::enabled()) {
                reply({}, revision(manager.revision()));
                return;
            }
        }
        if (!prepareRestart_) return fail(u"UNAVAILABLE"_s, tr("当前运行模式不支持重启"));
        if ((settingsWindow_ && settingsWindow_->hasUnsavedInput()) || (plugins_->editorDirty && plugins_->editorDirty()))
            return fail(u"EDITOR_DIRTY"_s, tr("有未保存的设置或档案编辑"));
        const auto blocked = managedExitBlockReason();
        if (!blocked.isEmpty()) return fail(u"BUSY"_s, blocked);
        message = managedRestart(profileId, uiAccess, recovery, true);
        if (!message.isEmpty()) return fail(u"APPLY_FAILED"_s, message);
        auto result = revision(manager.revision());
        result.insert(u"restartAccepted"_s, true);
        reply({}, result);
        return;
    }

    if (!op.startsWith(u"agent."_s)) return invalid();
    if (agent_ && agent_->busy()) return fail(u"BUSY"_s, tr("AI Agent 正在执行任务"));
    if (settingsWindow_ && settingsWindow_->hasUnsavedAgentInput())
        return fail(u"EDITOR_DIRTY"_s, tr("Agent 设置中有未保存的供应商编辑"));
    bool saved = false;
    auto result = QJsonObject{};
    if (op == u"agent.saveProvider"_s) {
        const auto value = args.value(u"provider"_s).toObject();
        const auto key = args.value(u"apiKey"_s);
        if (!validProvider(value) || (!key.isString() && !key.isUndefined())) return invalid();
        auto provider = AgentProvider::fromJson(value);
        saved = agentService()->saveProvider(provider, key.toString(), &message);
        if (saved) result.insert(u"providerId"_s, provider.id);
    } else if (op == u"agent.removeProvider"_s && args.value(u"providerId"_s).isString()) {
        saved = agentService()->removeProvider(args.value(u"providerId"_s).toString(), &message);
    } else if (op == u"agent.setProviderKey"_s && args.value(u"providerId"_s).isString() && args.value(u"apiKey"_s).isString()) {
        saved = agentService()->setProviderKey(args.value(u"providerId"_s).toString(), args.value(u"apiKey"_s).toString(), &message);
    } else if (op == u"agent.setDefaultModel"_s && args.value(u"providerId"_s).isString() && args.value(u"modelId"_s).isString()) {
        saved = agentService()->setDefaultModel(args.value(u"providerId"_s).toString(), args.value(u"modelId"_s).toString(), &message);
    } else if (op == u"agent.setSaveHistory"_s && args.value(u"enabled"_s).isBool()) {
        saved = agentService()->setSaveHistory(args.value(u"enabled"_s).toBool(), &message);
    } else if (op == u"agent.setWorkspaces"_s && args.value(u"paths"_s).isArray() && args.value(u"defaultPath"_s).isString()) {
        QStringList paths;
        for (const auto& value : args.value(u"paths"_s).toArray()) {
            const QFileInfo info(value.toString());
            if (info.isRelative() || !info.isDir() || paths.contains(value.toString())) return invalid();
            paths.append(value.toString());
        }
        const auto defaultPath = args.value(u"defaultPath"_s).toString();
        if (!defaultPath.isEmpty() && !paths.contains(defaultPath)) return invalid();
        saved = agentService()->setWorkspaces(paths, defaultPath, &message);
    } else {
        return invalid();
    }
    if (!saved) return fail(u"APPLY_FAILED"_s, message);
    result.insert(u"revision"_s, QString::number(manager.revision()));
    reply({}, result);
}
