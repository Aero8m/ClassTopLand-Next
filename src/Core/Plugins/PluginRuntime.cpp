#include "PluginRuntime.h"
#include "PluginWatchdog.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <private/qqmljsengine_p.h>
#include <private/qqmljslexer_p.h>
#include <private/qqmljsparser_p.h>
#include <private/qqmljsast_p.h>
#include <QAbstractEventDispatcher>
#include <QJSEngine>
#include <QJSValue>
#include <QJsonArray>
#include <QJsonDocument>
#include <QResource>
#include <QTimer>
#include <QElapsedTimer>
#include <QSet>

// Resolve dependencies against the approved inventory, never against an importer-supplied URL.
// Qt's module grammar permits static imports and re-exports. Stage only verified bytes,
// replacing each specifier with a generated sibling name before QJSEngine sees the source.
static bool prepareModules(const Plugins::Manifest &manifest, const QTemporaryDir &modules, QString &error)
{
    using namespace QQmlJS;
    error = QStringLiteral("无法创建隔离模块目录");
    if (!modules.isValid()) return false;
    const QDir root(manifest.directory);
    QStringList pending{root.relativeFilePath(manifest.entry)};
    for (qsizetype index = 0; index < pending.size(); ++index) {
        const QString path = pending.at(index);
        error = QStringLiteral("模块不在授权快照内或内容已变化：%1").arg(path);
        QFile file(root.filePath(path));
        if (!manifest.fileHashes.contains(path) || !Plugins::within(manifest.directory, file.fileName()) ||
            !file.open(QIODevice::ReadOnly)) return false;
        const auto bytes = file.read(2 * 1024 * 1024 + 1);
        if (bytes.size() > 2 * 1024 * 1024 || !bytes.isValidUtf8() ||
            QCryptographicHash::hash(bytes, QCryptographicHash::Sha256) != manifest.fileHashes.value(path))
            return false;
        QString code = QString::fromUtf8(bytes);
        Engine engine;
        Lexer lexer(&engine);
        lexer.setCode(code, 1, false);
        Parser parser(&engine);
        if (!parser.parseModule()) {
            error = path + QStringLiteral("：") + parser.errorMessage();
            return false;
        }
        const auto module = AST::cast<AST::ESModule *>(parser.rootNode());
        if (!module) return false;
        QList<SourceLocation> locations;
        for (auto *item = module->body; item; item = item->next) {
            if (auto *node = AST::cast<AST::ImportDeclaration *>(item->statement))
                locations.append(node->fromClause ? node->fromClause->moduleSpecifierToken : node->moduleSpecifierToken);
            else if (auto *node = AST::cast<AST::ExportDeclaration *>(item->statement); node && node->fromClause)
                locations.append(node->fromClause->moduleSpecifierToken);
        }
        while (!locations.isEmpty()) {
            const auto loc = locations.takeLast();
            if (loc.length < 3 || loc.end() > code.size()) return false;
            const auto spec = code.mid(loc.offset + 1, loc.length - 2);
            if ((!spec.startsWith(QStringLiteral("./")) && !spec.startsWith(QStringLiteral("../"))) ||
                spec.contains(QLatin1Char('\\')) || spec.contains(QLatin1Char(':')) ||
                spec.contains(QChar::Null)) return false;
            const auto dep = QDir::cleanPath(QFileInfo(path).path() + QLatin1Char('/') + spec);
            if (!manifest.fileHashes.contains(dep)) return false;
            if (!pending.contains(dep)) pending.append(dep);
            code.replace(loc.offset, loc.length, QStringLiteral("\"./%1.mjs\"").arg(pending.indexOf(dep)));
        }
        QFile output(modules.filePath(QString::number(index) + QStringLiteral(".mjs")));
        const auto staged = code.toUtf8();
        if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly) ||
            output.write(staged) != staged.size() || !output.flush()) {
            error = output.errorString();
            return false;
        }
    }
    return true;
}

class PluginWorker;
class PluginBridge final : public QObject
{
    Q_OBJECT
  public:
    explicit PluginBridge(PluginWorker *worker);
    Q_INVOKABLE QString send(const QString &method, const QString &json);
    Q_INVOKABLE void cancel(const QString &id);

  private:
    PluginWorker *worker_;
};

class PluginWorker final : public QObject
{
    Q_OBJECT
  public:
    PluginWorker(const Plugins::Manifest &manifest, PluginWatchdog &watchdog)
        : manifest_(manifest), watch_(watchdog, this, [this] {
              if (!failed_ && !stopping_)
                  fail(QStringLiteral("脚本事件循环超时"));
          }) {}
    ~PluginWorker() override
    {
        shutdown();
    }
    void load();
    void shutdown();
    QString send(const QString &method, const QString &json);
    void cancel(const QString &id);
    void deliver(const QString &id, const QJsonObject &error, const QJsonValue &result, bool retain = false);
    void event(const QString &name, const QJsonValue &value);
    void interrupt() { watch_.interrupt(); }
  signals:
    void started();
    void failed(const QString &message);
    void request(const QString &id, const QString &method, const QJsonObject &args);
    void cancelRequest(const QString &id);
    void eventProcessed();

  private:
    bool call(const QJSValue &fn, const QJSValueList &args, bool deactivating = false);
    void fail(const QString &message);
    Plugins::Manifest manifest_;
    PluginWatchdog::Registration watch_;
    std::unique_ptr<QJSEngine> engine_;
    QJSValue module_, invoke_, complete_, dispatch_, context_, parseJson_;
    QHash<QString, QTimer *> timers_;
    QSet<QString> pending_;
    quint64 serial_ = 0;
    QElapsedTimer rateClock_;
    int requests_ = 0;
    bool failed_ = false, stopping_ = false;
};

PluginBridge::PluginBridge(PluginWorker *worker) : QObject(worker), worker_(worker) {}
QString PluginBridge::send(const QString &method, const QString &json)
{
    return worker_->send(method, json);
}
void PluginBridge::cancel(const QString &id)
{
    worker_->cancel(id);
}

void PluginWorker::load()
{
    using Result = PluginWatchdog::Registration::Result;
    const auto bootstrapPath = QStringLiteral(":/plugins/PluginBootstrap.js");
    static const auto bootstrap = QString::fromUtf8(QResource(bootstrapPath).uncompressedData());
    if (bootstrap.isEmpty())
    {
        fail(QStringLiteral("无法读取插件运行时脚本：%1").arg(bootstrapPath));
        return;
    }

    rateClock_.start();
    engine_ = std::make_unique<QJSEngine>();
    if (!watch_.attach(engine_.get()))
        return;
    auto *dispatcher = QAbstractEventDispatcher::instance();
    connect(dispatcher, &QAbstractEventDispatcher::awake, this, [this] { watch_.awake(); });
    connect(dispatcher, &QAbstractEventDispatcher::aboutToBlock, this, [this] { watch_.aboutToBlock(); });

    if (!watch_.beginScript())
        return;
    parseJson_ = engine_->globalObject().property(QStringLiteral("JSON")).property(QStringLiteral("parse"));
    auto *bridge = new PluginBridge(this);
    QJSEngine::setObjectOwnership(bridge, QJSEngine::CppOwnership);
    auto boot = engine_->evaluate(bootstrap, bootstrapPath);
    if (boot.isCallable())
        boot = boot.call({engine_->newQObject(bridge), QJSValue(manifest_.apiVersion)});
    invoke_ = boot.property(QStringLiteral("invoke"));
    complete_ = boot.property(QStringLiteral("complete"));
    dispatch_ = boot.property(QStringLiteral("dispatch"));
    context_ = boot.property(QStringLiteral("context"));
    const auto bootstrapResult = watch_.finishScript();
    if (bootstrapResult == Result::Stopped)
        return;
    if (bootstrapResult == Result::TimedOut || boot.isError() || !invoke_.isCallable())
    {
        fail(QStringLiteral("脚本运行环境初始化失败：%1").arg(boot.toString()));
        return;
    }

    QTemporaryDir modules;
    QString error;
    if (!prepareModules(manifest_, modules, error)) {
        fail(error);
        return;
    }
    if (!watch_.beginScript())
        return;
    module_ = engine_->importModule(modules.filePath(QStringLiteral("0.mjs")));
    const auto moduleResult = watch_.finishScript();
    if (moduleResult == Result::Stopped)
        return;
    auto activate = module_.property(QStringLiteral("activate"));
    if (moduleResult == Result::TimedOut || module_.isError() || !activate.isCallable())
    {
        fail(moduleResult == Result::TimedOut
                 ? QStringLiteral("模块加载超时")
                 : QStringLiteral("模块加载失败或缺少 activate：%1")
                       .arg(module_.isError() ? module_.toString() : QStringLiteral("无有效导出")));
        return;
    }
    if (call(activate, {context_}))
        emit started();
}
void PluginWorker::fail(const QString &message)
{
    failed_ = true;
    emit failed(message);
}

bool PluginWorker::call(const QJSValue &fn, const QJSValueList &args, bool deactivating)
{
    using Result = PluginWatchdog::Registration::Result;
    if (failed_ || !fn.isCallable() || !watch_.beginScript(deactivating))
        return false;
    auto array = engine_->newArray(args.size());
    for (int i = 0; i < args.size(); ++i)
        array.setProperty(i, args[i]);
    auto result = invoke_.call({fn, array});
    const auto text = result.toString();
    const auto callResult = watch_.finishScript();
    if (callResult == Result::Stopped)
        return false;
    if (callResult == Result::TimedOut)
    {
        fail(QStringLiteral("脚本执行超过 2 秒"));
        return false;
    }
    const auto status = QJsonDocument::fromJson(text.toUtf8()).object();
    if (!status.value(QStringLiteral("ok")).toBool())
    {
        fail(result.isError() ? text : status.value(QStringLiteral("message")).toString() + QLatin1Char('\n') +
                                           status.value(QStringLiteral("stack")).toString());
        return false;
    }
    return true;
}
QString PluginWorker::send(const QString &method, const QString &json)
{
    if (stopping_ || failed_ || json.toUtf8().size() > Plugins::MaxMessageBytes || pending_.size() >= 128)
        return {};
    if (rateClock_.elapsed() >= 1000)
    {
        rateClock_.restart();
        requests_ = 0;
    }
    if (++requests_ > 200)
        return {};
    QJsonParseError parse;
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &parse);
    if (parse.error != QJsonParseError::NoError || !doc.isObject())
        return {};
    const auto id = QString::number(++serial_);
    const auto args = doc.object();
    if (method.startsWith(QStringLiteral("timer.")))
    {
        const int ms = args.value(QStringLiteral("ms")).toInt();
        if (ms < 100 || timers_.size() >= 64)
            return {};
        auto *timer = new QTimer(this);
        timer->setInterval(ms);
        timer->setSingleShot(method == QStringLiteral("timer.after"));
        timers_.insert(id, timer);
        connect(timer, &QTimer::timeout, this,
                [this, id, timer]
                {
                    bool keep = !timer->isSingleShot();
                    deliver(id, {}, QJsonValue(), keep);
                    if (!keep)
                    {
                        timers_.remove(id);
                        timer->deleteLater();
                    }
                });
        timer->start();
    }
    else
    {
        pending_.insert(id);
        emit request(id, method, args);
    }
    return id;
}
void PluginWorker::cancel(const QString &id)
{
    if (auto *timer = timers_.take(id))
    {
        timer->stop();
        timer->deleteLater();
    }
    if (pending_.remove(id))
        emit cancelRequest(id);
}
void PluginWorker::deliver(const QString &id, const QJsonObject &error, const QJsonValue &result, bool)
{
    if (stopping_ || failed_ || !engine_)
        return;
    pending_.remove(id);
    auto scopedError = error;
    if (!scopedError.isEmpty())
        scopedError.insert(QStringLiteral("requestId"), id);
    QJSValue response;
    if (result.isArray() || result.isObject()) {
        // QVariant lists become Qt sequence objects. Parse structured replies as native JavaScript JSON values.
        const auto document = result.isArray() ? QJsonDocument(result.toArray()) : QJsonDocument(result.toObject());
        response = parseJson_.call({QJSValue(QString::fromUtf8(document.toJson(QJsonDocument::Compact)))});
    } else {
        response = engine_->toScriptValue(result.toVariant());
    }
    call(complete_, {QJSValue(id),
                     scopedError.isEmpty() ? QJSValue(QJSValue::NullValue)
                                           : engine_->toScriptValue(scopedError.toVariantMap()),
                     response});
}
void PluginWorker::event(const QString &name, const QJsonValue &value)
{
    if (name == "window.result")
    {
        const auto result = value.toObject();
        deliver(result.value("id").toString(), result.value("error").toObject(), result.value("result"), false);
    }
    else if (!stopping_ && !failed_ && engine_)
        call(dispatch_, {QJSValue(name), engine_->toScriptValue(value.toVariant())});
    emit eventProcessed();
}
void PluginWorker::shutdown()
{
    if (stopping_)
        return;
    stopping_ = true;
    for (auto *timer : timers_)
        timer->stop();
    timers_.clear();
    pending_.clear();
    if (engine_ && !failed_)
        call(module_.property(QStringLiteral("deactivate")), {context_}, true);
    watch_.detach();
    module_ = invoke_ = complete_ = dispatch_ = context_ = parseJson_ = QJSValue();
    engine_.reset();
}
PluginRuntime::PluginRuntime(const Plugins::Manifest &manifest, PluginWatchdog &watchdog, QObject *parent)
    : QObject(parent), worker_(new PluginWorker(manifest, watchdog))
{
    worker_->moveToThread(&thread_);
    connect(&thread_, &QThread::finished, worker_, &QObject::deleteLater);
    connect(&thread_, &QThread::finished, this, &PluginRuntime::stopped);
    connect(worker_, &PluginWorker::started, this, &PluginRuntime::started);
    connect(worker_, &PluginWorker::failed, this, &PluginRuntime::failed);
    connect(worker_, &PluginWorker::request, this, &PluginRuntime::request);
    connect(worker_, &PluginWorker::cancelRequest, this, &PluginRuntime::cancelRequest);
    connect(worker_, &PluginWorker::eventProcessed, this,
            [this]
            {
                eventPending_ = false;
                nextEvent();
            });
    connect(&thread_, &QThread::started, worker_, &PluginWorker::load);
}
PluginRuntime::~PluginRuntime()
{
    stop();
}
void PluginRuntime::start()
{
    thread_.start();
}
void PluginRuntime::beginStop()
{
    if (stopping_)
        return;
    stopping_ = true;
    if (!thread_.isRunning())
        return;
    worker_->interrupt();
    QMetaObject::invokeMethod(
        worker_,
        [this]
        {
            worker_->shutdown();
            thread_.quit();
        },
        Qt::QueuedConnection);
}
void PluginRuntime::stop()
{
    beginStop();
    if (thread_.isRunning())
        thread_.wait();
}
void PluginRuntime::deliver(const QString &id, const QJsonObject &error, const QJsonValue &result, bool acknowledge)
{
    if (QJsonDocument(QJsonArray{result}).toJson(QJsonDocument::Compact).size() > Plugins::MaxMessageBytes)
    {
        deliver(id, Plugins::error(QStringLiteral("RATE_LIMITED"), QStringLiteral("宿主结果超过 256 KiB")), QJsonValue(), acknowledge);
        return;
    }
    if (!stopping_)
        QMetaObject::invokeMethod(
            worker_, [=] {
                worker_->deliver(id, error, result);
                if (acknowledge) emit responseDelivered();
            }, Qt::QueuedConnection);
}
void PluginRuntime::event(const QString &name, const QJsonValue &value)
{
    if (stopping_)
        return;
    if (QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact).size() > Plugins::MaxMessageBytes)
    { emit failed(QStringLiteral("事件数据超过 256 KiB，已停止插件事件流")); return; }
    if (name == QStringLiteral("courses.tableChanged"))
        events_.removeIf([](const auto &item)
                         { return item.first == QStringLiteral("courses.stateChanged"); });
    if (name == QStringLiteral("courses.stateChanged"))
        for (auto &event : events_)
            if (event.first == name)
            {
                event.second = value;
                return;
            }
    // A modal resize loop may deliver many geometry events in a single frame.
    if (name == "window.event" && !events_.isEmpty() && events_.back().first == name)
    {
        const auto previous = events_.back().second.toObject();
        const auto next = value.toObject();
        if ((next.value("name") == "move" || next.value("name") == "resize") &&
            previous.value("name") == next.value("name") && previous.value("instanceId") == next.value("instanceId"))
        {
            events_.back().second = value;
            return;
        }
    }
    if (events_.size() >= 128)
    {
        emit failed(QStringLiteral("事件积压超过 128 条，插件已隔离"));
        return;
    }
    events_.enqueue(qMakePair(name, value));
    nextEvent();
}
void PluginRuntime::nextEvent()
{
    if (stopping_ || eventPending_ || events_.isEmpty())
        return;
    const auto event = events_.dequeue();
    eventPending_ = true;
    QMetaObject::invokeMethod(
        worker_, [this, event] { worker_->event(event.first, event.second); }, Qt::QueuedConnection);
}
#include "PluginRuntime.moc"
