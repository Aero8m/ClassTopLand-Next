#include "PluginActionRegistry.h"
#include "PluginContracts.h"
#include "PluginManager.h"
#include "PluginRuntime.h"
#include <QJsonArray>

using namespace Qt::StringLiterals;

QString PluginManager::Record::registrationError() const
{
    const auto failure = Plugins::contributionRegistrationError(manifest.contributions, pages, components, actions);
    if (!failure.isEmpty())
        return failure;
    for (const auto &entry : manifest.contributions.value("windows").toArray())
    {
        const auto id = entry.toObject().value("id").toString();
        if (!windows.contains(id))
            return u"未注册窗口："_s + id;
    }
    return panel.registrationError();
}

void PluginManager::publishUi(const std::shared_ptr<Record> &record)
{
    const auto requests = std::exchange(record->deferred, {});
    for (const auto &pending : requests)
        contributionRequest(record, pending.id, pending.method, pending.args);
}

QJsonArray PluginManager::panelButtons() const
{
    QJsonArray buttons;
    for (const auto &record : records_)
        if (record->state == u"运行中"_s)
            for (const auto &value : record->panel.buttons())
            {
                auto button = value.toObject();
                if (!button.value("visible").toBool(true))
                    continue;
                button.insert("plugin", record->key);
                button.insert("owner", record->manifest.name);
                button.insert("generation", QString::number(record->generation));
                const auto icon = button.value("icon").toString();
                if (!icon.isEmpty() && !Plugins::parseElaIconName(icon))
                    button.insert("image", Plugins::resolvePackageIconImage(record->manifest.directory, icon, nullptr));
                buttons.append(button);
            }
    return buttons;
}

QJsonObject PluginManager::clickPanelButton(const QString &plugin, const QString &id, quint64 generation)
{
    const auto current = record(plugin);
    if (!acceptingWork() || !current || current->generation != generation || current->state != u"运行中"_s)
        return Plugins::error("CANCELED", u"插件不可用"_s);
    const auto button = current->panel.find(id);
    if (button.isEmpty() || !button.value("visible").toBool(true) || !button.value("enabled").toBool(true))
        return Plugins::error("NOT_FOUND", u"按钮不可用"_s);
    if (button.value("closePanelOnClick").toBool(true))
        emit panelVisibilityRequested(false);
    const auto target = button.value("target").toString();
    if (button.value("type") == "callback")
        viewEvent(plugin, "panel.clicked", {{"id", id}});
    else if (button.value("type") == "page" && pageNavigation)
        return pageNavigation(plugin, target);
    else if (button.value("type") == "window" && windowRequest)
    {
        QJsonObject failure;
        // Opening is synchronous on the GUI thread. Only close operations defer completion.
        windowRequest(plugin, "open",
                      {{"id", target}, {"options", QJsonObject{{"newInstance", button.value("newInstance").toBool()}}}},
                      [&failure](const QJsonObject &error, const QJsonValue &) { failure = error; });
        return failure;
    }
    else
        return Plugins::error("NOT_FOUND", u"入口不可用"_s);
    return {};
}

bool PluginManager::contributionRequest(const std::shared_ptr<Record> &record, const QString &id, const QString &method,
                                        const QJsonObject &args)
{
    const auto generation = record->generation;
    auto reply = [record, generation, id, method](const QJsonObject &error = QJsonObject(),
                                                  const QJsonValue &result = QJsonValue())
    {
        if (record->runtime && record->generation == generation)
        {
            // Keep window handles behind ui.created in the worker's serialized event queue.
            if (method == "window.open" || method == "window.create" || method == "window.lookup" ||
                method == "window.list")
                record->runtime->event("window.result", QJsonObject{{"id", id}, {"error", error}, {"result", result}});
            else
                record->runtime->deliver(id, error, result);
        }
    };
    if (method.startsWith("window.") || method.startsWith("panel."))
    {
        const auto op = method.section('.', 1);
        const bool starting = record->state == u"启动中"_s;
        auto invalid = [&](const QString &why) { reply(Plugins::error("INVALID_ARGUMENT", why)); };
        if (record->manifest.apiVersion != 3)
            invalid(u"此接口需要 API v3"_s);
        else if (method == "window.register")
        {
            const auto local = args.value("id").toString();
            QJsonObject definition;
            for (const auto &v : record->manifest.contributions.value("windows").toArray())
                if (v.toObject().value("id") == local)
                    definition = v.toObject();
            if (!starting || definition.isEmpty() || record->windows.contains(local))
                invalid(u"窗口未声明、重复注册或不在激活阶段"_s);
            else
            {
                record->windows.insert(local, definition);
                reply();
            }
        }
        else if (method.startsWith("panel.") && op != "show" && op != "hide")
        {
            if (op == "getButtons")
                reply({}, record->panel.buttons());
            else if (op == "registerButton" && !starting)
                invalid(u"回调必须在激活阶段注册"_s);
            else
            {
                const auto failure = record->panel.change(record->manifest, op, args);
                if (!failure.isEmpty())
                    invalid(failure);
                else
                {
                    if (!starting)
                        emit panelChanged();
                    reply();
                }
            }
        }
        else if (starting)
            record->deferred.append({id, method, args});
        else if (record->state != u"运行中"_s || stopped_ || writesBlocked_ || quiescing_)
            reply(Plugins::error("CANCELED", u"宿主正在关闭或处理未保存内容"_s));
        else if (method.startsWith("panel."))
        {
            emit panelVisibilityRequested(op == "show");
            reply();
        }
        else if (windowRequest)
            windowRequest(record->key, op, args, reply);
        else
            invalid(u"窗口服务不可用"_s);
        return true;
    }
    if (method == QStringLiteral("ui.catalog"))
    {
        reply({}, Plugins::widgetCatalog());
        return true;
    }
    if (method == QStringLiteral("ui.registerPage") || method == QStringLiteral("ui.registerComponent") ||
        method == QStringLiteral("actions.register"))
    {
        if (record->state != QStringLiteral("启动中"))
        {
            reply(Plugins::error(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("贡献只能在 activate 中注册")));
            return true;
        }
        const auto kind = method == QStringLiteral("ui.registerPage") ? QStringLiteral("pages")
                          : method == QStringLiteral("ui.registerComponent")
                              ? QStringLiteral("courseBarComponents")
                              : QStringLiteral("actions");
        auto &target = kind == QStringLiteral("pages")     ? record->pages
                       : kind == QStringLiteral("actions") ? record->actions
                                                           : record->components;
        const auto local = args.value(QStringLiteral("id")).toString();
        QJsonObject declared;
        for (const auto &contribution : record->manifest.contributions.value(kind).toArray())
            if (contribution.toObject().value(QStringLiteral("id")).toString() == local)
                declared = contribution.toObject();
        if (declared.isEmpty() || target.contains(local))
        {
            reply(Plugins::error(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("贡献未声明或重复注册")));
            return true;
        }
        if (kind == QStringLiteral("courseBarComponents") &&
            declared.contains(QStringLiteral("settingsUi")) &&
            !args.value(QStringLiteral("hasSettings")).toBool())
        {
            reply(Plugins::error(QStringLiteral("INVALID_ARGUMENT"),
                                 QStringLiteral("组件声明 settingsUi 时必须注册 createSettings")));
            return true;
        }
        target.insert(local, declared);
        reply();
        return true;
    }
    if (method == QStringLiteral("actions.complete"))
    {
        const bool accepted = actions_->finish(record->manifest.id, generation, args);
        reply(accepted ? QJsonObject()
                       : Plugins::error(QStringLiteral("CANCELED"), QStringLiteral("动作已结束")));
        return true;
    }
    if (method == QStringLiteral("actions.invoke"))
    {
        const auto key = record->manifest.id + QLatin1Char('/') + id;
        const auto token = actions_->invoke(
            record->manifest.id, args.value(QStringLiteral("id")).toString(),
            args.value(QStringLiteral("arguments")), this,
            [this, key, reply](const QJsonObject &error, const QJsonValue &result) {
                actionRequests_.remove(key);
                reply(error, result);
            },
            QStringLiteral("plugin"));
        if (!token.isEmpty())
            actionRequests_.insert(key, token);
        return true;
    }
    if (method == QStringLiteral("ui.openPage"))
    {
        const auto page = args.value(QStringLiteral("id")).toString();
        if (!record->pages.contains(page) || !acceptingWork())
            reply(Plugins::error(QStringLiteral("NOT_FOUND"), QStringLiteral("页面不可用")));
        else
        {
            reply(pageNavigation ? pageNavigation(record->manifest.id, page)
                                 : Plugins::error(QStringLiteral("NOT_FOUND"), QStringLiteral("插件导航不可用")));
        }
        return true;
    }
    if (method == QStringLiteral("ui.guardComplete"))
    {
        if (guardRequest && guardRequest(record->manifest.id, args))
        {
            emit guardFinished(args.value(QStringLiteral("_guard")).toString(),
                               args.value(QStringLiteral("error")).toObject());
            reply();
        }
        else
            reply(Plugins::error(QStringLiteral("CANCELED"), QStringLiteral("保存守卫已结束")));
        return true;
    }
    if (method.startsWith(QStringLiteral("ui.")))
    {
        const auto instance = args.value(QStringLiteral("instanceId")).toString();
        if (views_.value(instance) != record->manifest.id || !uiRequest)
        {
            reply(Plugins::error(QStringLiteral("NOT_FOUND"), QStringLiteral("视图实例不存在或已失效")));
            return true;
        }
        uiRequest(record->manifest.id, method.mid(3), args, reply);
        return true;
    }
    return false;
}
