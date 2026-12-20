#include "AutomationRun.h"
#include <QElapsedTimer>
#include "../ConfigManager/ConfigManager.h"
#include "../Plugins/PluginActionRegistry.h"
#include "Platform.h"
#include <QDesktopServices>
#include <QFileInfo>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QProcess>
#include <QRegularExpression>

AutomationRun::AutomationRun(AutomationService* owner, const ReminderRule& rule, int index)
    : QObject(owner), id(rule.id), owner_(owner), name_(rule.name)
{
    stack_.append(Block{Automation::flow(rule).value("steps").toArray()});
    const auto& table = owner->courses_->table();
    if (index >= 0 && index < table.classes.size()) {
        vars_["科目"] = table.classes[index].subject;
        vars_["节次"] = QString::number(index + 1);
    }
    vars_["星期"] = QString::number(
        table.valid && table.date == QDate::currentDate() ? table.sourceWeekday : QDate::currentDate().dayOfWeek());
}
void AutomationRun::cancel()
{
    canceled_ = true;
    if (completed) {
        auto callback = std::move(completed);
        callback(successful && !actionFailed);
    }
    for (auto* reply : findChildren<QNetworkReply*>()) {
        disconnect(reply, nullptr, this, nullptr);
        reply->abort();
    }
    deleteLater();
}
void AutomationRun::runBeforeSleep()
{
    beforeSleep_ = true;
    QElapsedTimer elapsed;
    elapsed.start();
    continuation_ = [this] { step(); };
    while (!canceled_ && continuation_ && elapsed.elapsed() < 100) {
        auto next = std::move(continuation_);
        continuation_ = {};
        next();
    }
    if (!canceled_) {
        owner_->report(name_ + tr("：休眠前执行超时或遇到等待、异步动作，已停止"));
        owner_->finish(this);
    }
}

void AutomationRun::later(int ms)
{
    if (canceled_) return;
    if (beforeSleep_) {
        if (!ms) continuation_ = [this] { step(); };
        return;
    }
    if (owner_->asleep_) {
        owner_->finish(this);
        return;
    }
    QTimer::singleShot(ms, Qt::PreciseTimer, this, &AutomationRun::step);
}
QString AutomationRun::expand(const QString& text) const
{
    static const QRegularExpression token(QStringLiteral(R"(\{([^{}\r\n]+)\})"));
    QString out;
    qsizetype pos = 0;
    auto it = token.globalMatch(text);
    while (it.hasNext()) {
        const auto m = it.next();
        out += text.mid(pos, m.capturedStart() - pos) + vars_.value(m.captured(1), m.captured());
        pos = m.capturedEnd();
        if (out.size() > 1048576) break;
    }
    return out + text.mid(pos);
}
void AutomationRun::result(bool ok, const QString& value, int code)
{
    if (canceled_) return;
    actionFailed |= !ok;
    vars_["成功"] = ok ? "1" : "0";
    vars_["结果"] = value.left(65536);
    vars_["code"] = QString::number(code);
    if (!save_.isEmpty()) vars_[save_] = vars_.value("结果");
    if (!ok) owner_->report(name_ + tr("：动作失败，状态码 %1").arg(code));
    later();
}
void AutomationRun::plugin(const QJsonObject& node, std::function<void(QJsonValue)> done, bool condition)
{
    if (beforeSleep_) return;
    if (!owner_->plugins_) {
        owner_->finish(this);
        return;
    }
    auto args = node.value("args").toObject();
    for (auto i = args.begin(); i != args.end(); ++i)
        if (i.value().isString()) i.value() = expand(i.value().toString());
    owner_->plugins_->invoke(
        node.value("plugin").toString(), node.value("id").toString(), args, this,
        [this, done](const QJsonObject& error, const QJsonValue& value) {
            if (canceled_) return;
            if (!error.isEmpty()) {
                owner_->report(name_ + "：" + error.value("message").toString());
                owner_->finish(this);
                return;
            }
            done(value);
        },
        "automation", condition ? "condition" : "action", owner_->exiting_);
}
void AutomationRun::group(QJsonArray tests, int i, bool all, Decision done)
{
    if (i == tests.size()) {
        done(all);
        return;
    }
    test(tests.at(i).toObject(), [this, tests, i, all, done](bool pass) {
        if (pass != all)
            done(pass);
        else if (beforeSleep_)
            continuation_ = [this, tests, i, all, done] { group(tests, i + 1, all, done); };
        else
            QTimer::singleShot(0, this, [this, tests, i, all, done] {
                if (!canceled_) group(tests, i + 1, all, done);
            });
    });
}
void AutomationRun::test(QJsonObject n, Decision done)
{
    const auto t = n.value("type").toString();
    if (t == "all" || t == "any" || t == "not") {
        group(n.value("tests").toArray(), 0, t != "any", [done, t](bool v) { done(t == "not" ? !v : v); });
        return;
    }
    if (t == "plugin") {
        plugin(
            n,
            [this, done](QJsonValue v) {
                if (v.isBool())
                    done(v.toBool());
                else {
                    owner_->report(tr("插件条件应返回布尔值"));
                    owner_->finish(this);
                }
            },
            true);
        return;
    }
    const auto lhs = vars_.value(t == "var" ? n.value("b").toString() : t);
    const auto rhs = expand(n.value("a").toString());
    const auto op = n.value("op").toString();
    bool a, b;
    const double x = lhs.toDouble(&a), y = rhs.toDouble(&b);
    const int diff = a && b ? (x > y) - (x < y) : lhs.compare(rhs);
    done(op == "!="         ? diff != 0
         : op == ">"        ? diff > 0
         : op == "<"        ? diff < 0
         : op == ">="       ? diff >= 0
         : op == "<="       ? diff <= 0
         : op == "contains" ? lhs.contains(rhs)
                            : diff == 0);
}
void AutomationRun::process(const QString& program, const QStringList& args, const QString& input)
{
    // The process outlives cancellation. Only its original run may consume the result.
    auto* p = new QProcess;
    p->setProcessChannelMode(QProcess::MergedChannels);
#ifdef Q_OS_WIN
    p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= 0x08000000; });
#endif
    connect(p, &QProcess::readyRead, p, [p] {
        auto output = p->property("output").toByteArray();
        output += p->readAll().left(65536 - output.size());
        p->setProperty("output", output);
    });
    connect(p, &QProcess::errorOccurred, p, [p](auto e) {
        if (e == QProcess::FailedToStart) p->deleteLater();
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](auto e) {
        if (e == QProcess::FailedToStart) result(false, p->errorString(), -1);
    });
    connect(p, &QProcess::finished, this, [this, p](int code, QProcess::ExitStatus status) {
        result(status == QProcess::NormalExit && code == 0,
               QString::fromLocal8Bit(p->property("output").toByteArray()).trimmed(), code);
    });
    connect(p, &QProcess::finished, p, &QObject::deleteLater);
    p->start(program, args);
    if (!input.isEmpty()) p->write(input.toUtf8());
    p->closeWriteChannel();
}
void AutomationRun::request(const QString& url, const QString& headers, const QByteArray& body, bool post)
{
    QNetworkRequest req{QUrl(url)};
    const auto json = QJsonDocument::fromJson(headers.toUtf8());
    if ((!headers.isEmpty() && !json.isObject()) || (req.url().scheme() != "https" && req.url().scheme() != "http")) {
        result(false, tr("网址或请求头无效"), -1);
        return;
    }
    const auto fields = json.object();
    for (auto i = fields.begin(); i != fields.end(); ++i)
        req.setRawHeader(i.key().toUtf8(), i.value().toString().toUtf8());
    if (post && !req.hasRawHeader("Content-Type"))
        req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("text/plain; charset=utf-8"));
    req.setTransferTimeout(30000);
    auto* reply = post ? owner_->network_.post(req, body) : owner_->network_.get(req);
    reply->setParent(this);
    connect(reply, &QNetworkReply::readyRead, this, [reply] {
        if (reply->bytesAvailable() > 1048576) reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        result(reply->error() == QNetworkReply::NoError, QString::fromUtf8(reply->readAll()),
               reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt());
        reply->deleteLater();
    });
}
void AutomationRun::step()
{
    if (canceled_) return;
    while (!stack_.isEmpty() && stack_.last().index == stack_.last().nodes.size()) {
        auto& top = stack_.last();
        if (--top.times > 0)
            top.index = 0;
        else
            stack_.removeLast();
    }
    if (stack_.isEmpty() || --budget_ < 0) {
        successful = budget_ >= 0;
        if (budget_ < 0) owner_->report(name_ + tr("：已达到流程执行上限"));
        else if (vars_.value("成功") != "0") emit owner_->status(name_ + tr("：执行完毕"));
        owner_->finish(this);
        return;
    }
    auto& top = stack_.last();
    const auto node = top.nodes.at(top.index++).toObject();
    const auto t = node.value("type").toString();
    vars_["日期"] = QDate::currentDate().toString(Qt::ISODate);
    vars_["时间"] = QTime::currentTime().toString(Qt::ISODate);
    const auto a = expand(node.value("a").toString());
    const auto b = expand(node.value("b").toString());
    const auto c = expand(node.value("c").toString());
    save_ = node.value("save").toString();
    if (beforeSleep_ && (t == "wait" || t == "get" || t == "post" || t == "cmd" ||
                         t == "powershell" || t == "speech" || t == "audio" || t == "plugin")) return;
    if (t == "stop") {
        successful = true;
        owner_->finish(this);
        return;
    }
    if (t == "wait") {
        later(a.toInt() * 1000);
        return;
    }
    if (t == "if") {
        group(node.value("tests").toArray(), 0, true, [this, node](bool ok) {
            stack_.append(Block{node.value(ok ? "steps" : "else").toArray()});
            later();
        });
        return;
    }
    if (t == "loop") {
        stack_.append(Block{node.value("steps").toArray(), 0, a.toInt()});
        later();
        return;
    }
    if (t == "set") {
        vars_[a] = b.left(65536);
        later();
        return;
    }
    if (t == "plugin") {
        plugin(node, [this](QJsonValue v) {
            result(true,
                   v.isObject() || v.isArray()
                       ? QString::fromUtf8(QJsonDocument::fromVariant(v.toVariant()).toJson(QJsonDocument::Compact))
                       : v.toVariant().toString());
        });
        return;
    }
    if (t == "notify") {
        const auto& cfg = ConfigManager::instance().config();
        if (cfg.reminderConfig.enable && cfg.courseBarConfig.enable)
            emit owner_->reminder(id, b.isEmpty() ? a : b + " · " + a, c.isEmpty() ? 5 : c.toInt());
        later();
        return;
    }
    if (t == "get" || t == "post") {
        request(a, b, c.toUtf8(), t == "post");
        return;
    }
    if (t == "launch") {
        result(QProcess::startDetached(a, QProcess::splitCommand(b), c));
        return;
    }
    if (t == "open") {
        result(QDesktopServices::openUrl(QFileInfo(a).isAbsolute() ? QUrl::fromLocalFile(a) : QUrl(a)));
        return;
    }
    if (t == "barOn" || t == "barOff" || t == "timerOn" || t == "timerOff" || t == "switch") {
        emit owner_->applicationAction(t, a);
        later();
        return;
    }
#ifdef Q_OS_WIN
    if (t == "cmd") {
        process(qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe")), {"/D", "/C", a});
        return;
    }
    if (t == "powershell" || t == "speech" || t == "audio") {
        const auto script =
            t == "powershell"
                ? a
                : QStringLiteral("$ErrorActionPreference='Stop'; [Console]::InputEncoding=[Text.Encoding]::UTF8; "
                                 "$v=[Console]::In.ReadToEnd(); ") +
                      (t == "speech" ? QStringLiteral("Add-Type -AssemblyName System.Speech; (New-Object "
                                                      "System.Speech.Synthesis.SpeechSynthesizer).Speak($v)")
                                     : QStringLiteral(
                                           "$p=New-Object -ComObject WMPlayer.OCX; $p.URL=$v; $p.controls.play(); "
                                           "Start-Sleep -Milliseconds 750; while($p.playState -in 3,6,9){Start-Sleep "
                                           "-Milliseconds 200}; if($p.error.errorCount){exit 1}"));
        process("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", script},
                t == "powershell" ? QString() : a);
        return;
    }
#endif
    result(Automation::systemAction(t, a));
}
