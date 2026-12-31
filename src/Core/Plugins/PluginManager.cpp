#include "PluginManager.h"
#include "PluginRuntime.h"
#include "PluginWatchdog.h"
#include "PluginIo.h"
#include "PluginWorkspace.h"
#include "PluginContracts.h"
#include "PluginActionRegistry.h"
#include "../ConfigManager/ConfigManager.h"
#include "../ProfileManager/ProfileManager.h"
#include "../ThemeManager/ThemeManager.h"
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLoggingCategory>
#include <QTimer>
#include <QUrl>
#include <QRegularExpression>
#include <algorithm>
#include <chrono>

namespace
{
Q_LOGGING_CATEGORY(lcPlugins, "ctx.plugins")

using namespace std::chrono_literals;
constexpr auto automaticReloadDelay = 2s;
constexpr auto automaticReloadRecoveryTime = 60s;
}

PluginManager::Record::~Record() = default;
PluginManager::PluginManager(const QString &directory, bool recovery, QObject *parent)
    : QObject(parent), directory_(directory), workspace_(new PluginWorkspace(directory, this)), actions_(new PluginActionRegistry(this)),
      watchdog_(std::make_unique<PluginWatchdog>()), io_(new PluginIo(directory)),
      courses_(new CourseRefreshService(this)), recovery_(recovery)
{
    connect(actions_, &PluginActionRegistry::dispatch, this, &PluginManager::viewEvent);
    io_->moveToThread(&ioThread_);
    connect(&ioThread_, &QThread::finished, io_, &QObject::deleteLater);
    ioThread_.start();
    connect(io_, &PluginIo::audioReady, this, &PluginManager::downloaded);
    connect(io_, &PluginIo::completed, this,
            [this](const QString &plugin, quint64 generation, const QString &id, const QJsonObject &error,
                   const QJsonValue &result)
            {
                auto record = records_.value(plugin);
                if (!record || record->generation != generation)
                    return;
                if (id.startsWith(QStringLiteral("audio/"))) {
                    const auto requestId = id.mid(6);
                    if (!record->downloading || record->audioRequest != requestId) return;
                    record->audioRequest.clear();
                    record->downloading = false;
                    if (record->runtime) record->runtime->deliver(requestId, error, result);
                    return;
                }
                const auto token = plugin + QLatin1Char('/') + id;
                if (internal_.contains(token))
                {
                    auto request = internal_.take(token);
                    if (request.context)
                        request.callback(error, result);
                    return;
                }
                if (record->runtime)
                    record->runtime->deliver(id, error, result);
            });
    connect(courses_, &CourseRefreshService::tableChanged, this,
            [this] { broadcast(QStringLiteral("courses.tableChanged"), courseSnapshot()); });
    connect(courses_, &CourseRefreshService::stateChanged, this,
            [this] { broadcast(QStringLiteral("courses.stateChanged"), courseSnapshot()); });
    connect(courses_, &CourseRefreshService::eventOccurred, this,
            [this](const CourseRefreshService::Event &event)
            {
                QString name;
                switch (event.type)
                {
                case CourseRefreshService::EventType::ClassStarted:
                    name = QStringLiteral("course.started");
                    break;
                case CourseRefreshService::EventType::ClassEnded:
                    name = QStringLiteral("course.ended");
                    break;
                case CourseRefreshService::EventType::ClassStartingSoon:
                    name = QStringLiteral("course.startingSoon");
                    break;
                }
                auto data = courseSnapshot();
                data.insert(QStringLiteral("subject"), event.subject);
                data.insert(QStringLiteral("scheduledTime"),
                            event.scheduledTime.toOffsetFromUtc(event.scheduledTime.offsetFromUtc())
                                .toString(Qt::ISODate));
                broadcast(name, data);
            });
    connect(&ProfileManager::instance(), &ProfileManager::committed, this,
            [this]
            {
                courses_->reloadTable();
                broadcast(QStringLiteral("profile.changed"),
                          QJsonObject{{QStringLiteral("revision"),
                                       QString::number(ProfileManager::instance().revision())}});
            });
    auto theme = [this]
    {
        broadcast(
            QStringLiteral("theme.changed"),
            QJsonObject{{QStringLiteral("color"), ThemeManager::instance().themeColor().name()},
                        {QStringLiteral("mode"), static_cast<int>(ThemeManager::instance().themeMode())}});
    };
    connect(&ThemeManager::instance(), &ThemeManager::themeColorChanged, this, theme);
    connect(&ThemeManager::instance(), &ThemeManager::themeModeChanged, this, theme);
}
PluginManager::~PluginManager()
{
    stopAll();
    ioThread_.quit();
    ioThread_.wait();
}
QString PluginManager::pluginsDirectory() const
{
    return QDir(directory_).filePath(QStringLiteral("plugins"));
}
void PluginManager::start()
{
    QString recoveryError;
    if (!workspace_->recover(&recoveryError)) {
        recovery_ = true;
        qCWarning(lcPlugins) << "Plugin workspace recovery failed, starting in recovery mode";
        emit notification(QStringLiteral("插件恢复失败，已进入恢复模式"), recoveryError);
    }
    auto candidate = ConfigManager::instance().config();
    if (candidate.pluginConfig.recoveryNextStart)
    {
        recovery_ = true;
        candidate.pluginConfig.recoveryNextStart = false;
        ConfigManager::instance().commit(candidate);
    }
    scan();
    courses_->start();
    if (!recovery_)
        for (const auto &record : records_)
        {
            const auto preference =
                ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id);
            if (preference.enabled && preference.fault.isEmpty() && record->manifest.valid() &&
                record->key == record->manifest.id) {
                QString error;
                if (pin(record, false, &error))
                    startRecord(record);
                else
                    record->failure = error;
            }
        }
}
void PluginManager::scan()
{
    if (stopped_ || publication_ || uninstallation_)
        return;
    if (!QDir().mkpath(pluginsDirectory()) || !Plugins::within(directory_, pluginsDirectory()))
    {
        emit notification(QStringLiteral("插件扫描失败"), QStringLiteral("无法访问插件目录，或目录路径越界"));
        return;
    }
    QMap<QString, Plugins::Manifest> discovered;
    QMap<QString, QString> sources;
    const auto preferences = ConfigManager::instance().config().pluginConfig.plugins;
    for (const auto &entry :
         QDir(pluginsDirectory()).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
    {
        Plugins::Manifest manifest;
        if (entry.isSymLink() || entry.isJunction())
            manifest.failure = QStringLiteral("插件目录不能是链接");
        else
            manifest = Plugins::Manifest::read(entry.absoluteFilePath());
        if (!Plugins::within(pluginsDirectory(), entry.absoluteFilePath()))
            manifest.failure = QStringLiteral("插件目录路径越界");
        auto key = manifest.id.isEmpty() ? entry.fileName() : manifest.id;
        if (!manifest.valid())
            for (auto it = preferences.cbegin(); it != preferences.cend(); ++it)
                if (it->sourceName == entry.fileName()) {
                    key = it.key();
                    break;
                }
        if (discovered.contains(key))
        {
            auto original = discovered.value(key);
            original.failure = QStringLiteral("存在重复插件 ID");
            manifest.failure = original.failure;
            discovered[key] = original;
            key += QLatin1Char('@') + entry.fileName();
            discovered.insert(key, manifest);
        }
        else
            discovered.insert(key, manifest);
        sources.insert(key, entry.absoluteFilePath());
    }
    for (auto it = discovered.begin(); it != discovered.end(); ++it)
    {
        const auto preference = preferences.value(it.key());
        const auto source = sources.value(it.key());
        if (auto existing = records_.value(it.key());
            existing && (existing->runtime || existing->automaticReload == Record::AutomaticReload::Pending))
        {
            existing->updatePending = existing->manifest.fingerprint != it->fingerprint || !it->valid();
            if (existing->state == QStringLiteral("运行中"))
                existing->failure = existing->updatePending
                    ? QStringLiteral("检测到插件更新，可在详情中热重载。%1").arg(it->failure) : QString();
            continue;
        }
        auto record = std::make_shared<Record>();
        record->key = it.key();
        record->source = source;
        record->manifest = it.value();
        if (!preference.activeRevision.isEmpty() &&
            !it->failure.startsWith(QStringLiteral("存在重复插件 ID"))) {
            auto installed = installedRevision(preference.activeRevision);
            if (installed.valid() && installed.id != record->key)
                installed.failure = QStringLiteral("已发布版本的插件 ID 不匹配");
            record->updatePending = !it->valid() || installed.fingerprint != it->fingerprint;
            record->manifest = installed;
        }
        for (const auto &entry : record->manifest.uiDiagnostics)
        {
            const auto diagnostic = entry.toObject();
            record->logs.append(QStringLiteral("WARN %1 [%2] %3").arg(diagnostic.value(QStringLiteral("code")).toString(),
                diagnostic.value(QStringLiteral("object")).toString(), diagnostic.value(QStringLiteral("message")).toString()));
        }
        while (record->logs.size() > 200) record->logs.removeFirst();
        record->failure = record->manifest.failure;
        if (!record->manifest.valid())
            record->state = record->failure.startsWith(QStringLiteral("需要升级")) ? QStringLiteral("需要升级") : QStringLiteral("不可用");
        else
        {
            if (!preference.fault.isEmpty())
            {
                record->state = QStringLiteral("运行故障");
                record->failure = preference.fault;
            }
        }
        records_[it.key()] = record;
    }
    const auto keys = records_.keys();
    for (const auto &key : keys)
        if (!discovered.contains(key))
        {
            auto record = records_[key];
            if (record->runtime)
            {
                record->updatePending = true;
                record->failure = QStringLiteral("插件目录已移除；停用后可卸载");
            }
            else
                records_.remove(key);
        }
    emit changed();
}
bool PluginManager::setEnabled(const QString &id, bool enabled, QString *error, bool prepared)
{
    auto record = records_.value(id);
    auto fail = [&](const QString &message)
    {
        if (error)
            *error = message;
        return false;
    };
    if (!record || !record->manifest.valid() || record->key != record->manifest.id)
        return fail(QStringLiteral("插件不可用"));
    if (writesBlocked_ || quiescing_ || stopped_ || publication_ || uninstallation_)
        return fail(QStringLiteral("应用正在退出"));
    if (enabled && record->updatePending)
        return fail(QStringLiteral("插件文件已更新，请先审阅并热重载"));
    if (enabled && record->state == QStringLiteral("停止中"))
        return fail(QStringLiteral("插件正在停止，请稍后再试"));
    if (enabled && record->runtime)
        return true;
    if (enabled && runningPluginCount() >= Plugins::MaxPlugins)
        return fail(QStringLiteral("最多同时运行 16 个插件"));
    if (!enabled && preparePluginStop && !prepared) {
        preparePluginStop(id, [this, id](bool allowed) {
            if (!allowed) return;
            QString error;
            if (!setEnabled(id, false, &error, true) && !error.isEmpty()) emit notification(QStringLiteral("停用插件失败"),error);
        });
        return true;
    }
    if (enabled)
    {
        if (!pin(record, true, error)) return false;
        record->automaticReload = Record::AutomaticReload::Available;
        startRecord(record);
    } else {
        auto candidate = ConfigManager::instance().config();
        candidate.pluginConfig.plugins[id].enabled = false;
        if (!ConfigManager::instance().commit(candidate, error)) return false;
        stopRecord(record, false);
    }
    emit changed();
    return true;
}
qsizetype PluginManager::runningPluginCount() const
{
    return std::count_if(records_.cbegin(), records_.cend(), [](const auto &record) { return bool(record->runtime); });
}

void PluginManager::startRecord(const std::shared_ptr<Record> &record, bool automaticReload)
{
    if (!record->manifest.valid() || record->runtime || record->key != record->manifest.id)
        return;
    const auto preference =
        ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id);
    const bool staged = publication_ && publication_->candidate == record;
    if (!staged && (preference.approvedVersion.isEmpty() || preference.grantedPermissions != record->manifest.permissions))
    {
        record->state = QStringLiteral("待重新授权");
        record->failure = QStringLiteral("插件权限已变化，请重新确认并启用");
        emit changed();
        return;
    }
    if (runningPluginCount() >= Plugins::MaxPlugins)
    {
        record->failure = QStringLiteral("最多同时运行 16 个插件");
        record->state = QStringLiteral("已停用");
        emit changed();
        return;
    }
    record->panel.reset(record->manifest);
    record->generation = ++generation_;
    record->lastAudio.invalidate();
    record->state = QStringLiteral("启动中");
    record->failure.clear();
    const auto id = record->manifest.id;
    const auto generation = record->generation;
    const auto previousFault = automaticReload ? preference.fault : QString();
    const auto permissions = staged ? record->manifest.permissions : preference.grantedPermissions;
    QMetaObject::invokeMethod(io_, [=] { io_->attach(id, generation, permissions); }, Qt::QueuedConnection);
    record->runtime = std::make_unique<PluginRuntime>(record->manifest, *watchdog_);
    connect(record->runtime.get(), &PluginRuntime::responseDelivered, this, &PluginManager::restartResponseDelivered);
    connect(
        record->runtime.get(), &PluginRuntime::request, this,
        [this, record, generation](const QString &requestId, const QString &method, const QJsonObject &args)
        {
            if (record->generation == generation && record->runtime)
                request(record, requestId, method, args);
        });
    connect(record->runtime.get(), &PluginRuntime::cancelRequest, this,
            [this, id, generation](const QString &requestId)
            {
                auto current = records_.value(id);
                if (current && current->generation == generation && current->audioRequest == requestId)
                    return stopAudio(current);
                QMetaObject::invokeMethod(
                    io_, [=] { io_->cancel(id, generation, requestId); }, Qt::QueuedConnection);
                actions_->cancel(actionRequests_.take(id + QLatin1Char('/') + requestId));
            });
    connect(record->runtime.get(), &PluginRuntime::started, this,
            [this, record, generation, previousFault]
            {
                if (record->generation != generation || !record->runtime ||
                    record->state != QStringLiteral("启动中"))
                    return;
                if (publication_ && publication_->candidate == record) {
                    finishPublication({});
                    return;
                }
                const auto registrationError = record->registrationError();
                if (!registrationError.isEmpty()) { fault(record,registrationError); return; }
                if (!previousFault.isEmpty())
                {
                    auto candidate = ConfigManager::instance().config();
                    auto &preference = candidate.pluginConfig.plugins[record->manifest.id];
                    if (preference.fault == previousFault)
                    {
                        preference.fault.clear();
                        QString error;
                        if (!ConfigManager::instance().commit(candidate, &error))
                        {
                            record->failure = QStringLiteral("自动重载已恢复运行，清除故障记录失败：%1").arg(error);
                            record->logs.append(QStringLiteral("WARN ") + record->failure);
                        }
                    }
                }
                record->runningSince.start();
                record->state = QStringLiteral("运行中");
                publishUi(record);
                emit changed();
                emit contributionsChanged();
            });
    connect(record->runtime.get(), &PluginRuntime::failed, this,
            [this, record, generation](const QString &error)
            {
                if (record->generation == generation && record->runtime) {
                    if (publication_ && publication_->candidate == record)
                        finishPublication(error);
                    else
                        fault(record, error);
                }
            });
    record->runtime->start();
    emit changed();
}
void PluginManager::fault(const std::shared_ptr<Record> &record, const QString &message)
{
    if (record->state == QStringLiteral("停止中"))
        return;
    if (!stopped_ && !recovery_ && record->state == QStringLiteral("运行中") &&
        (record->automaticReload == Record::AutomaticReload::Available ||
         (record->runningSince.isValid() && record->runningSince.durationElapsed() >= automaticReloadRecoveryTime)))
        record->automaticReload = Record::AutomaticReload::Pending;
    qCWarning(lcPlugins).noquote() << "Plugin runtime fault, id" << record->manifest.id
                                  << "reload pending" << (record->automaticReload == Record::AutomaticReload::Pending);
    record->failure = message.left(8192);
    record->logs.append(QStringLiteral("ERROR ") + record->failure);
    while (record->logs.size() > 200)
        record->logs.removeFirst();
    auto candidate = ConfigManager::instance().config();
    candidate.pluginConfig.plugins[record->manifest.id].fault = record->failure;
    QString error;
    if (!ConfigManager::instance().commit(candidate, &error))
        record->failure += QStringLiteral("\n故障记录保存失败：") + error;
    stopRecord(record, true);
    emit changed();
}
void PluginManager::stopRecord(const std::shared_ptr<Record> &record, bool fault)
{
    if (!fault)
        record->automaticReload = Record::AutomaticReload::Available;
    if (record->state == QStringLiteral("停止中"))
        return;
    stopAudio(record);
    actions_->cancelPlugin(record->manifest.id);
    record->stopFault = fault;
    record->state = QStringLiteral("停止中");
    emit changed();
    emit pluginStopped(record->manifest.id, fault);
    const auto id = record->manifest.id;
    const auto generation = record->generation;
    QMetaObject::invokeMethod(io_, [=] { io_->detach(id, generation); }, Qt::QueuedConnection);
    if (record->runtime)
    {
        record->runtime->disconnect(this);
        connect(record->runtime.get(), &PluginRuntime::failed, this,
                [this, record](const QString &message)
                {
                    record->failure = QStringLiteral("停用时发生异常：") + message.left(4096);
                    record->logs.append(record->failure);
                    emit changed();
                });
        connect(record->runtime.get(), &PluginRuntime::stopped, this,
                [this, record, generation]
                {
                    QTimer::singleShot(0, this, [this, record, generation] {
                        if (record->generation == generation && record->runtime)
                            finishStop(record);
                    });
                });
        record->runtime->beginStop();
    }
    else
        finishStop(record);
    emit contributionsChanged();
}
void PluginManager::finishStop(const std::shared_ptr<Record> &record)
{
    if (record->runtime)
    {
        record->runtime->disconnect(this);
        record->runtime.reset();
    }
    const auto id = record->manifest.id;
    record->windows.clear();
    record->deferred.clear();
    record->panel = {};
    record->pages.clear();
    record->components.clear();
    record->actions.clear();
    record->subscriptions.clear();
    const auto instances = views_.keys();
    for (const auto &view : instances)
        if (views_[view] == id)
            views_.remove(view);
    const auto pending = internal_.keys();
    for (const auto &token : pending)
        if (token.startsWith(id + QLatin1Char('/')))
        {
            auto item = internal_.take(token);
            if (item.context)
                item.callback(Plugins::error(QStringLiteral("PLUGIN_STOPPED"), QStringLiteral("插件已停止")),
                              {});
        }
    record->state = record->stopFault ? QStringLiteral("运行故障") : QStringLiteral("已停用");
    if (record->automaticReload == Record::AutomaticReload::Pending)
        scheduleAutomaticReload(id, record->generation);
    emit contributionsChanged();
    emit changed();
    if (!stopped_ && publication_) {
        if (publication_->candidate == record)
            finishPublication(publication_->failure);
        else if (publication_->previous == record && publication_->prepared)
            QTimer::singleShot(0, this, &PluginManager::activatePublication);
    }
    if (!stopped_ && uninstallation_ && uninstallation_->target == record && uninstallation_->prepared)
        QTimer::singleShot(0, this, &PluginManager::finishUninstallation);
}

void PluginManager::scheduleAutomaticReload(const QString &id, quint64 generation)
{
    QTimer::singleShot(automaticReloadDelay, this, [this, id, generation] {
        const auto record = records_.value(id);
        if (!record || record->generation != generation || record->automaticReload != Record::AutomaticReload::Pending)
            return;
        record->automaticReload = Record::AutomaticReload::Available;
        if (!acceptingWork() || recovery_ || record->runtime || runningPluginCount() >= Plugins::MaxPlugins)
            return;
        const auto &pluginConfig = ConfigManager::instance().config().pluginConfig;
        const auto preference = pluginConfig.plugins.value(id);
        if (pluginConfig.recoveryNextStart || !preference.enabled || preference.approvedVersion.isEmpty() ||
            preference.grantedPermissions != record->manifest.permissions)
            return;

        const auto revision = installedRevision(preference.activeRevision);
        if (!revision.valid() || revision.directory != record->manifest.directory ||
            revision.fingerprint != record->manifest.fingerprint)
            return;

        record->automaticReload = Record::AutomaticReload::Attempted;
        record->logs.append(QStringLiteral("INFO 正在自动重载插件"));
        while (record->logs.size() > 200)
            record->logs.removeFirst();
        startRecord(record, true);
    });
}
void PluginManager::stopAll()
{
    if (stopped_)
        return;
    stopped_ = true;
    writesBlocked_ = true;
    courses_->stop();
    for (const auto &record : records_)
        if (record->runtime)
        {
            stopRecord(record, false);
            if (record->runtime)
                record->runtime->stop();
            finishStop(record);
        }
    QMetaObject::invokeMethod(io_, [] {}, Qt::BlockingQueuedConnection);
    publication_.reset();
    uninstallation_.reset();
}
bool PluginManager::requestRecovery(QString *error)
{
    auto candidate = ConfigManager::instance().config();
    candidate.pluginConfig.recoveryNextStart = true;
    if (!ConfigManager::instance().commit(candidate, error))
        return false;
    emit restartRequested();
    return true;
}
QJsonObject PluginManager::courseSnapshot() const
{
    if(previewMode_) return {
        {QStringLiteral("profileSession"),QStringLiteral("preview")},{QStringLiteral("profileRevision"),QStringLiteral("0")},
        {QStringLiteral("tableRevision"),QStringLiteral("preview")},{QStringLiteral("date"),QDate::currentDate().toString(Qt::ISODate)},
        {QStringLiteral("name"),QStringLiteral("模拟课程")},{QStringLiteral("valid"),true},{QStringLiteral("error"),QString()},
        {QStringLiteral("classes"),QJsonArray{QJsonObject{{QStringLiteral("subject"),QStringLiteral("语文")},{QStringLiteral("startTime"),QStringLiteral("08:00:00")},{QStringLiteral("endTime"),QStringLiteral("08:45:00")}},QJsonObject{{QStringLiteral("subject"),QStringLiteral("数学")},{QStringLiteral("startTime"),QStringLiteral("09:00:00")},{QStringLiteral("endTime"),QStringLiteral("09:45:00")}}}},
        {QStringLiteral("phase"),2},{QStringLiteral("currentClassIndex"),0},{QStringLiteral("nextClassIndex"),1},
        {QStringLiteral("remainingSeconds"),1200},{QStringLiteral("countdownTarget"),QStringLiteral("preview")}};
    const auto &table = courses_->table();
    const auto &state = courses_->state();
    QJsonArray classes;
    for (const auto &course : table.classes)
        classes.append(
            QJsonObject{{QStringLiteral("subject"), course.subject},
                        {QStringLiteral("startTime"), course.startTime.toString(QStringLiteral("HH:mm:ss"))},
                        {QStringLiteral("endTime"), course.endTime.toString(QStringLiteral("HH:mm:ss"))}});
    return {
        {QStringLiteral("profileSession"), mutations_.session()},
        {QStringLiteral("profileRevision"), QString::number(ProfileManager::instance().revision())},
        {QStringLiteral("tableRevision"), QString::number(table.revision)},
        {QStringLiteral("date"), table.date.toString(Qt::ISODate)},
        {QStringLiteral("name"), table.name},
        {QStringLiteral("valid"), table.valid},
        {QStringLiteral("error"), table.error},
        {QStringLiteral("classes"), classes},
        {QStringLiteral("phase"), static_cast<int>(state.phase)},
        {QStringLiteral("currentClassIndex"), state.currentClassIndex},
        {QStringLiteral("nextClassIndex"), state.nextClassIndex},
        {QStringLiteral("remainingSeconds"), double(state.remainingSeconds)},
        {QStringLiteral("countdownTarget"),
         state.countdownTarget.toOffsetFromUtc(state.countdownTarget.offsetFromUtc()).toString(Qt::ISODate)}};
}
void PluginManager::broadcast(const QString &name, const QJsonValue &value)
{
    auto data = value.toObject();
    data.insert(QStringLiteral("sequence"), QString::number(++sequence_));
    for (const auto &record : records_)
        if (record->runtime && record->state == QStringLiteral("运行中") &&
            record->subscriptions.contains(name))
            record->runtime->event(name, data);
}
QJsonObject PluginManager::definition(const QString &plugin, const QString &kind, const QString &id) const
{
    const auto record = records_.value(plugin);
    if (!record || record->state != QStringLiteral("运行中"))
        return {};
    if (kind == QStringLiteral("window")) return record->windows.value(id);
    return kind == QStringLiteral("page") ? record->pages.value(id) : record->components.value(id);
}
QMap<QString, QString> PluginManager::componentTypes() const
{
    QMap<QString, QString> types;
    for (const auto &record : records_)
        if (record->state == QStringLiteral("运行中"))
            for (auto it = record->components.begin(); it != record->components.end(); ++it)
                types.insert(record->manifest.id + QLatin1Char('/') + it.key(),
                             record->manifest.name + QStringLiteral(" · ") +
                                 it->value(QStringLiteral("name")).toString(it.key()));
    return types;
}
void PluginManager::createView(const QString &plugin, const QString &kind, const QString &contribution,
                               const QString &instance, const QJsonObject &settings, const QString &componentInstance)
{
    auto record = records_.value(plugin);
    if (!record || !record->runtime || record->state != QStringLiteral("运行中"))
        return;
    views_[instance] = plugin;
    record->runtime->event(QStringLiteral("ui.created"),
                           QJsonObject{{QStringLiteral("instanceId"), instance},
                                       {QStringLiteral("kind"), kind},
                                       {QStringLiteral("contributionId"), contribution},
                                       {QStringLiteral("settings"), settings},
                                       {QStringLiteral("componentInstance"), componentInstance}});
}
void PluginManager::releaseView(const QString &instance)
{
    auto record = records_.value(views_.take(instance));
    if (record && record->runtime)
        record->runtime->event(QStringLiteral("ui.destroyed"),
                               QJsonObject{{QStringLiteral("instanceId"), instance}});
}
void PluginManager::viewEvent(const QString &plugin, const QString &name, const QJsonObject &event)
{
    const auto record=records_.value(plugin);
    if(record && record->runtime && record->state==QStringLiteral("运行中")) record->runtime->event(name,event);
}
void PluginManager::dispatchGuard(const QString &instance, const QString &operation, const QString &token)
{
    viewEvent(views_.value(instance),QStringLiteral("ui.guard"),{{QStringLiteral("instanceId"),instance},{QStringLiteral("operation"),operation},{QStringLiteral("token"),token}});
}
void PluginManager::storage(const QString &plugin, const QString &method, const QJsonObject &args,
                            QObject *context, Completion callback)
{
    auto record = records_.value(plugin);
    if (!record || !record->runtime)
    {
        callback(Plugins::error(QStringLiteral("PLUGIN_STOPPED"), QStringLiteral("插件已停止")), {});
        return;
    }
    const auto requestId = QStringLiteral("host-") + QString::number(++internalRequest_);
    internal_.insert(plugin + QLatin1Char('/') + requestId, {context, std::move(callback)});
    const auto generation = record->generation;
    QMetaObject::invokeMethod(
        io_, [=] { io_->request(plugin, generation, requestId, method, args); }, Qt::QueuedConnection);
}

void PluginManager::request(const std::shared_ptr<Record> &record, const QString &id, const QString &method,
                            const QJsonObject &args)
{
    const auto generation = record->generation;
    const auto before = args.value(QStringLiteral("expectedRevision")).toString();
    auto reply = [record, id, method, generation, before](const QJsonObject &error = {},
                                                          const QJsonValue &result = QJsonValue())
    {
        if (method == QStringLiteral("profiles.applyChanges") || method == QStringLiteral("settings.update") ||
            method == QStringLiteral("settings.updateConfig") || method == QStringLiteral("settings.manage"))
        {
            const auto revision = result.toObject().value(QStringLiteral("revision")).toString();
            const auto after = !revision.isEmpty() ? revision : QString::number(method == QStringLiteral("profiles.applyChanges")
                                                   ? ProfileManager::instance().revision()
                                                   : ConfigManager::instance().revision());
            const auto audit =
                QStringLiteral("Plugin %1 %2 #%3 revision %4 -> %5: %6")
                    .arg(record->manifest.id, method, id,
                         QRegularExpression(QStringLiteral("\\A[0-9]{1,20}\\z")).match(before).hasMatch()
                             ? before
                             : QStringLiteral("invalid"),
                         after, error.value(QStringLiteral("code")).toString(QStringLiteral("OK")));
            record->logs.append(audit);
            while (record->logs.size() > 200)
                record->logs.removeFirst();
            qCInfo(lcPlugins).noquote() << audit;
        }
        if (record->generation == generation && record->runtime && record->state != QStringLiteral("停止中")) {
            const bool acknowledge = method == QStringLiteral("settings.manage") && error.isEmpty() &&
                result.toObject().value(QStringLiteral("restartAccepted")).toBool();
            record->runtime->deliver(id, error, result, acknowledge);
        }
    };
    const bool stagedCandidate = publication_ && publication_->candidate == record;
    const auto approvedPermissions =
        ConfigManager::instance().config().pluginConfig.plugins.value(record->manifest.id).grantedPermissions;
    const auto permissions = stagedCandidate ? record->manifest.permissions : approvedPermissions;
    auto denied = [&]
    { reply(Plugins::error(QStringLiteral("PERMISSION_DENIED"), QStringLiteral("未授予此能力"))); };
    auto unapprovedRead = [&]
    { reply(Plugins::error(QStringLiteral("PERMISSION_DENIED"), QStringLiteral("候选插件尚未完成授权提交，暂不可读取业务数据"))); };
    const bool starting = record->state == QStringLiteral("启动中");
    if (stopped_ || record->state == QStringLiteral("停止中"))
    {
        reply(Plugins::error(QStringLiteral("PLUGIN_STOPPED"), QStringLiteral("宿主或插件正在停止")));
        return;
    }
    const bool guardSave = guardRequest && guardRequest(record->manifest.id,args);
    const bool newSettingsWrite = method == QStringLiteral("settings.updateConfig") || method == QStringLiteral("settings.manage");
    if (newSettingsWrite && (starting || !acceptingWork())) {
        reply(Plugins::error(QStringLiteral("CANCELED"), QStringLiteral("当前不可写入应用设置")));
        return;
    }
    if (quiescing_ && !guardSave && (method == QStringLiteral("profiles.applyChanges") || method == QStringLiteral("settings.update") ||
        method == QStringLiteral("storage.set") || method == QStringLiteral("storage.remove") || method == QStringLiteral("storage.commit") ||
        method == QStringLiteral("http.request") || method == QStringLiteral("notifications.show") || method == QStringLiteral("actions.invoke"))) {
        reply(Plugins::error(QStringLiteral("CANCELED"),QStringLiteral("正在处理未保存更改"))); return;
    }
    if(previewMode_ && (method==QStringLiteral("http.request") || method==QStringLiteral("notifications.show"))) {
        reply(Plugins::error(QStringLiteral("PERMISSION_DENIED"),QStringLiteral("隔离预览禁止外部网络和系统通知")));return;
    }
    if (method.startsWith(QStringLiteral("audio."))) {
        if (!permissions.value(QStringLiteral("audio")).toBool() ||
            !record->manifest.permissions.value(QStringLiteral("audio")).toBool()) return denied();
        if ((starting || writesBlocked_ || quiescing_) &&
            (method == QStringLiteral("audio.play") || method == QStringLiteral("audio.speak"))) {
            reply(Plugins::error(QStringLiteral("CANCELED"), QStringLiteral("当前不可播放声音")));
            return;
        }
        return requestAudio(record, id, method, args, permissions, reply);
    }
    if (contributionRequest(record,id,method,args)) return;
    if (method == QStringLiteral("log"))
    {
        const auto line = QDateTime::currentDateTime().toString(Qt::ISODate) + QLatin1Char(' ') +
                          args.value(QStringLiteral("level")).toString() + QLatin1Char(' ') +
                          args.value(QStringLiteral("message")).toString().left(2048);
        record->logs.append(line);
        while (record->logs.size() > 200)
            record->logs.removeFirst();
        reply();
        return;
    }
    if (method == QStringLiteral("events.subscribe"))
    {
        const auto name = args.value(QStringLiteral("name")).toString();
        bool allowed = false;
        if (name.startsWith(QStringLiteral("course.")) || name.startsWith(QStringLiteral("courses.")))
            allowed = permissions.value(QStringLiteral("courses")).toString() == QStringLiteral("read");
        else if (name == QStringLiteral("screens.changed"))
            allowed = record->manifest.apiVersion == 3;
        else if (name == QStringLiteral("profile.changed"))
            allowed = permissions.contains(QStringLiteral("profiles"));
        else
            allowed = QStringList{QStringLiteral("theme.changed"), QStringLiteral("ui.created"),
                                  QStringLiteral("ui.destroyed"), QStringLiteral("ui.action"),
                                  QStringLiteral("ui.signal")}
                          .contains(name);
        if (!allowed)
        {
            denied();
            return;
        }
        record->subscriptions.insert(name);
        reply();
        if (name.startsWith(QStringLiteral("courses.")) &&
            (!stagedCandidate || approvedPermissions.value(QStringLiteral("courses")).toString() == QStringLiteral("read")))
            record->runtime->event(name, courseSnapshot());
        return;
    }
    if (method == QStringLiteral("courses.getSnapshot"))
    {
        if (permissions.value(QStringLiteral("courses")).toString() != QStringLiteral("read"))
        {
            denied();
            return;
        }
        if (stagedCandidate && approvedPermissions.value(QStringLiteral("courses")).toString() != QStringLiteral("read"))
        {
            unapprovedRead();
            return;
        }
        reply({}, courseSnapshot());
        return;
    }
    if (method == QStringLiteral("profiles.getCurrent"))
    {
        if (!permissions.contains(QStringLiteral("profiles")))
        {
            denied();
            return;
        }
        if (stagedCandidate && !approvedPermissions.contains(QStringLiteral("profiles")))
        {
            unapprovedRead();
            return;
        }
        reply({}, mutations_.snapshot());
        return;
    }
    if (method == QStringLiteral("profiles.applyChanges"))
    {
        if (permissions.value(QStringLiteral("profiles")).toString() != QStringLiteral("write-current"))
        {
            denied();
            return;
        }
        if (starting || writesBlocked_)
        {
            reply(Plugins::error(QStringLiteral("CANCELED"),
                                 QStringLiteral("激活或退出准备期间不可修改业务数据")));
            return;
        }
        if (editorDirty && editorDirty())
        {
            reply(Plugins::error(QStringLiteral("EDITOR_DIRTY"), QStringLiteral("档案编辑器存在未保存草稿")));
            return;
        }
        QJsonValue result;
        const auto error = mutations_.apply(args, result);
        reply(error, result);
        if (error.isEmpty())
            emit profileWritten(result.toObject().value(QStringLiteral("canceledDates")).toArray());
        record->logs.append(QStringLiteral("profiles.applyChanges: ") +
                            error.value(QStringLiteral("code")).toString(QStringLiteral("OK")));
        return;
    }
    if (method == QStringLiteral("settings.get"))
    {
        if (!permissions.contains(QStringLiteral("settings")))
        {
            denied();
            return;
        }
        if (stagedCandidate && !approvedPermissions.contains(QStringLiteral("settings")))
        {
            unapprovedRead();
            return;
        }
        const auto &config = ConfigManager::instance().config();
        reply({},
              QJsonObject{{QStringLiteral("revision"), QString::number(ConfigManager::instance().revision())},
                          {QStringLiteral("themeColor"), config.appearanceConfig.themeColor},
                          {QStringLiteral("themeMode"), static_cast<int>(config.appearanceConfig.themeMode)},
                          {QStringLiteral("courseBarEnabled"), config.courseBarConfig.enable},
                          {QStringLiteral("courseBarHeight"), config.courseBarConfig.height},
                          {QStringLiteral("componentSpacing"), config.courseBarConfig.componentSpacing}});
        return;
    }
    if (method == QStringLiteral("settings.update"))
    {
        const auto access = permissions.value(QStringLiteral("settings")).toString();
        if (access != QStringLiteral("write") && access != QStringLiteral("write-config"))
        {
            denied();
            return;
        }
        if (starting || writesBlocked_)
        {
            reply(Plugins::error(QStringLiteral("CANCELED"), QStringLiteral("当前不可写入")));
            return;
        }
        if (args.value(QStringLiteral("expectedRevision")).toString() !=
            QString::number(ConfigManager::instance().revision()))
        {
            reply(Plugins::error(QStringLiteral("CONFLICT"), QStringLiteral("设置已变化")));
            return;
        }
        if (!args.value(QStringLiteral("changes")).isObject())
        {
            reply(Plugins::error(QStringLiteral("INVALID_ARGUMENT"), QStringLiteral("changes 必须是对象")));
            return;
        }
        auto candidate = ConfigManager::instance().config();
        const auto changes = args.value(QStringLiteral("changes")).toObject();
        for (auto it = changes.begin(); it != changes.end(); ++it)
        {
            bool valid = true;
            if (it.key() == QStringLiteral("themeColor") && it.value().isString() &&
                QRegularExpression(QStringLiteral("\\A#[0-9a-fA-F]{6}\\z"))
                    .match(it.value().toString())
                    .hasMatch())
                candidate.appearanceConfig.themeColor = it.value().toString();
            else if (it.key() == QStringLiteral("themeMode") && it.value().isDouble() &&
                     it.value().toDouble() == it.value().toInt() && it.value().toInt(-1) >= 0 &&
                     it.value().toInt() <= 2)
                candidate.appearanceConfig.themeMode = static_cast<AppearanceThemeMode>(it.value().toInt());
            else if (it.key() == QStringLiteral("courseBarEnabled") && it.value().isBool())
                candidate.courseBarConfig.enable = it.value().toBool();
            else if (it.key() == QStringLiteral("courseBarHeight") && it.value().isDouble() &&
                     it.value().toDouble() == it.value().toInt() && it.value().toInt() >= 24 &&
                     it.value().toInt() <= 200)
                candidate.courseBarConfig.height = it.value().toInt();
            else if (it.key() == QStringLiteral("componentSpacing") && it.value().isDouble() &&
                     it.value().toDouble() == it.value().toInt() && it.value().toInt() >= 0 &&
                     it.value().toInt() <= CourseBarConfig::MaximumSpacing)
                candidate.courseBarConfig.componentSpacing = it.value().toInt(-1);
            else
                valid = false;
            if (!valid)
            {
                reply(Plugins::error(QStringLiteral("INVALID_ARGUMENT"),
                                     QStringLiteral("无效或不允许的设置字段：%1").arg(it.key())));
                return;
            }
        }
        QString error;
        if (!ConfigManager::instance().commit(candidate, &error))
        {
            reply(Plugins::error(QStringLiteral("SAVE_FAILED"), error));
            return;
        }
        ThemeManager::instance().applyConfiguredTheme();
        reply({}, QJsonObject{
                      {QStringLiteral("revision"), QString::number(ConfigManager::instance().revision())}});
        return;
    }
    if (method == QStringLiteral("settings.getConfig") || newSettingsWrite)
    {
        auto settingsPermissions = permissions;
        if (stagedCandidate) {
            if (!approvedPermissions.contains(QStringLiteral("settings")))
                settingsPermissions.remove(QStringLiteral("settings"));
            if (settingsPermissions.value(QStringLiteral("restrictedSettings")) !=
                approvedPermissions.value(QStringLiteral("restrictedSettings")))
                settingsPermissions.remove(QStringLiteral("restrictedSettings"));
        }
        requestSettings(record->manifest.id, settingsPermissions, method, args, reply);
        return;
    }
    if (method.startsWith(QStringLiteral("storage.")) || method == QStringLiteral("http.request"))
    {
        if ((writesBlocked_ || starting) && method != QStringLiteral("storage.get") && method != QStringLiteral("storage.read"))
        {
            reply(Plugins::error(QStringLiteral("CANCELED"),
                                 QStringLiteral("激活阶段仅允许读取存储；在定时任务或事件中发起其他操作")));
            return;
        }
        const auto plugin = record->manifest.id;
        const auto generation = record->generation;
        QMetaObject::invokeMethod(
            io_, [=] { io_->request(plugin, generation, id, method, args); }, Qt::QueuedConnection);
        return;
    }
    if (method == QStringLiteral("notifications.show"))
    {
        if (!permissions.value(QStringLiteral("notifications")).toBool())
        {
            denied();
            return;
        }
        const auto now = QDateTime::currentMSecsSinceEpoch();
        if (starting || now - record->lastNotification < 3000)
        {
            reply(Plugins::error(QStringLiteral("RATE_LIMITED"), QStringLiteral("通知限速或插件仍在激活")));
            return;
        }
        record->lastNotification = now;
        emit notification(args.value(QStringLiteral("title")).toString().left(128),
                          args.value(QStringLiteral("message")).toString().left(512));
        reply();
        return;
    }
    reply(Plugins::error(QStringLiteral("NOT_FOUND"), method));
}
