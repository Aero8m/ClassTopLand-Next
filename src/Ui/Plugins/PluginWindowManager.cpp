#include "PluginWindowManager.h"
#include "PluginWindow.h"
#include "PluginNativeView.h"
#include "PluginUiHost.h"
#include "../../Core/Plugins/PluginWindowProperties.h"
#include <QApplication>
#include <ElaMenu.h>
#include <QDir>
#include <QScreen>
#include <QTimer>
#include <QVBoxLayout>
using namespace Qt::StringLiterals;

namespace
{
QJsonArray screens()
{
    QJsonArray result;
    for (auto *s : QGuiApplication::screens())
        result.append(QJsonObject{{"name", s->name()},
                                  {"primary", s == QGuiApplication::primaryScreen()},
                                  {"geometry", PluginWindowProperties::geometry(s->geometry())},
                                  {"availableGeometry", PluginWindowProperties::geometry(s->availableGeometry())},
                                  {"dpi", s->logicalDotsPerInch()},
                                  {"scale", s->devicePixelRatio()}});
    return result;
}
}
PluginWindowManager::PluginWindowManager(PluginManager *manager, PluginUiHost *host)
    : QObject(host), manager_(manager), host_(host)
{
    manager_->windowRequest = [this](const QString &plugin, const QString &op, const QJsonObject &args,
                                     Completion reply) { request(plugin, op, args, std::move(reply)); };
    connect(manager_, &PluginManager::pluginStopped, this, [this](const QString &plugin) { clear(plugin); });
    for (auto *s : QGuiApplication::screens())
        watchScreen(s);
    connect(qApp, &QGuiApplication::screenAdded, this,
            [this](QScreen *s)
            {
                watchScreen(s);
                screensChanged();
            });
    connect(qApp, &QGuiApplication::screenRemoved, this,
            [this] { QTimer::singleShot(0, this, &PluginWindowManager::screensChanged); });
    connect(qApp, &QGuiApplication::primaryScreenChanged, this, &PluginWindowManager::screensChanged);
}
PluginWindowManager::~PluginWindowManager()
{
    manager_->windowRequest = {};
    clear();
}
void PluginWindowManager::watchScreen(QScreen *screen)
{
    connect(screen, &QScreen::geometryChanged, this, &PluginWindowManager::screensChanged);
    connect(screen, &QScreen::availableGeometryChanged, this, &PluginWindowManager::screensChanged);
    connect(screen, &QScreen::logicalDotsPerInchChanged, this, &PluginWindowManager::screensChanged);
}
void PluginWindowManager::screensChanged()
{
    const auto data = screens();
    for (const auto &entry : std::as_const(entries_))
    {
        auto *w = entry.widget;
        bool onScreen = false;
        for (auto *s : QGuiApplication::screens())
            if (s->availableGeometry().intersects(w->frameGeometry()))
                onScreen = true;
        if (!onScreen || w->anchored())
            w->place();
    }
    for (const auto &record : manager_->records())
        if (record->subscriptions.contains("screens.changed"))
            manager_->viewEvent(record->key, "screens.changed", {{"screens", data}});
}
PluginWindow *PluginWindowManager::window(const QString &key) const
{
    return entries_.value(key).widget;
}
QJsonArray PluginWindowManager::instances(const QString &plugin) const
{
    QJsonArray result;
    for (auto i = entries_.cbegin(); i != entries_.cend(); ++i)
        if (plugin.isEmpty() || i->plugin == plugin)
            result.append(QJsonObject{{"instanceId", i.key()},
                                      {"plugin", i->plugin},
                                      {"id", i->id},
                                      {"title", i->widget->windowTitle()},
                                      {"visible", i->widget->isVisible()}});
    return result;
}
void PluginWindowManager::send(const QString &key, const QString &name, const QJsonValue &value)
{
    auto it = entries_.find(key);
    if (it == entries_.end())
        return;
    const auto record = manager_->record(it->plugin);
    if (!record || record->generation != it->generation)
        return;
    if (name == "focusIn")
        it->used = ++serial_;
    manager_->viewEvent(it->plugin, "window.event", {{"instanceId", key}, {"name", name}, {"value", value}});
}
void PluginWindowManager::release(const QString &key)
{
    auto *w = window(key);
    if (!w)
        return;
    w->present(false);
    send(key, "closed");
    send(key, "destroyed");
    entries_.remove(key);
    const auto view = host_->views_.take(key).widget;
    if (view)
        view->disconnect(host_);
    manager_->releaseView(key);
    // Stop all native signal delivery immediately, even when the JS generation is replaced in this turn.
    w->disconnect(this);
    w->deleteLater();
    emit changed();
}
void PluginWindowManager::clear(const QString &plugin)
{
    for (const auto &key : entries_.keys())
        if (plugin.isEmpty() || entries_.value(key).plugin == plugin)
            release(key);
}
void PluginWindowManager::setSuppressed(bool value)
{
    suppressed_ = value;
    for (const auto &entry : std::as_const(entries_))
        entry.widget->suppress(value);
    emit changed();
}
void PluginWindowManager::reveal(const QString &key)
{
    if (auto *w = window(key); w && !suppressed_)
        w->present(true, true);
}
void PluginWindowManager::popup(QWidget *parent, const QPoint &position, const QString &plugin)
{
    auto *menu = new ElaMenu(parent);
    menu->setAttribute(Qt::WA_DeleteOnClose);
    if (plugin.isEmpty())
    {
        menu->addAction(suppressed_ ? tr("恢复所有插件窗口") : tr("隐藏所有插件窗口"), this,
                        [this] { setSuppressed(!suppressed_); });
        menu->addSeparator();
    }
    const auto list = instances(plugin);
    if (list.isEmpty())
        menu->addAction(tr("没有运行中的窗口"))->setEnabled(false);
    for (const auto &v : list)
    {
        const auto entry = v.toObject();
        const auto key = entry.value("instanceId").toString();
        const auto owner = manager_->record(entry.value("plugin").toString());
        const auto title = entry.value("title").toString();
        auto *sub = new ElaMenu(menu);
        sub->setTitle(tr("%1 · %2 [%3]").arg(owner->manifest.name, title, key.left(6)).replace('&', "&&"));
        menu->addMenu(sub);
        sub->addAction(tr("显示"), this, [this, key] { manage(key, "show"); })->setEnabled(!suppressed_);
        sub->addAction(tr("隐藏"), this, [this, key] { manage(key, "hide"); });
        sub->addAction(tr("移至主屏幕"), this, [this, key] { manage(key, "center"); });
        sub->addAction(tr("关闭"), this, [this, key] { manage(key, "close"); });
    }
    menu->popup(position);
}

void PluginWindowManager::manage(const QString &key, const QString &operation)
{
    if (!entries_.contains(key) || !manager_->acceptingWork())
        return;
    request(entries_.value(key).plugin, operation, {{"key", key}},
            [this](const QJsonObject &error, const QJsonValue &)
            {
                if (!error.isEmpty())
                    emit manager_->notification(u"插件窗口"_s, error.value("message").toString());
            });
}

void PluginWindowManager::closeWindows(const QStringList &keys, bool destroy, Completion reply)
{
    if (keys.isEmpty())
    {
        reply({}, true);
        return;
    }
    for (const auto &key : keys)
        send(key, "closeRequested");
    host_->prepare(keys,
                   [this, keys, destroy, reply](bool allowed)
                   {
                       if (!allowed)
                       {
                           reply(Plugins::error("CANCELED", u"已取消关闭窗口"_s), {});
                           return;
                       }
                       reply({}, true);
                       for (const auto &key : keys)
                           if (auto *w = window(key))
                           {
                               if (destroy || !w->hideOnClose())
                                   release(key);
                               else
                               {
                                   w->present(false);
                                   send(key, "closed");
                               }
                           }
                   });
}

void PluginWindowManager::open(const QString &plugin, bool dynamic, const QJsonObject &args, Completion reply)
{
    const auto record = manager_->record(plugin);
    if (!record || record->manifest.apiVersion != 3 || record->state != u"运行中"_s)
        return reply(Plugins::error("PLUGIN_STOPPED", u"插件未运行或不支持窗口"_s), {});
    const auto id = args.value("id").toString();
    const auto definition = record->windows.value(id);
    auto invalid = [&](const QString &why) { reply(Plugins::error("INVALID_ARGUMENT", why), {}); };
    if (!args.value("options").isObject() || (!dynamic && definition.isEmpty()) || (dynamic && !id.startsWith('@')))
        return invalid(u"无效的窗口模板或参数"_s);
    auto patch = args.value("options").toObject();
    if (patch.contains("newInstance") && !patch.value("newInstance").isBool())
        return invalid(u"newInstance 必须为布尔值"_s);
    const bool fresh = patch.take("newInstance").toBool();
    const auto file = dynamic ? patch.take("ui").toString() : definition.value("ui").toString();
    if (file.isEmpty() || QDir::isAbsolutePath(file))
        return invalid(u"需要包内 UI 文件"_s);
    QString recent;
    quint64 used = 0;
    int count = 0;
    for (auto it = entries_.cbegin(); it != entries_.cend(); ++it)
        if (it->plugin == plugin)
        {
            ++count;
            if (it->id == id && it->used > used)
            {
                recent = it.key();
                used = it->used;
            }
        }
    if (!dynamic && !fresh && !recent.isEmpty())
    {
        auto *w = window(recent);
        if (!patch.isEmpty())
        {
            const auto failure = w->apply(patch);
            if (!failure.isEmpty())
                return invalid(failure);
        }
        entries_[recent].used = ++serial_;
        w->present(patch.value("visible").toBool(true), true);
        reply({}, recent);
        return;
    }
    if (count >= 16)
    {
        reply(Plugins::error("RATE_LIMITED", u"每个插件最多持有 16 个窗口"_s), {});
        return;
    }
    auto options = definition.value("options").toObject();
    for (auto it = patch.begin(); it != patch.end(); ++it)
        options[it.key()] = it.value();
    if (!options.contains("title"))
        options["title"] = definition.value("name").toString(record->manifest.name);
    if (options.contains("visible") && !options.value("visible").isBool())
        return invalid(u"visible 必须为布尔值"_s);
    const bool visible = options.take("visible").toBool(true);
    auto widget = std::make_unique<PluginWindow>(record->manifest.directory, manager_->previewMode());
    widget->suppress(suppressed_);
    auto failure = widget->apply(options);
    if (!failure.isEmpty())
        return invalid(failure);
    auto *view = host_->create(plugin, "window", id, file, {}, {}, widget.get(), &failure);
    if (!view)
        return invalid(failure);
    auto *layout = new QVBoxLayout(widget.get());
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSizeConstraint(QLayout::SetNoConstraint);
    layout->addWidget(view);
    auto *w = widget.release();
    const auto key = view->property("pluginViewInstance").toString();
    entries_.insert(key, {w, plugin, id, record->generation, ++serial_});
    connect(w, &PluginWindow::windowEvent, this,
            [this, key](const QString &name, const QJsonValue &value)
            {
                send(key, name, value);
                if (name == "show" || name == "hide")
                    emit changed();
            });
    connect(w, &PluginWindow::closeRequested, this, [this, key] { manage(key, "close"); }, Qt::QueuedConnection);
    w->present(visible);
    reply({}, key);
    emit changed();
}

void PluginWindowManager::request(const QString &plugin, const QString &op, const QJsonObject &args, Completion reply)
{
    if (op == "open" || op == "create")
        return open(plugin, op == "create", args, std::move(reply));
    if (op == "screens")
        return reply({}, screens());
    if (op == "catalog")
        return reply({}, PluginWindowProperties::catalog());
    if (op == "list" || op == "closeAll")
    {
        QStringList keys;
        for (auto it = entries_.cbegin(); it != entries_.cend(); ++it)
            if (it->plugin == plugin)
                keys.append(it.key());
        if (op == "list")
            return reply({}, QJsonArray::fromStringList(keys));
        return closeWindows(keys, false, std::move(reply));
    }
    const auto key = args.value("key").toString();
    auto *w = window(key);
    if (!w || entries_.value(key).plugin != plugin)
        return reply(Plugins::error("NOT_FOUND", u"窗口实例不存在"_s), {});
    if (op == "lookup")
        return reply({}, key);
    if (op == "close" || op == "destroy")
        return closeWindows({key}, op == "destroy", std::move(reply));
    QString error;
    if (op == "get")
    {
        const auto value = w->snapshot().value(args.value("property").toString());
        if (!value.isUndefined())
            return reply({}, value);
        error = u"未知窗口属性"_s;
    }
    else if (op == "set" && args.value("properties").isObject())
        error = w->apply(args.value("properties").toObject());
    else if (op == "center")
        error = w->apply(
            {{"anchor", "center"}, {"screen", args.value("screen").toString()}, {"offsetX", 0}, {"offsetY", 0}});
    else if (op == "show" || op == "activate")
    {
        entries_[key].used = ++serial_;
        w->present(true, true);
    }
    else if (op == "hide")
        w->present(false);
    else if (op == "raise")
    {
        if (!manager_->previewMode())
            w->raise();
    }
    else if (op == "lower")
    {
        if (!manager_->previewMode())
            w->lower();
    }
    else if (QStringList{"maximize", "minimize", "fullscreen", "restore"}.contains(op))
    {
        w->setWindowState(op == "maximize"     ? Qt::WindowMaximized
                          : op == "minimize"   ? Qt::WindowMinimized
                          : op == "fullscreen" ? Qt::WindowFullScreen
                                               : Qt::WindowNoState);
        w->present(true);
    }
    else
        error = u"未知窗口操作"_s;
    reply(error.isEmpty() ? QJsonObject() : Plugins::error("INVALID_ARGUMENT", error), error.isEmpty());
}
