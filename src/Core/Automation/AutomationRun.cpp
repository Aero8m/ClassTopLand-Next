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
#include <QProcessEnvironment>
#include <QRegularExpression>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr int kProcessTimeoutMs = 120000;

bool isPsSingleQuote(QChar ch)
{
    const ushort u = ch.unicode();
    return u == '\'' || u == 0x2018 || u == 0x2019 || u == 0x201A || u == 0x201B;
}

bool isPsDoubleQuote(QChar ch)
{
    const ushort u = ch.unicode();
    return u == '"' || u == 0x201C || u == 0x201D || u == 0x201E;
}

QString sanitizeEnvValue(QString value, bool singleLine)
{
    value.remove(QChar::Null);
    if (singleLine) {
        value.replace(QLatin1Char('\r'), QLatin1Char(' '));
        value.replace(QLatin1Char('\n'), QLatin1Char(' '));
    }
    return value;
}

bool substituteCmdVars(const QString& raw, const QHash<QString, QString>& vars,
                       QString& out, QList<QPair<QString, QString>>& envVars)
{
    static const QRegularExpression token(QStringLiteral(R"(\{([^{}\r\n]+)\})"));
    QHash<QString, QString> assigned;
    qsizetype pos = 0;
    bool usedVars = false;
    out.clear();
    auto it = token.globalMatch(raw);
    while (it.hasNext()) {
        const auto m = it.next();
        out += raw.mid(pos, m.capturedStart() - pos);
        const QString key = m.captured(1);
        if (vars.contains(key)) {
            QString envName = assigned.value(key);
            if (envName.isEmpty()) {
                envName = QStringLiteral("CTX_VAR_%1").arg(envVars.size());
                assigned.insert(key, envName);
                envVars.append({envName, sanitizeEnvValue(vars.value(key), true)});
            }
            out += QLatin1Char('!') + envName + QLatin1Char('!');
            usedVars = true;
        } else {
            out += m.captured();
        }
        pos = m.capturedEnd();
    }
    out += raw.mid(pos);
    return usedVars;
}

void substitutePowerShellVars(const QString& raw, const QHash<QString, QString>& vars,
                              QString& out, QList<QPair<QString, QString>>& envVars)
{
    static const QRegularExpression token(QStringLiteral(R"(\{([^{}\r\n]+)\})"));
    QHash<QString, QString> assigned;
    enum class Quote { None, Single, Double, HereSingle, HereDouble, LineComment, BlockComment };
    Quote quote = Quote::None;
    QChar activeQuote;
    bool atLineStart = true;
    out.clear();
    auto isNewline = [](QChar c) { return c == QLatin1Char('\n') || c == QLatin1Char('\r'); };
    auto isHereHeaderEnd = [&](qsizetype start, qsizetype& endPos) -> bool {
        qsizetype p = start;
        while (p < raw.size() && (raw.at(p) == QLatin1Char(' ') || raw.at(p) == QLatin1Char('\t'))) ++p;
        if (p >= raw.size() || !isNewline(raw.at(p))) return false;
        if (raw.at(p) == QLatin1Char('\r') && p + 1 < raw.size() && raw.at(p + 1) == QLatin1Char('\n')) ++p;
        endPos = p + 1;
        return true;
    };
    auto isCommentBoundary = [&](qsizetype idx) -> bool {
        if (idx == 0) return true;
        const QChar prev = raw.at(idx - 1);
        return prev.isSpace() || QStringLiteral(";({|&=,").contains(prev);
    };
    for (qsizetype i = 0; i < raw.size();) {
        const QChar ch = raw.at(i);
        if (quote == Quote::LineComment) {
            out += ch;
            ++i;
            if (isNewline(ch)) { quote = Quote::None; atLineStart = true; }
            continue;
        }
        if (quote == Quote::BlockComment) {
            if (ch == QLatin1Char('#') && i + 1 < raw.size() && raw.at(i + 1) == QLatin1Char('>')) {
                out += raw.mid(i, 2);
                i += 2;
                quote = Quote::None;
                atLineStart = false;
                continue;
            }
            out += ch;
            atLineStart = isNewline(ch);
            ++i;
            continue;
        }
        if (quote == Quote::HereSingle) {
            if (atLineStart && isPsSingleQuote(ch) && i + 1 < raw.size() && raw.at(i + 1) == QLatin1Char('@')) {
                out += raw.mid(i, 2);
                i += 2;
                quote = Quote::None;
                atLineStart = false;
                continue;
            }
            out += ch;
            atLineStart = isNewline(ch);
            ++i;
            continue;
        }
        if (quote == Quote::None) {
            if (ch == QLatin1Char('<') && i + 1 < raw.size() && raw.at(i + 1) == QLatin1Char('#')) {
                quote = Quote::BlockComment;
                out += raw.mid(i, 2);
                i += 2;
                atLineStart = false;
                continue;
            }
            if (ch == QLatin1Char('#') && isCommentBoundary(i)) {
                quote = Quote::LineComment;
                out += ch;
                ++i;
                atLineStart = false;
                continue;
            }
            if (ch == QLatin1Char('@') && i + 1 < raw.size()) {
                qsizetype headerEnd = 0;
                if (isPsSingleQuote(raw.at(i + 1)) && isHereHeaderEnd(i + 2, headerEnd)) {
                    quote = Quote::HereSingle;
                    out += raw.mid(i, headerEnd - i);
                    i = headerEnd;
                    atLineStart = true;
                    continue;
                }
                if (isPsDoubleQuote(raw.at(i + 1)) && isHereHeaderEnd(i + 2, headerEnd)) {
                    quote = Quote::HereDouble;
                    out += raw.mid(i, headerEnd - i);
                    i = headerEnd;
                    atLineStart = true;
                    continue;
                }
            }
            if (isPsSingleQuote(ch)) { quote = Quote::Single; activeQuote = ch; out += ch; ++i; atLineStart = false; continue; }
            if (isPsDoubleQuote(ch)) { quote = Quote::Double; activeQuote = ch; out += ch; ++i; atLineStart = false; continue; }
            if (ch == QLatin1Char('`') && i + 1 < raw.size()) {
                out += raw.mid(i, 2);
                atLineStart = isNewline(raw.at(i + 1));
                i += 2;
                continue;
            }
        } else if (quote == Quote::Single) {
            if (isPsSingleQuote(ch)) {
                if (i + 1 < raw.size() && isPsSingleQuote(raw.at(i + 1))) { out += raw.mid(i, 2); i += 2; atLineStart = false; continue; }
                quote = Quote::None;
                out += ch;
                ++i;
                atLineStart = false;
                continue;
            }
        } else if (quote == Quote::HereDouble) {
            if (atLineStart && isPsDoubleQuote(ch) && i + 1 < raw.size() && raw.at(i + 1) == QLatin1Char('@')) {
                out += raw.mid(i, 2);
                i += 2;
                quote = Quote::None;
                atLineStart = false;
                continue;
            }
            if (ch == QLatin1Char('`') && i + 1 < raw.size()) {
                out += raw.mid(i, 2);
                atLineStart = isNewline(raw.at(i + 1));
                i += 2;
                continue;
            }
        } else {
            if (ch == QLatin1Char('`') && i + 1 < raw.size()) {
                out += raw.mid(i, 2);
                atLineStart = isNewline(raw.at(i + 1));
                i += 2;
                continue;
            }
            if (isPsDoubleQuote(ch)) { quote = Quote::None; out += ch; ++i; atLineStart = false; continue; }
        }
        if (ch == QLatin1Char('{')) {
            const auto m = token.match(raw, i, QRegularExpression::NormalMatch, QRegularExpression::AnchorAtOffsetMatchOption);
            if (m.hasMatch() && vars.contains(m.captured(1))) {
                const QString key = m.captured(1);
                if (quote == Quote::Single) {
                    QString value = sanitizeEnvValue(vars.value(key), false);
                    QString escaped;
                    escaped.reserve(value.size());
                    for (const QChar c : value) {
                        if (isPsSingleQuote(c)) escaped += QString(2, activeQuote);
                        else escaped += c;
                    }
                    out += escaped;
                } else {
                    QString envName = assigned.value(key);
                    if (envName.isEmpty()) {
                        envName = QStringLiteral("CTX_VAR_%1").arg(envVars.size());
                        assigned.insert(key, envName);
                        envVars.append({envName, sanitizeEnvValue(vars.value(key), false)});
                    }
                    out += (quote == Quote::Double || quote == Quote::HereDouble)
                               ? QStringLiteral("$($env:%1)").arg(envName)
                               : QStringLiteral("$env:%1").arg(envName);
                }
                i = m.capturedEnd();
                atLineStart = false;
                continue;
            }
        }
        out += ch;
        atLineStart = isNewline(ch);
        ++i;
    }
}

bool safeOpenTarget(const QString& raw, const QString& expanded, const QHash<QString, QString>& vars, QUrl& urlOut)
{
    static const QRegularExpression token(QStringLiteral(R"(\{([^{}\r\n]+)\})"));
    bool usedVar = false;
    auto it = token.globalMatch(raw);
    while (it.hasNext()) {
        if (vars.contains(it.next().captured(1))) { usedVar = true; break; }
    }
    const QFileInfo info(expanded);
    if (info.isAbsolute()) {
        if (usedVar) {
            if (expanded.contains(QChar::Null) || expanded.contains(QLatin1Char('\r')) ||
                expanded.contains(QLatin1Char('\n')))
                return false;
            const QString normalized = QDir::fromNativeSeparators(expanded);
            if (normalized.startsWith(QLatin1String("//")))
                return false;
#ifdef Q_OS_WIN
            // Reject NTFS alternate data streams (colon allowed only after drive letter).
            if (normalized.indexOf(QLatin1Char(':'), 2) >= 0)
                return false;
#endif
            const QStringList segments = normalized.split(QLatin1Char('/'));
            if (segments.contains(QStringLiteral("..")))
                return false;
            for (const QString& seg : segments) {
                if (seg.endsWith(QLatin1Char('.')) || seg.endsWith(QLatin1Char(' ')) ||
                    seg.endsWith(QLatin1Char('\t')))
                    return false;
            }
            if (info.isSymLink() || info.isJunction())
                return false;
            QFileInfo ancestor(info.absolutePath());
            for (int depth = 0; depth < 64; ++depth) {
                if (ancestor.isSymLink() || ancestor.isJunction())
                    return false;
                const QString parentPath = ancestor.absolutePath();
                if (parentPath == ancestor.absoluteFilePath() || parentPath.isEmpty())
                    break;
                ancestor = QFileInfo(parentPath);
            }
            static const QStringList blockedSuffixes = {
                QStringLiteral("exe"), QStringLiteral("bat"), QStringLiteral("cmd"), QStringLiteral("ps1"),
                QStringLiteral("psm1"), QStringLiteral("psd1"), QStringLiteral("ps1xml"),
                QStringLiteral("vbs"), QStringLiteral("vbe"), QStringLiteral("vb"),
                QStringLiteral("js"), QStringLiteral("jse"), QStringLiteral("ws"), QStringLiteral("wsc"),
                QStringLiteral("wsf"), QStringLiteral("wsh"), QStringLiteral("hta"),
                QStringLiteral("msi"), QStringLiteral("msp"), QStringLiteral("mst"),
                QStringLiteral("msix"), QStringLiteral("appx"), QStringLiteral("msixbundle"),
                QStringLiteral("appxbundle"), QStringLiteral("scr"), QStringLiteral("com"),
                QStringLiteral("pif"), QStringLiteral("lnk"), QStringLiteral("url"), QStringLiteral("scf"),
                QStringLiteral("reg"), QStringLiteral("cpl"), QStringLiteral("chm"), QStringLiteral("msc"),
                QStringLiteral("jar"), QStringLiteral("py"), QStringLiteral("pyw"), QStringLiteral("pyz"),
                QStringLiteral("pl"), QStringLiteral("rb"), QStringLiteral("msh"), QStringLiteral("msh1"),
                QStringLiteral("msh2"), QStringLiteral("mshxml"), QStringLiteral("gadget"),
                QStringLiteral("inf"), QStringLiteral("hlp"), QStringLiteral("xll"), QStringLiteral("xbap"),
                QStringLiteral("docm"), QStringLiteral("dotm"), QStringLiteral("xlsm"), QStringLiteral("xltm"),
                QStringLiteral("xlam"), QStringLiteral("pptm"), QStringLiteral("potm"), QStringLiteral("ppsm"),
                QStringLiteral("ade"), QStringLiteral("adp"), QStringLiteral("mdb"), QStringLiteral("mde"),
                QStringLiteral("shb"), QStringLiteral("shs")
            };
            const QString suffix = info.suffix().toLower();
            if (blockedSuffixes.contains(suffix))
                return false;
            const QString canonical = info.canonicalFilePath();
            if (!canonical.isEmpty() && blockedSuffixes.contains(QFileInfo(canonical).suffix().toLower()))
                return false;
        }
        urlOut = QUrl::fromLocalFile(expanded);
        return urlOut.isValid();
    }
    const QUrl url(expanded);
    const QString scheme = url.scheme().toLower();
    if (!url.isValid() || (scheme != QLatin1String("http") && scheme != QLatin1String("https")))
        return false;
    urlOut = url;
    return true;
}

#ifdef Q_OS_WIN
struct ProcessJobGuard final : QObject
{
    HANDLE job = nullptr;
    explicit ProcessJobGuard(QObject* parent = nullptr) : QObject(parent)
    {
        setObjectName(QStringLiteral("ctxProcessJobGuard"));
    }
    ~ProcessJobGuard() override
    {
        if (job) {
            TerminateJobObject(job, 1);
            CloseHandle(job);
            job = nullptr;
        }
    }
    void attach(qint64 pid)
    {
        if (pid <= 0 || job) return;
        HANDLE created = CreateJobObjectW(nullptr, nullptr);
        if (!created) return;
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!SetInformationJobObject(created, JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
            CloseHandle(created);
            return;
        }
        HANDLE process = OpenProcess(PROCESS_SET_QUOTA | PROCESS_TERMINATE, FALSE, static_cast<DWORD>(pid));
        if (!process) {
            CloseHandle(created);
            return;
        }
        const bool ok = AssignProcessToJobObject(created, process) != FALSE;
        CloseHandle(process);
        if (!ok) {
            CloseHandle(created);
            return;
        }
        job = created;
    }
};
#endif
} // namespace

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
    for (const auto& proc : std::as_const(processes_)) {
        if (!proc) continue;
        disconnect(proc, nullptr, this, nullptr);
#ifdef Q_OS_WIN
        delete proc->findChild<QObject*>(QStringLiteral("ctxProcessJobGuard"), Qt::FindDirectChildrenOnly);
#endif
        if (proc->state() != QProcess::NotRunning) proc->kill();
        else proc->deleteLater();
    }
    processes_.clear();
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
void AutomationRun::process(const QString& program, const QStringList& args, const QString& input,
                            const QList<QPair<QString, QString>>& envVars)
{
    auto* p = new QProcess;
    p->setProcessChannelMode(QProcess::MergedChannels);
    if (!envVars.isEmpty()) {
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        for (const auto& pair : envVars)
            env.insert(pair.first, pair.second);
        p->setProcessEnvironment(env);
    }
#ifdef Q_OS_WIN
    p->setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments* a) { a->flags |= 0x08000000; });
    auto* jobGuard = new ProcessJobGuard(p);
#endif
    processes_.append(QPointer<QProcess>(p));
    auto* timeout = new QTimer(p);
    timeout->setSingleShot(true);
    timeout->setInterval(kProcessTimeoutMs);
    connect(timeout, &QTimer::timeout, this, [this, p] {
        processes_.removeAll(QPointer<QProcess>(p));
        disconnect(p, nullptr, this, nullptr);
#ifdef Q_OS_WIN
        delete p->findChild<QObject*>(QStringLiteral("ctxProcessJobGuard"), Qt::FindDirectChildrenOnly);
#endif
        if (p->state() != QProcess::NotRunning) p->kill();
        else p->deleteLater();
        result(false, tr("执行超时"), -1);
    });
    connect(p, &QProcess::readyRead, p, [p] {
        auto output = p->property("output").toByteArray();
        output += p->readAll().left(65536 - output.size());
        p->setProperty("output", output);
    });
    connect(p, &QProcess::started, p, [p, timeout
#ifdef Q_OS_WIN
                                         , jobGuard
#endif
    ] {
#ifdef Q_OS_WIN
        jobGuard->attach(p->processId());
#endif
        timeout->start();
    });
    connect(p, &QProcess::errorOccurred, p, [p, timeout](auto e) {
        if (e == QProcess::FailedToStart) {
            timeout->stop();
            p->deleteLater();
        }
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](auto e) {
        if (e == QProcess::FailedToStart) {
            processes_.removeAll(QPointer<QProcess>(p));
            result(false, p->errorString(), -1);
        }
    });
    connect(p, &QProcess::finished, this, [this, p, timeout](int code, QProcess::ExitStatus status) {
        timeout->stop();
        processes_.removeAll(QPointer<QProcess>(p));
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
    const auto rawA = node.value("a").toString();
    const auto a = expand(rawA);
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
        bool ok = false;
        const int times = a.toInt(&ok);
        const auto steps = node.value("steps").toArray();
        if (ok && times > 0 && !steps.isEmpty())
            stack_.append(Block{steps, 0, times});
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
        QUrl url;
        if (!safeOpenTarget(rawA, a, vars_, url)) {
            result(false, tr("目标地址或文件路径不受支持"), -1);
            return;
        }
        result(QDesktopServices::openUrl(url));
        return;
    }
    if (t == "barOn" || t == "barOff" || t == "timerOn" || t == "timerOff" || t == "switch") {
        emit owner_->applicationAction(t, a);
        later();
        return;
    }
#ifdef Q_OS_WIN
    if (t == "cmd") {
        QString command;
        QList<QPair<QString, QString>> envVars;
        const bool delayed = substituteCmdVars(rawA, vars_, command, envVars);
        const QStringList args = delayed ? QStringList{"/D", "/V:ON", "/C", command}
                                         : QStringList{"/D", "/C", command};
        process(qEnvironmentVariable("ComSpec", QStringLiteral("cmd.exe")), args, {}, envVars);
        return;
    }
    if (t == "powershell" || t == "speech" || t == "audio") {
        QString script;
        QList<QPair<QString, QString>> envVars;
        if (t == "powershell") {
            substitutePowerShellVars(rawA, vars_, script, envVars);
        } else {
            script = QStringLiteral("$ErrorActionPreference='Stop'; [Console]::InputEncoding=[Text.Encoding]::UTF8; "
                                    "$v=[Console]::In.ReadToEnd(); ") +
                     (t == "speech" ? QStringLiteral("Add-Type -AssemblyName System.Speech; (New-Object "
                                                     "System.Speech.Synthesis.SpeechSynthesizer).Speak($v)")
                                    : QStringLiteral(
                                          "$p=New-Object -ComObject WMPlayer.OCX; $p.URL=$v; $p.controls.play(); "
                                          "Start-Sleep -Milliseconds 750; while($p.playState -in 3,6,9){Start-Sleep "
                                          "-Milliseconds 200}; if($p.error.errorCount){exit 1}"));
        }
        process("powershell.exe", {"-NoProfile", "-NonInteractive", "-Command", script},
                t == "powershell" ? QString() : a, envVars);
        return;
    }
#endif
    result(Automation::systemAction(t, a));
}
