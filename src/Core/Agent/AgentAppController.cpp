#include "AgentAppController.h"

#include "../CloudSync/CloudEndpoint.h"
#include "../CloudSync/CloudSyncService.h"
#include "../ConfigManager/ConfigManager.h"
#include "../Model/Profile.h"
#include "../ProfileManager/ProfileExchange.h"
#include "../ThemeManager/ThemeManager.h"
#include "../Update/UpdateService.h"
#include "../WindowInterception/WindowInterceptionService.h"
#include "../../Utils/UiAccess/UiAccess.h"

#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QScreen>
#include <QSet>
#include <QUuid>

namespace
{
using namespace Qt::StringLiterals;

bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

QString themeModeName(AppearanceThemeMode mode)
{
    switch (mode) {
    case AppearanceThemeMode::System: return u"system"_s;
    case AppearanceThemeMode::Light: return u"light"_s;
    case AppearanceThemeMode::Dark: return u"dark"_s;
    }
    return u"system"_s;
}

QString windowEffectName(AppearanceWindowEffect effect)
{
    switch (effect) {
    case AppearanceWindowEffect::Normal: return u"normal"_s;
    case AppearanceWindowEffect::ElaMica: return u"elaMica"_s;
    case AppearanceWindowEffect::Mica: return u"mica"_s;
    case AppearanceWindowEffect::MicaAlt: return u"micaAlt"_s;
    case AppearanceWindowEffect::Acrylic: return u"acrylic"_s;
    case AppearanceWindowEffect::DwmBlur: return u"dwmBlur"_s;
    }
    return u"mica"_s;
}

QString updateStateName(UpdateService::State state)
{
    using State = UpdateService::State;
    switch (state) {
    case State::Idle: return u"idle"_s;
    case State::Checking: return u"checking"_s;
    case State::Current: return u"current"_s;
    case State::Available: return u"available"_s;
    case State::Downloading: return u"downloading"_s;
    case State::Ready: return u"ready"_s;
    case State::Preparing: return u"preparing"_s;
    case State::Failed: return u"failed"_s;
    }
    return u"idle"_s;
}

QString cloudStatusName(Cloud::Status status)
{
    switch (status) {
    case Cloud::Status::Unbound: return u"unbound"_s;
    case Cloud::Status::Pairing: return u"pairing"_s;
    case Cloud::Status::Connected: return u"connected"_s;
    case Cloud::Status::Paused: return u"paused"_s;
    case Cloud::Status::Syncing: return u"syncing"_s;
    case Cloud::Status::Revoked: return u"revoked"_s;
    case Cloud::Status::Corrupt: return u"corrupt"_s;
    case Cloud::Status::Locked: return u"locked"_s;
    case Cloud::Status::Error: return u"error"_s;
    }
    return u"unbound"_s;
}

QJsonObject appearanceJson(const AppearanceConfig &appearance)
{
    auto &theme = ThemeManager::instance();
    QJsonArray effects;
    for (const auto effect : {AppearanceWindowEffect::Normal, AppearanceWindowEffect::ElaMica,
                              AppearanceWindowEffect::Mica, AppearanceWindowEffect::MicaAlt,
                              AppearanceWindowEffect::Acrylic, AppearanceWindowEffect::DwmBlur}) {
        const auto reason = theme.windowEffectUnavailableReason(effect);
        effects.append(QJsonObject{{u"id"_s, windowEffectName(effect)},
                                   {u"available"_s, reason.isEmpty()},
                                   {u"unavailableReason"_s, reason}});
    }
    return {{u"themeColor"_s, appearance.themeColor},
            {u"themeMode"_s, themeModeName(appearance.themeMode)},
            {u"windowEffect"_s, windowEffectName(appearance.windowEffect)},
            {u"effectiveWindowEffect"_s, windowEffectName(theme.effectiveWindowEffect())},
            {u"availableWindowEffects"_s, effects}};
}

QString componentTypeId(const CourseBarComponentConfig &config)
{
    switch (config.type) {
    case CourseBarComponentType::Date: return u"builtin/date"_s;
    case CourseBarComponentType::CourseView: return u"builtin/courseView"_s;
    case CourseBarComponentType::Countdown: return u"builtin/countdown"_s;
    case CourseBarComponentType::TextTip: return u"builtin/textTip"_s;
    case CourseBarComponentType::Plugin: return config.typeId;
    }
    return {};
}

QJsonObject courseBarJson(const CourseBarConfig &bar, const std::function<QMap<QString, QString>()> &componentTypes)
{
    QJsonArray components;
    for (const auto &component : bar.components) {
        QJsonObject item{{u"typeId"_s, componentTypeId(component)},
                         {u"instanceId"_s, component.instanceId},
                         {u"enabled"_s, component.enabled},
                         {u"keepVisibleWhenCollapsed"_s, component.keepVisibleWhenCollapsed}};
        if (component.type == CourseBarComponentType::TextTip)
            item.insert(u"text"_s, component.text);
        if (component.type == CourseBarComponentType::CourseView)
            item.insert(u"courseSpacing"_s, component.courseSpacing);
        if (!component.settings.isEmpty() || component.type == CourseBarComponentType::Plugin)
            item.insert(u"settings"_s, component.settings);
        components.append(item);
    }
    QJsonObject availableTypes;
    if (componentTypes) {
        const auto types = componentTypes();
        for (auto it = types.cbegin(); it != types.cend(); ++it)
            availableTypes.insert(it.key(), it.value());
    } else {
        availableTypes.insert(u"builtin/date"_s, u"内置 · 日期"_s);
        availableTypes.insert(u"builtin/courseView"_s, u"内置 · 课程查看"_s);
        availableTypes.insert(u"builtin/countdown"_s, u"内置 · 倒计时"_s);
        availableTypes.insert(u"builtin/textTip"_s, u"内置 · 文本提示"_s);
    }
    return {{u"enable"_s, bar.enable},
            {u"uiAccessEnabled"_s, bar.uiAccessEnabled},
            {u"uiAccessEffective"_s, UiAccess::enabled()},
            {u"uiAccessSupported"_s, UiAccess::supported()},
            {u"height"_s, bar.height},
            {u"componentSpacing"_s, bar.componentSpacing},
            {u"components"_s, components},
            {u"availableComponentTypes"_s, availableTypes}};
}

QJsonObject desktopCountdownJson(const DesktopCountdownConfig &desktop)
{
    return {{u"enable"_s, desktop.enable},
            {u"targetDateTime"_s, desktop.targetDateTime.isValid()
                ? desktop.targetDateTime.toLocalTime().toString(u"yyyy-MM-ddTHH:mm:ss"_s)
                : QString()},
            {u"labelTag"_s, desktop.labelTag},
            {u"englishTag"_s, desktop.englishTag},
            {u"showMilliseconds"_s, desktop.showMilliseconds},
            {u"screenName"_s, desktop.screenName},
            {u"useLegacyPlacement"_s, desktop.useLegacyPlacement},
            {u"rightMargin"_s, desktop.rightMargin},
            {u"bottomMargin"_s, desktop.bottomMargin},
            {u"scalePercent"_s, desktop.scalePercent}};
}

QJsonArray screensJson()
{
    QJsonArray screens;
    const auto *primary = QGuiApplication::primaryScreen();
    for (const auto *screen : QGuiApplication::screens()) {
        const auto geo = screen->geometry();
        const auto avail = screen->availableGeometry();
        screens.append(QJsonObject{
            {u"name"_s, screen->name()},
            {u"primary"_s, screen == primary},
            {u"geometry"_s, QJsonObject{{u"x"_s, geo.x()}, {u"y"_s, geo.y()}, {u"width"_s, geo.width()}, {u"height"_s, geo.height()}}},
            {u"availableGeometry"_s, QJsonObject{{u"x"_s, avail.x()}, {u"y"_s, avail.y()}, {u"width"_s, avail.width()}, {u"height"_s, avail.height()}}}});
    }
    return screens;
}

QJsonObject windowInterceptionJson(const Config &config, const WindowInterceptionService *service)
{
    QJsonArray rules;
    const auto &list = service ? service->rules() : config.windowInterceptionConfig.rules;
    for (int i = 0; i < list.size(); ++i) {
        const auto &rule = list.at(i);
        rules.append(QJsonObject{{u"index"_s, i},
                                 {u"exePath"_s, rule.exePath},
                                 {u"className"_s, rule.className},
                                 {u"titleContains"_s, rule.titleContains},
                                 {u"enabled"_s, rule.enabled}});
    }
    return {{u"supported"_s, service ? service->supported() : false},
            {u"monitoringError"_s, service ? service->monitoringError() : QString()},
            {u"lastError"_s, service ? service->lastError() : QString()},
            {u"rules"_s, rules}};
}

QJsonArray desktopWindowsJson(WindowInterceptionService *service, QString *error)
{
    if (!service) {
        fail(error, u"窗口拦截服务不可用"_s);
        return {};
    }
    QString err;
    const auto list = service->windows(&err);
    if (!err.isEmpty()) {
        fail(error, err);
        return {};
    }
    QJsonArray result;
    for (const auto &w : list) {
        result.append(QJsonObject{{u"handle"_s, QString::number(w.handle)},
                                  {u"processId"_s, qint64(w.processId)},
                                  {u"title"_s, w.title},
                                  {u"exePath"_s, w.exePath},
                                  {u"className"_s, w.className},
                                  {u"visible"_s, w.visible},
                                  {u"hiddenByUs"_s, w.hiddenByUs}});
    }
    return result;
}

QJsonObject updatesJson(const Config &config, const UpdateService *update)
{
    QJsonObject obj{{u"automaticUpdates"_s, config.automaticUpdates},
                    {u"currentBuild"_s, UpdateService::currentBuild()}};
    if (!update) {
        obj.insert(u"supported"_s, false);
        return obj;
    }
    obj.insert(u"supported"_s, update->supported());
    obj.insert(u"managedUpdate"_s, update->managedUpdate());
    obj.insert(u"state"_s, updateStateName(update->state()));
    obj.insert(u"availableBuild"_s, update->availableBuild());
    obj.insert(u"percent"_s, update->percent());
    obj.insert(u"message"_s, update->message());
    obj.insert(u"notes"_s, update->notes());
    obj.insert(u"readyToInstallOnQuit"_s, update->readyToInstallOnQuit());
    return obj;
}

QJsonObject cloudJson(const CloudSyncService *cloud)
{
    if (!cloud) return {{u"available"_s, false}};
    const auto snap = cloud->snapshot();
    QJsonObject channels;
    for (auto it = snap.channels.cbegin(); it != snap.channels.cend(); ++it) {
        channels.insert(it.key(), QJsonObject{
            {u"appliedGeneration"_s, it->appliedGeneration},
            {u"appliedVersionId"_s, it->appliedVersionId},
            {u"lastGeneration"_s, it->lastGeneration},
            {u"result"_s, it->result},
            {u"reason"_s, it->reason},
            {u"at"_s, it->at.isValid() ? it->at.toString(Qt::ISODate) : QString()}});
    }
    return {{u"available"_s, true},
            {u"status"_s, cloudStatusName(snap.status)},
            {u"origin"_s, snap.origin},
            {u"enabled"_s, snap.enabled},
            {u"busy"_s, snap.busy},
            {u"deviceName"_s, snap.deviceName},
            {u"deviceId"_s, snap.deviceId},
            {u"hasCredential"_s, snap.hasCredential},
            {u"cloudProfileId"_s, snap.cloudProfileId},
            {u"cloudProfileName"_s, snap.cloudProfileName},
            {u"cloudProfileExists"_s, snap.cloudProfileExists},
            {u"cloudProfileCurrent"_s, snap.cloudProfileCurrent},
            {u"lastSyncAt"_s, snap.lastSyncAt.isValid() ? snap.lastSyncAt.toString(Qt::ISODate) : QString()},
            {u"lastError"_s, snap.lastError},
            {u"channels"_s, channels}};
}

bool intField(const QJsonObject &obj, const QString &key, int minimum, int maximum, int &target,
              QString *error, const QString &path)
{
    const auto value = obj.value(key);
    if (!value.isDouble() || value.toDouble() != value.toInt())
        return fail(error, u"[INVALID_ARGUMENT] %1.%2 必须为整数"_s.arg(path, key));
    const int parsed = value.toInt();
    if (parsed < minimum || parsed > maximum)
        return fail(error, u"[INVALID_ARGUMENT] %1.%2 必须在 %3～%4 之间"_s.arg(path, key).arg(minimum).arg(maximum));
    target = parsed;
    return true;
}

bool applyAppearancePatch(const QJsonObject &patch, AppearanceConfig &target, QString *error)
{
    const QSet<QString> allowed{u"themeColor"_s, u"themeMode"_s, u"windowEffect"_s};
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        if (!allowed.contains(it.key()))
            return fail(error, u"[INVALID_ARGUMENT] appearance 包含未知字段：%1"_s.arg(it.key()));
        if (it.key() == u"themeColor"_s) {
            if (!it.value().isString()) return fail(error, u"[INVALID_ARGUMENT] appearance.themeColor 必须为文本"_s);
            const auto color = it.value().toString();
            static const QRegularExpression hexColor(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"));
            if (!hexColor.match(color).hasMatch())
                return fail(error, u"[INVALID_ARGUMENT] appearance.themeColor 必须为 #rrggbb 十六进制颜色"_s);
            target.themeColor = color.toLower();
        } else if (it.key() == u"themeMode"_s) {
            if (!it.value().isString()) return fail(error, u"[INVALID_ARGUMENT] appearance.themeMode 必须为文本"_s);
            const auto mode = it.value().toString();
            if (mode == u"system"_s) target.themeMode = AppearanceThemeMode::System;
            else if (mode == u"light"_s) target.themeMode = AppearanceThemeMode::Light;
            else if (mode == u"dark"_s) target.themeMode = AppearanceThemeMode::Dark;
            else return fail(error, u"[INVALID_ARGUMENT] appearance.themeMode 必须为 system/light/dark"_s);
        } else if (it.key() == u"windowEffect"_s) {
            if (!it.value().isString()) return fail(error, u"[INVALID_ARGUMENT] appearance.windowEffect 必须为文本"_s);
            const auto effectText = it.value().toString();
            AppearanceWindowEffect effect = AppearanceWindowEffect::Normal;
            if (effectText == u"normal"_s) effect = AppearanceWindowEffect::Normal;
            else if (effectText == u"elaMica"_s) effect = AppearanceWindowEffect::ElaMica;
            else if (effectText == u"mica"_s) effect = AppearanceWindowEffect::Mica;
            else if (effectText == u"micaAlt"_s) effect = AppearanceWindowEffect::MicaAlt;
            else if (effectText == u"acrylic"_s) effect = AppearanceWindowEffect::Acrylic;
            else if (effectText == u"dwmBlur"_s) effect = AppearanceWindowEffect::DwmBlur;
            else return fail(error, u"[INVALID_ARGUMENT] appearance.windowEffect 无效"_s);
            const auto reason = ThemeManager::instance().windowEffectUnavailableReason(effect);
            if (!reason.isEmpty())
                return fail(error, u"[UNSUPPORTED] 当前系统不支持该窗口效果：%1"_s.arg(reason));
            target.windowEffect = effect;
        }
    }
    return true;
}

bool applyCourseBarPatch(const QJsonObject &patch, CourseBarConfig &target,
                         const std::function<QMap<QString, QString>()> &componentTypes, QString *error)
{
    if (patch.contains(u"uiAccessEnabled"_s))
        return fail(error, u"[INVALID_ARGUMENT] 请使用 set_ui_access 工具切换增强置顶"_s);
    const QSet<QString> allowed{u"enable"_s, u"height"_s, u"componentSpacing"_s, u"components"_s, u"resetToDefault"_s};
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it)
        if (!allowed.contains(it.key()))
            return fail(error, u"[INVALID_ARGUMENT] courseBar 包含未知字段：%1"_s.arg(it.key()));

    if (patch.contains(u"resetToDefault"_s)) {
        if (!patch.value(u"resetToDefault"_s).isBool())
            return fail(error, u"[INVALID_ARGUMENT] courseBar.resetToDefault 必须为布尔值"_s);
        if (patch.value(u"resetToDefault"_s).toBool()) {
            const bool keepUiAccess = target.uiAccessEnabled;
            target.resetPreservingPresets();
            target.uiAccessEnabled = keepUiAccess;
        }
    }
    if (patch.contains(u"enable"_s)) {
        if (!patch.value(u"enable"_s).isBool())
            return fail(error, u"[INVALID_ARGUMENT] courseBar.enable 必须为布尔值"_s);
        target.enable = patch.value(u"enable"_s).toBool();
    }
    if (patch.contains(u"height"_s) &&
        !intField(patch, u"height"_s, 1, 1000, target.height, error, u"courseBar"_s))
        return false;
    if (patch.contains(u"componentSpacing"_s) &&
        !intField(patch, u"componentSpacing"_s, 0, CourseBarConfig::MaximumSpacing, target.componentSpacing, error, u"courseBar"_s))
        return false;

    if (patch.contains(u"components"_s)) {
        const auto arrayVal = patch.value(u"components"_s);
        if (!arrayVal.isArray())
            return fail(error, u"[INVALID_ARGUMENT] courseBar.components 必须为数组"_s);
        const auto array = arrayVal.toArray();
        if (array.size() > 32)
            return fail(error, u"[INVALID_ARGUMENT] courseBar.components 最多 32 项"_s);

        QHash<QString, CourseBarComponentConfig> existingById;
        for (const auto &c : std::as_const(target.components))
            existingById.insert(c.instanceId, c);

        const auto availableTypes = componentTypes ? componentTypes() : QMap<QString, QString>{};
        QSet<QString> seenIds;
        QList<CourseBarComponentConfig> next;
        for (qsizetype i = 0; i < array.size(); ++i) {
            const QString itemPath = u"courseBar.components[%1]"_s.arg(i);
            if (!array.at(i).isObject())
                return fail(error, u"[INVALID_ARGUMENT] %1 必须为对象"_s.arg(itemPath));
            const auto obj = array.at(i).toObject();
            const QSet<QString> compKeys{u"typeId"_s, u"instanceId"_s, u"enabled"_s,
                                         u"keepVisibleWhenCollapsed"_s, u"text"_s,
                                         u"courseSpacing"_s, u"settings"_s};
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it)
                if (!compKeys.contains(it.key()))
                    return fail(error, u"[INVALID_ARGUMENT] %1 包含未知字段：%2"_s.arg(itemPath, it.key()));

            const auto typeIdVal = obj.value(u"typeId"_s);
            if (!typeIdVal.isString() || typeIdVal.toString().trimmed().isEmpty())
                return fail(error, u"[INVALID_ARGUMENT] %1.typeId 必须为非空文本"_s.arg(itemPath));
            const auto typeId = typeIdVal.toString();

            CourseBarComponentConfig component;
            if (typeId == u"builtin/date"_s) component.type = CourseBarComponentType::Date;
            else if (typeId == u"builtin/courseView"_s) component.type = CourseBarComponentType::CourseView;
            else if (typeId == u"builtin/countdown"_s) component.type = CourseBarComponentType::Countdown;
            else if (typeId == u"builtin/textTip"_s) component.type = CourseBarComponentType::TextTip;
            else if (!typeId.startsWith(u"builtin/"_s)) {
                component.type = CourseBarComponentType::Plugin;
                component.typeId = typeId;
            } else {
                return fail(error, u"[INVALID_ARGUMENT] %1.typeId 不受支持：%2"_s.arg(itemPath, typeId));
            }
            if (component.type == CourseBarComponentType::Plugin) {
                const bool knownExisting = std::any_of(existingById.cbegin(), existingById.cend(), [&](const auto &old) {
                    return old.type == CourseBarComponentType::Plugin && old.typeId == typeId;
                });
                if (!availableTypes.isEmpty() && !availableTypes.contains(typeId) && !knownExisting)
                    return fail(error, u"[INVALID_ARGUMENT] %1.typeId 插件组件未注册或未运行：%2"_s.arg(itemPath, typeId));
            }

            QString instanceId = obj.value(u"instanceId"_s).toString();
            if (instanceId.trimmed().isEmpty())
                instanceId = QUuid::createUuid().toString(QUuid::WithoutBraces);
            if (instanceId.size() > 128 || seenIds.contains(instanceId))
                return fail(error, u"[INVALID_ARGUMENT] %1.instanceId 重复或过长"_s.arg(itemPath));
            seenIds.insert(instanceId);
            component.instanceId = instanceId;
            if (component.type != CourseBarComponentType::Plugin)
                component.typeId = typeId;
            component.keepVisibleWhenCollapsed =
                CourseBarComponentConfig::defaultKeepVisibleWhenCollapsed(component.type);

            if (existingById.contains(instanceId)) {
                const auto &old = existingById.value(instanceId);
                if (old.type == component.type && componentTypeId(old) == typeId) {
                    component.settings = old.settings;
                    component.extra = old.extra;
                    component.text = old.text;
                    component.courseSpacing = old.courseSpacing;
                    component.keepVisibleWhenCollapsed = old.keepVisibleWhenCollapsed;
                }
            }
            if (obj.contains(u"enabled"_s)) {
                if (!obj.value(u"enabled"_s).isBool())
                    return fail(error, u"[INVALID_ARGUMENT] %1.enabled 必须为布尔值"_s.arg(itemPath));
                component.enabled = obj.value(u"enabled"_s).toBool();
            }
            if (obj.contains(u"keepVisibleWhenCollapsed"_s)) {
                if (!obj.value(u"keepVisibleWhenCollapsed"_s).isBool())
                    return fail(error, u"[INVALID_ARGUMENT] %1.keepVisibleWhenCollapsed 必须为布尔值"_s.arg(itemPath));
                component.keepVisibleWhenCollapsed = obj.value(u"keepVisibleWhenCollapsed"_s).toBool();
            }
            if (obj.contains(u"text"_s)) {
                if (!obj.value(u"text"_s).isString())
                    return fail(error, u"[INVALID_ARGUMENT] %1.text 必须为文本"_s.arg(itemPath));
                component.text = obj.value(u"text"_s).toString();
            }
            if (obj.contains(u"courseSpacing"_s) &&
                !intField(obj, u"courseSpacing"_s, 0, CourseBarConfig::MaximumSpacing, component.courseSpacing, error, itemPath))
                return false;
            if (obj.contains(u"settings"_s)) {
                if (!obj.value(u"settings"_s).isObject())
                    return fail(error, u"[INVALID_ARGUMENT] %1.settings 必须为对象"_s.arg(itemPath));
                component.settings = obj.value(u"settings"_s).toObject();
            }
            next.append(component);
        }
        target.components = std::move(next);
    }
    return true;
}

bool applyDesktopCountdownPatch(const QJsonObject &patch, DesktopCountdownConfig &target, QString *error)
{
    const QSet<QString> allowed{u"enable"_s, u"targetDateTime"_s, u"labelTag"_s, u"englishTag"_s,
                                u"showMilliseconds"_s, u"screenName"_s, u"useLegacyPlacement"_s,
                                u"rightMargin"_s, u"bottomMargin"_s, u"scalePercent"_s};
    for (auto it = patch.constBegin(); it != patch.constEnd(); ++it) {
        if (!allowed.contains(it.key()))
            return fail(error, u"[INVALID_ARGUMENT] desktopCountdown 包含未知字段：%1"_s.arg(it.key()));
        if (it.key() == u"enable"_s) {
            if (!it.value().isBool()) return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.enable 必须为布尔值"_s);
            target.enable = it.value().toBool();
        } else if (it.key() == u"showMilliseconds"_s) {
            if (!it.value().isBool()) return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.showMilliseconds 必须为布尔值"_s);
            target.showMilliseconds = it.value().toBool();
        } else if (it.key() == u"useLegacyPlacement"_s) {
            if (!it.value().isBool()) return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.useLegacyPlacement 必须为布尔值"_s);
            target.useLegacyPlacement = it.value().toBool();
        } else if (it.key() == u"labelTag"_s) {
            if (!it.value().isString() || it.value().toString().size() > 100)
                return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.labelTag 必须为 100 字以内的文本"_s);
            target.labelTag = it.value().toString();
        } else if (it.key() == u"englishTag"_s) {
            if (!it.value().isString() || it.value().toString().size() > 100)
                return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.englishTag 必须为 100 字以内的文本"_s);
            target.englishTag = it.value().toString();
        } else if (it.key() == u"screenName"_s) {
            if (!it.value().isString())
                return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.screenName 必须为文本"_s);
            target.screenName = it.value().toString();
        } else if (it.key() == u"targetDateTime"_s) {
            if (!it.value().isString())
                return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.targetDateTime 必须为文本"_s);
            const auto text = it.value().toString();
            if (text.isEmpty()) {
                target.targetDateTime = QDateTime();
            } else {
                const auto parsed = QDateTime::fromString(text, u"yyyy-MM-ddTHH:mm:ss"_s);
                if (!parsed.isValid() || parsed.toString(u"yyyy-MM-ddTHH:mm:ss"_s) != text)
                    return fail(error, u"[INVALID_ARGUMENT] desktopCountdown.targetDateTime 必须为 YYYY-MM-DDTHH:mm:ss"_s);
                target.targetDateTime = parsed;
            }
        } else if (it.key() == u"rightMargin"_s) {
            if (!intField(patch, u"rightMargin"_s, 0, DesktopCountdownConfig::MaximumMargin, target.rightMargin, error, u"desktopCountdown"_s))
                return false;
        } else if (it.key() == u"bottomMargin"_s) {
            if (!intField(patch, u"bottomMargin"_s, 0, DesktopCountdownConfig::MaximumMargin, target.bottomMargin, error, u"desktopCountdown"_s))
                return false;
        } else if (it.key() == u"scalePercent"_s) {
            if (!intField(patch, u"scalePercent"_s, 50, 200, target.scalePercent, error, u"desktopCountdown"_s))
                return false;
        }
    }
    return true;
}

bool findWindowByHandle(WindowInterceptionService *service, const QString &handleText,
                        InterceptedWindow &out, QString *error)
{
    bool ok = false;
    const quintptr target = static_cast<quintptr>(handleText.toULongLong(&ok));
    if (!ok || target == 0)
        return fail(error, u"[INVALID_ARGUMENT] handle 必须为有效的窗口句柄字符串"_s);
    QString err;
    const auto list = service->windows(&err);
    if (!err.isEmpty()) return fail(error, err);
    for (const auto &w : list) {
        if (w.handle == target) {
            out = w;
            return true;
        }
    }
    return fail(error, u"[NOT_FOUND] 未找到指定句柄的活动窗口，请刷新 get_settings(section=\"windows\")"_s);
}
}

namespace AgentAppController
{
QJsonObject readSettings(const QString &section, const AgentHostBindings &host, QString *error)
{
    if (error) error->clear();
    const auto &manager = ConfigManager::instance();
    const auto &config = manager.config();
    const auto target = section.isEmpty() ? u"all"_s : section;
    QJsonObject out{{u"revision"_s, QString::number(manager.revision())}};

    if (target == u"all"_s) {
        out.insert(u"appearance"_s, appearanceJson(config.appearanceConfig));
        out.insert(u"courseBar"_s, courseBarJson(config.courseBarConfig, host.availableComponentTypes));
        out.insert(u"reminders"_s, Reminders::toJson(config.reminderConfig));
        out.insert(u"desktopCountdown"_s, desktopCountdownJson(config.desktopCountdownConfig));
        out.insert(u"windowInterception"_s, windowInterceptionJson(config, host.windowInterception));
        out.insert(u"updates"_s, updatesJson(config, host.update));
        out.insert(u"cloud"_s, cloudJson(host.cloud));
        out.insert(u"screens"_s, screensJson());
        return out;
    }
    if (target == u"appearance"_s) { out.insert(u"appearance"_s, appearanceJson(config.appearanceConfig)); return out; }
    if (target == u"course_bar"_s) { out.insert(u"courseBar"_s, courseBarJson(config.courseBarConfig, host.availableComponentTypes)); return out; }
    if (target == u"reminders"_s) { out.insert(u"reminders"_s, Reminders::toJson(config.reminderConfig)); return out; }
    if (target == u"desktop_countdown"_s) {
        out.insert(u"desktopCountdown"_s, desktopCountdownJson(config.desktopCountdownConfig));
        out.insert(u"screens"_s, screensJson());
        return out;
    }
    if (target == u"screens"_s) { out.insert(u"screens"_s, screensJson()); return out; }
    if (target == u"window_interception"_s) {
        out.insert(u"windowInterception"_s, windowInterceptionJson(config, host.windowInterception));
        return out;
    }
    if (target == u"windows"_s) {
        const auto windows = desktopWindowsJson(host.windowInterception, error);
        if (error && !error->isEmpty()) return {};
        out.insert(u"windows"_s, windows);
        return out;
    }
    if (target == u"updates"_s) { out.insert(u"updates"_s, updatesJson(config, host.update)); return out; }
    if (target == u"cloud"_s) { out.insert(u"cloud"_s, cloudJson(host.cloud)); return out; }

    fail(error, u"[INVALID_ARGUMENT] 未知设置分区：%1"_s.arg(target));
    return {};
}

bool applySettings(const QString &expectedRevision, const QJsonObject &changes, const AgentHostBindings &host,
                   QJsonObject &result, QString *error)
{
    if (error) error->clear();
    auto &manager = ConfigManager::instance();
    if (expectedRevision != QString::number(manager.revision()))
        return fail(error, u"[CONFLICT] 设置已变化，请先调用 get_settings 获取最新 revision"_s);
    if (changes.isEmpty())
        return fail(error, u"[INVALID_ARGUMENT] changes 不能为空"_s);

    const QSet<QString> allowedSections{u"appearance"_s, u"courseBar"_s, u"reminders"_s,
                                        u"desktopCountdown"_s, u"automaticUpdates"_s};
    for (auto it = changes.constBegin(); it != changes.constEnd(); ++it)
        if (!allowedSections.contains(it.key()))
            return fail(error, u"[INVALID_ARGUMENT] 不支持直接修改的设置分区：%1"_s.arg(it.key()));

    Config candidate = manager.config();
    QStringList updatedSections;

    if (changes.contains(u"appearance"_s)) {
        const auto val = changes.value(u"appearance"_s);
        if (!val.isObject()) return fail(error, u"[INVALID_ARGUMENT] appearance 必须为对象"_s);
        if (!applyAppearancePatch(val.toObject(), candidate.appearanceConfig, error)) return false;
        updatedSections.append(u"appearance"_s);
    }
    if (changes.contains(u"courseBar"_s)) {
        const auto val = changes.value(u"courseBar"_s);
        if (!val.isObject()) return fail(error, u"[INVALID_ARGUMENT] courseBar 必须为对象"_s);
        if (!applyCourseBarPatch(val.toObject(), candidate.courseBarConfig, host.availableComponentTypes, error)) return false;
        updatedSections.append(u"courseBar"_s);
    }
    if (changes.contains(u"reminders"_s)) {
        if (!Reminders::fromJson(changes.value(u"reminders"_s), candidate.reminderConfig, error)) return false;
        updatedSections.append(u"reminders"_s);
    }
    if (changes.contains(u"desktopCountdown"_s)) {
        const auto val = changes.value(u"desktopCountdown"_s);
        if (!val.isObject()) return fail(error, u"[INVALID_ARGUMENT] desktopCountdown 必须为对象"_s);
        if (!applyDesktopCountdownPatch(val.toObject(), candidate.desktopCountdownConfig, error)) return false;
        updatedSections.append(u"desktopCountdown"_s);
    }
    if (changes.contains(u"automaticUpdates"_s)) {
        const auto val = changes.value(u"automaticUpdates"_s);
        if (!val.isBool()) return fail(error, u"[INVALID_ARGUMENT] automaticUpdates 必须为布尔值"_s);
        candidate.automaticUpdates = val.toBool();
        updatedSections.append(u"automaticUpdates"_s);
    }

    QString failure;
    if (!ConfigManager::validateCandidate(candidate, &failure))
        return fail(error, u"[INVALID_ARGUMENT] %1"_s.arg(failure));
    if (!manager.commit(candidate, &failure))
        return fail(error, u"[SAVE_FAILED] %1"_s.arg(failure));

    if (updatedSections.contains(u"appearance"_s))
        ThemeManager::instance().applyConfiguredTheme();
    if (updatedSections.contains(u"desktopCountdown"_s)) {
        if (host.reloadDesktopCountdown) host.reloadDesktopCountdown();
        if (host.refreshSettingsCloudAndCountdown) host.refreshSettingsCloudAndCountdown();
    }

    result = QJsonObject{{u"revision"_s, QString::number(manager.revision())},
                         {u"updated"_s, QJsonArray::fromStringList(updatedSections)}};
    return true;
}

bool executeWindowInterception(const QJsonObject &args, const AgentHostBindings &host,
                               QJsonObject &result, QString *error)
{
    if (error) error->clear();
    if (!host.windowInterception)
        return fail(error, u"[UNAVAILABLE] 窗口拦截服务不可用"_s);
    auto *service = host.windowInterception;
    if (!service->supported())
        return fail(error, u"[UNSUPPORTED] 窗口拦截仅支持 Windows"_s);

    const auto op = args.value(u"operation"_s).toString();
    if (op == u"add_rule"_s) {
        const auto exePath = args.value(u"exe_path"_s).toString().trimmed();
        const auto className = args.value(u"class_name"_s).toString().trimmed();
        const auto titleContains = args.value(u"title_contains"_s).toString().trimmed();
        const bool enabled = args.contains(u"enabled"_s) ? args.value(u"enabled"_s).toBool(true) : true;
        if (exePath.isEmpty() || className.isEmpty())
            return fail(error, u"[INVALID_ARGUMENT] add_rule 需要非空的 exe_path 和 class_name"_s);

        auto candidate = ConfigManager::instance().config();
        const WindowInterceptionRule rule{normalizedWindowPath(exePath), className, titleContains, enabled};
        bool duplicate = false;
        for (auto &existing : candidate.windowInterceptionConfig.rules) {
            if (normalizedWindowPath(existing.exePath).compare(rule.exePath, Qt::CaseInsensitive) == 0 &&
                existing.className == rule.className && existing.titleContains == rule.titleContains) {
                existing.enabled = enabled;
                duplicate = true;
                break;
            }
        }
        if (!duplicate) candidate.windowInterceptionConfig.rules.append(rule);
        QString err;
        if (!ConfigManager::instance().commit(candidate, &err))
            return fail(error, u"[SAVE_FAILED] %1"_s.arg(err));
        const bool reloaded = service->reloadFromConfig(&err);
        result = windowInterceptionJson(ConfigManager::instance().config(), service);
        if (!reloaded && !err.isEmpty()) {
            result.insert(u"warning"_s, err);
        }
        return true;
    }
    if (op == u"set_rule_enabled"_s) {
        if (!args.contains(u"index"_s) || !args.contains(u"enabled"_s))
            return fail(error, u"[INVALID_ARGUMENT] set_rule_enabled 需要 index 和 enabled"_s);
        if (!service->setRuleEnabled(args.value(u"index"_s).toInt(-1), args.value(u"enabled"_s).toBool(), error))
            return false;
        result = windowInterceptionJson(ConfigManager::instance().config(), service);
        return true;
    }
    if (op == u"delete_rule"_s) {
        if (!args.contains(u"index"_s))
            return fail(error, u"[INVALID_ARGUMENT] delete_rule 需要 index"_s);
        if (!service->deleteRule(args.value(u"index"_s).toInt(-1), error))
            return false;
        result = windowInterceptionJson(ConfigManager::instance().config(), service);
        return true;
    }
    if (op == u"hide_window"_s || op == u"hide_and_save_window"_s || op == u"restore_window"_s) {
        InterceptedWindow window;
        if (!findWindowByHandle(service, args.value(u"handle"_s).toString(), window, error))
            return false;
        bool ok = false;
        if (op == u"hide_window"_s) ok = service->hideOnce(window, error);
        else if (op == u"hide_and_save_window"_s) ok = service->hideAndSave(window, args.value(u"title_contains"_s).toString(), error);
        else ok = service->restore(window, error);
        if (!ok) return false;
        result = windowInterceptionJson(ConfigManager::instance().config(), service);
        return true;
    }
    return fail(error, u"[INVALID_ARGUMENT] 未知窗口拦截操作：%1"_s.arg(op));
}

bool executeCloudSync(const QJsonObject &args, const AgentHostBindings &host,
                      QJsonObject &result, QString *error)
{
    if (error) error->clear();
    if (!host.cloud) return fail(error, u"[UNAVAILABLE] 集控服务不可用"_s);
    auto *cloud = host.cloud;
    const auto snap = cloud->snapshot();
    const auto op = args.value(u"operation"_s).toString();

    if (op == u"set_enabled"_s) {
        if (!args.contains(u"enabled"_s)) return fail(error, u"[INVALID_ARGUMENT] set_enabled 需要 enabled"_s);
        if (snap.deviceId.isEmpty()) return fail(error, u"[INVALID_STATE] 尚未绑定设备，无法设置自动同步"_s);
        cloud->setEnabled(args.value(u"enabled"_s).toBool());
        result = cloudJson(cloud);
        return true;
    }
    if (op == u"sync_now"_s) {
        if (snap.deviceId.isEmpty()) return fail(error, u"[INVALID_STATE] 尚未绑定设备，无法同步"_s);
        if (cloud->busy()) return fail(error, u"[BUSY] 集控正在同步或配对中"_s);
        cloud->syncNow();
        result = cloudJson(cloud);
        return true;
    }
    if (op == u"set_origin"_s) {
        if (!snap.deviceId.isEmpty()) return fail(error, u"[INVALID_STATE] 已绑定设备时不能修改服务器地址，请先解绑"_s);
        if (!cloud->setOrigin(args.value(u"origin"_s).toString(), error)) return false;
        result = cloudJson(cloud);
        return true;
    }
    if (op == u"pair"_s) {
        if (cloud->busy()) return fail(error, u"[BUSY] 集控正在执行操作"_s);
        auto code = args.value(u"code"_s).toString().trimmed();
        code.remove(u' ');
        code = code.toUpper();
        if (code.size() != 12) return fail(error, u"[INVALID_ARGUMENT] 配对码必须为 12 位"_s);
        cloud->pair(code);
        result = cloudJson(cloud);
        return true;
    }
    if (op == u"unbind"_s) {
        cloud->unbind();
        result = cloudJson(cloud);
        return true;
    }
    if (op == u"reset_state"_s) {
        if (!cloud->resetState(error)) return false;
        result = cloudJson(cloud);
        return true;
    }
    return fail(error, u"[INVALID_ARGUMENT] 未知集控操作：%1"_s.arg(op));
}

bool executeUpdates(const QJsonObject &args, const AgentHostBindings &host,
                    QJsonObject &result, QString *error)
{
    if (error) error->clear();
    if (!host.update) return fail(error, u"[UNAVAILABLE] 更新服务不可用"_s);
    auto *update = host.update;
    if (!update->supported())
        return fail(error, u"[UNSUPPORTED] 应用内更新仅适用于 Windows x64 版本"_s);
    if (update->managedUpdate())
        return fail(error, u"[MANAGED] 当前由集控管理更新，不能手动触发更新操作"_s);

    const auto op = args.value(u"operation"_s).toString();
    if (op == u"check"_s) {
        if (update->state() == UpdateService::State::Checking || update->state() == UpdateService::State::Preparing)
            return fail(error, u"[BUSY] 正在检查更新或准备安装"_s);
        update->check();
        result = updatesJson(ConfigManager::instance().config(), update);
        return true;
    }
    if (op == u"download_and_install"_s) {
        if (update->state() != UpdateService::State::Available && update->state() != UpdateService::State::Ready)
            return fail(error, u"[INVALID_STATE] 当前没有可下载或已就绪的更新，请先执行 check"_s);
        update->downloadAndInstall();
        result = updatesJson(ConfigManager::instance().config(), update);
        return true;
    }
    if (op == u"cancel_download"_s) {
        if (update->state() != UpdateService::State::Downloading)
            return fail(error, u"[INVALID_STATE] 当前没有正在进行的下载"_s);
        update->cancelDownload();
        result = updatesJson(ConfigManager::instance().config(), update);
        return true;
    }
    return fail(error, u"[INVALID_ARGUMENT] 未知更新操作：%1"_s.arg(op));
}

QJsonObject serializeProfileFull(const Profile &profile)
{
    QByteArray bytes;
    ProfileExchange::serialize(profile, ProfileExchange::Format::NativeJson, bytes);
    return QJsonDocument::fromJson(bytes).object().value(u"profile"_s).toObject();
}
}
