#include "PluginManager.h"
#include "../ConfigManager/ConfigManager.h"
#include "../ThemeManager/ThemeManager.h"

#include <QHash>
#include <QJsonArray>
#include <algorithm>
#include <utility>

namespace
{
using namespace Qt::StringLiterals;
const auto courseBar = u"courseBarConfig"_s;
const auto components = u"components"_s;
const auto interception = u"windowInterceptionConfig"_s;
const auto sectionNames = {u"appearanceConfig"_s, courseBar, u"desktopCountdownConfig"_s,
                           u"reminderConfig"_s, interception, u"automaticUpdates"_s};
const auto builtins = {u"builtin/date"_s, u"builtin/courseView"_s, u"builtin/countdown"_s, u"builtin/textTip"_s};

QJsonObject ordinarySettings(const QJsonObject &data, const QString &plugin)
{
    QJsonObject result;
    for (const auto &name : sectionNames)
        result.insert(name, data.value(name));
    auto reminder = result.value(u"reminderConfig"_s).toObject();
    reminder.remove(u"audio"_s);
    result.insert(u"reminderConfig"_s, reminder);
    auto bar = result.value(courseBar).toObject();
    bar.remove(u"uiAccessEnabled"_s);
    // Preset contributions do not grant access to the user's local copies.
    bar.remove(u"appearance"_s);
    bar.remove(u"appearanceSource"_s);
    bar.remove(u"customAppearancePresets"_s);
    QJsonArray exposed;
    for (const auto &value : bar.value(components).toArray()) {
        const auto item = value.toObject();
        QJsonObject component;
        for (const auto &key : {u"typeId"_s, u"instanceId"_s, u"enabled"_s, u"text"_s, u"courseSpacing"_s})
            if (item.contains(key)) component.insert(key, item.value(key));
        if (item.value(u"typeId"_s).toString().startsWith(plugin + u'/'))
            component.insert(u"settings"_s, item.value(u"settings"_s));
        exposed.append(component);
    }
    bar.insert(components, exposed);
    result.insert(courseBar, bar);
    return result;
}

bool mergeFields(QJsonObject &target, const QJsonObject &changes, const QJsonObject &allowed,
                 const QString &path, QString &error)
{
    for (auto it = changes.begin(); it != changes.end(); ++it) {
        const auto schema = allowed.value(it.key());
        const auto field = path + it.key();
        if (schema.isUndefined() || schema.type() != it.value().type()) {
            error = u"无效或不允许的设置字段：%1"_s.arg(field);
            return false;
        }
        if (schema.isObject()) {
            auto section = target.value(it.key()).toObject();
            if (!mergeFields(section, it.value().toObject(), schema.toObject(), field + u'.', error))
                return false;
            target.insert(it.key(), section);
        } else {
            target.insert(it.key(), it.value());
        }
    }
    return true;
}

bool updateComponents(const QJsonArray &requested, const QJsonArray &existing, const QString &plugin,
                      const QMap<QString, QString> &known, QJsonArray &output, QString &error)
{
    QHash<QString, QJsonObject> previous;
    for (const auto &value : existing) {
        const auto item = value.toObject();
        previous.insert(item.value(u"instanceId"_s).toString(), item);
    }
    for (const auto &value : requested) {
        const auto input = value.toObject();
        const auto type = input.value(u"typeId"_s).toString();
        const auto id = input.value(u"instanceId"_s).toString();
        auto item = previous.value(id);
        const bool sameInstance = item.value(u"typeId"_s) == type;
        const bool own = type.startsWith(plugin + u'/');
        const auto invalid = [&] {
            error = u"无效的课程条组件或设置：%1"_s.arg(output.size());
            return false;
        };
        if (id.isEmpty() || (!std::count(builtins.begin(), builtins.end(), type) &&
                             !known.contains(type) && !sameInstance))
            return invalid();
        for (auto it = input.begin(); it != input.end(); ++it) {
            const auto key = it.key();
            const auto field = it.value();
            if ((key == u"typeId"_s || key == u"instanceId"_s || (key == u"text"_s && type == u"builtin/textTip"_s))
                    && field.isString()) continue;
            if (key == u"enabled"_s && field.isBool()) continue;
            if (key == u"courseSpacing"_s && type == u"builtin/courseView"_s && field.isDouble()) continue;
            if (key == u"settings"_s && own && field.isObject()) continue;
            return invalid();
        }
        if (!sameInstance) item = {{u"settings"_s, QJsonObject{}}};
        for (auto it = input.begin(); it != input.end(); ++it)
            item.insert(it.key(), it.value());
        output.append(item);
    }
    return true;
}

QJsonObject currentRevision()
{
    return {{u"revision"_s, QString::number(ConfigManager::instance().revision())}};
}
} // namespace

void PluginManager::requestSettings(const QString &plugin, const QJsonObject &permissions, const QString &method,
                                    const QJsonObject &args, Completion reply)
{
    const auto denied = [&] { reply(Plugins::error(u"PERMISSION_DENIED"_s, u"未授予此设置权限"_s), {}); };
    const auto invalid = [&](const QString &message) { reply(Plugins::error(u"INVALID_ARGUMENT"_s, message), {}); };
    const auto settings = permissions.value(u"settings"_s).toString();
    const auto restricted = permissions.value(u"restrictedSettings"_s).toString();
    auto &manager = ConfigManager::instance();
    if (method == u"settings.getConfig"_s) {
        const auto scope = args.value(u"scope"_s).toString();
        auto snapshot = currentRevision();
        if (scope == u"ordinary"_s) {
            if (settings != u"read-config"_s && settings != u"write-config"_s) return denied();
            snapshot.insert(u"config"_s, ordinarySettings(ConfigManager::encode(manager.config()).value(u"config"_s).toObject(), plugin));
        } else if (scope == u"restricted"_s) {
            if (restricted != u"read"_s && restricted != u"write"_s) return denied();
            if (previewMode_ || !restrictedSettingsSnapshot) {
                reply(Plugins::error(u"UNAVAILABLE"_s, u"当前宿主没有受限设置"_s), {});
                return;
            }
            auto config = restrictedSettingsSnapshot();
            QJsonArray plugins;
            for (const auto &record : records_) {
                const auto &manifest = record->manifest;
                if (!manifest.valid() || manifest.id != record->key) continue;
                const auto preference = manager.config().pluginConfig.plugins.value(manifest.id);
                plugins.append(QJsonObject{{u"id"_s, manifest.id}, {u"version"_s, manifest.version},
                    {u"fingerprint"_s, QString::fromLatin1(manifest.fingerprint)},
                    {u"enabled"_s, preference.enabled}, {u"state"_s, record->state}, {u"updatePending"_s, record->updatePending},
                    {u"permissions"_s, manifest.permissions}, {u"grantedPermissions"_s, preference.grantedPermissions},
                    {u"approved"_s, !preference.approvedVersion.isEmpty() && preference.grantedPermissions == manifest.permissions}});
            }
            config.insert(u"plugins"_s, plugins);
            config.insert(u"recoveryNextStart"_s, manager.config().pluginConfig.recoveryNextStart);
            snapshot.insert(u"config"_s, config);
        } else {
            return invalid(u"scope 必须为 ordinary 或 restricted"_s);
        }
        reply({}, snapshot);
        return;
    }

    const bool manage = method == u"settings.manage"_s;
    if (manage ? restricted != u"write"_s || previewMode_ : settings != u"write-config"_s) return denied();
    const auto op = args.value(u"op"_s).toString();
    if (manage && op.startsWith(u"cloud."_s) && manageHostSettings) {
        manageHostSettings(args, std::move(reply));
        return;
    }
    if (args.value(u"expectedRevision"_s) != currentRevision().value(u"revision"_s)) {
        reply(Plugins::error(u"CONFLICT"_s, u"设置已变化，请重新读取"_s), currentRevision());
        return;
    }
    if (manage) {
        if (op == u"plugin.authorize"_s || op == u"plugin.setEnabled"_s) {
            managePluginSettings(plugin, args, std::move(reply));
        } else if (manageHostSettings) {
            manageHostSettings(args, std::move(reply));
        } else {
            reply(Plugins::error(u"UNAVAILABLE"_s, u"当前宿主没有受限设置"_s), {});
        }
        return;
    }

    const auto requested = args.value(u"changes"_s);
    if (!requested.isObject()) return invalid(u"changes 必须为对象"_s);
    auto document = ConfigManager::encode(manager.config());
    auto data = document.value(u"config"_s).toObject();
    const auto previous = data;
    QString message;
    if (!mergeFields(data, requested.toObject(), ordinarySettings(previous, plugin), {}, message)) return invalid(message);
    auto bar = data.value(courseBar).toObject();
    const auto oldComponents = previous.value(courseBar).toObject().value(components).toArray();
    if (requested.toObject().value(courseBar).toObject().contains(components)) {
        QJsonArray updated;
        if (!updateComponents(bar.value(components).toArray(), oldComponents, plugin, componentTypes(), updated, message))
            return invalid(message);
        bar.insert(components, updated);
        data.insert(courseBar, bar);
    }
    if (requested.toObject().contains(interception)) {
        for (const auto &value : data.value(interception).toObject().value(u"rules"_s).toArray()) {
            const auto rule = value.toObject();
            for (auto it = rule.begin(); it != rule.end(); ++it)
                if (it.key() != u"exePath"_s && it.key() != u"className"_s && it.key() != u"titleContains"_s && it.key() != u"enabled"_s)
                    return invalid(u"未知的窗口拦截规则字段：%1"_s.arg(it.key()));
        }
    }
    document.insert(u"config"_s, data);
    Config candidate;
    if (!ConfigManager::decode(document, candidate, &message)) return invalid(message);
    QJsonObject changed;
    for (const auto &section : sectionNames)
        if (previous.value(section) != data.value(section)) changed.insert(section, data.value(section));
    const auto appearance = u"appearanceConfig"_s;
    if (changed.contains(appearance)) {
        auto updated = changed.value(appearance).toObject();
        if (updated.value(u"windowEffect"_s) == previous.value(appearance).toObject().value(u"windowEffect"_s))
            updated.remove(u"windowEffect"_s);
        changed.insert(appearance, updated);
    }
    if (!changed.isEmpty() && !manager.commit(candidate, &message)) {
        reply(Plugins::error(u"SAVE_FAILED"_s, message), {});
        return;
    }
    if (changed.contains(u"appearanceConfig"_s)) ThemeManager::instance().applyConfiguredTheme();
    message = !changed.isEmpty() && applyHostSettings ? applyHostSettings(changed) : QString();
    reply(message.isEmpty() ? QJsonObject{} : Plugins::error(u"APPLY_FAILED"_s, message), currentRevision());
}

void PluginManager::managePluginSettings(const QString &plugin, const QJsonObject &args, Completion reply)
{
    const auto target = args.value(u"pluginId"_s).toString();
    const auto record = records_.value(target);
    const bool authorize = args.value(u"op"_s) == u"plugin.authorize"_s;
    const auto flag = args.value(authorize ? u"granted"_s : u"enabled"_s);
    const auto fail = [&](const QString &code, const QString &message) { reply(Plugins::error(code, message), {}); };
    if (!flag.isBool() || !Plugins::validId(target)) return fail(u"INVALID_ARGUMENT"_s, u"插件 ID 或操作参数无效"_s);
    if (target == plugin) return fail(u"PERMISSION_DENIED"_s, u"插件不能修改自己的授权或启用状态"_s);
    if (!record || !record->manifest.valid() || record->key != target) return fail(u"NOT_FOUND"_s, u"目标插件不可用"_s);
    const auto &manifest = record->manifest;
    auto &manager = ConfigManager::instance();
    const auto preference = manager.config().pluginConfig.plugins.value(target);
    if (args.value(u"fingerprint"_s) != QString::fromLatin1(manifest.fingerprint) ||
        (!preference.activeRevision.isEmpty() && installedRevision(preference.activeRevision).fingerprint != manifest.fingerprint))
        return fail(u"CONFLICT"_s, u"目标插件版本变化，请重新读取"_s);
    const bool enabled = flag.toBool();
    if (record->state == u"停止中"_s || record->state == u"启动中"_s)
        return fail(u"BUSY"_s, u"目标插件正在启动或停止"_s);
    if (!enabled && pluginSettingsDirty && pluginSettingsDirty(target))
        return fail(u"EDITOR_DIRTY"_s, u"目标插件有未保存的编辑"_s);
    QString message;
    if (authorize && enabled) {
        if (!pin(record, false, &message, true)) return fail(u"SAVE_FAILED"_s, message);
        emit changed();
    } else if (authorize) {
        auto candidate = manager.config();
        auto &updated = candidate.pluginConfig.plugins[target];
        updated.enabled = false;
        updated.approvedVersion.clear();
        updated.grantedPermissions = {};
        if (!manager.commit(candidate, &message)) return fail(u"SAVE_FAILED"_s, message);
        if (record->runtime) stopRecord(record, false);
        emit changed();
    } else {
        if (enabled && (recovery_ || preference.approvedVersion.isEmpty() || preference.grantedPermissions != manifest.permissions))
            return fail(u"PERMISSION_DENIED"_s, u"目标插件尚未获批或宿主处于恢复模式"_s);
        if (!setEnabled(target, enabled, &message, true)) return fail(u"APPLY_FAILED"_s, message);
    }
    reply({}, currentRevision());
}
