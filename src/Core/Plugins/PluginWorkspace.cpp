#include "PluginWorkspace.h"
#include "PluginPackageArchive.h"

#include "../ConfigManager/ConfigManager.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDirIterator>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QTemporaryFile>
#include <QUuid>
#include <algorithm>

namespace
{
bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}
bool writeJson(const QString &path, const QJsonObject &value, QString *error)
{
    QSaveFile file(path);
    const auto bytes = QJsonDocument(value).toJson();
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        return fail(error, file.errorString());
    return true;
}
QJsonObject readJson(const QString &path, QString *error)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) {
        fail(error, QStringLiteral("无法读取版本记录：%1").arg(path));
        return {};
    }
    QJsonParseError parse;
    const auto document = QJsonDocument::fromJson(file.readAll(), &parse);
    if (parse.error != QJsonParseError::NoError || !document.isObject()) {
        fail(error, QStringLiteral("版本记录损坏，已保留原文件"));
        return {};
    }
    return document.object();
}
// Inventory includes directories so empty directories and forbidden links cannot disappear silently.
QStringList inventory(const QString &root, QString *error)
{
    const QFileInfo base(root);
    if (!base.isDir() || base.isSymLink() || base.isJunction()) {
        fail(error, QStringLiteral("插件目录不可用或包含链接"));
        return {};
    }
    QDirIterator it(root, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                    QDirIterator::Subdirectories);
    QStringList entries;
    qint64 bytes = 0;
    while (it.hasNext()) {
        const auto path = it.next();
        const auto info = it.fileInfo();
        if (info.isSymLink() || info.isJunction() || !Plugins::within(root, path) ||
            (!info.isFile() && !info.isDir()) || entries.size() >= 512 ||
            (info.isFile() && (bytes += info.size()) > 16 * 1024 * 1024)) {
            fail(error, QStringLiteral("插件包含链接、越界路径或超过 512 项／16 MiB"));
            return {};
        }
        entries.append(QDir(root).relativeFilePath(path) + (info.isDir() ? QStringLiteral("/") : QString()));
    }
    entries.sort();
    return entries;
}
bool copyTree(const QString &from, const QString &to, QString *error)
{
    QString failure;
    const auto entries = inventory(from, &failure);
    if (!failure.isEmpty()) return fail(error, failure);
    if (!QDir().mkpath(to)) return fail(error, QStringLiteral("无法创建插件备份目录"));
    for (const auto &relative : entries) {
        const auto target = QDir(to).filePath(relative);
        if (relative.endsWith(QLatin1Char('/'))) {
            if (!QDir().mkpath(target)) return fail(error, QStringLiteral("无法创建目录：%1").arg(relative));
        } else if (!QDir().mkpath(QFileInfo(target).absolutePath()) ||
                   !QFile::copy(QDir(from).filePath(relative), target)) {
            return fail(error, QStringLiteral("无法备份文件：%1").arg(relative));
        }
    }
    return true;
}
QByteArray bytes(const QString &path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}
bool validVersion(const QString &version)
{
    const QUuid value(version);
    return !value.isNull() && value.toString(QUuid::WithoutBraces) == version;
}

bool pathInDirectory(const QString &path, const QString &directory)
{
    const auto cleanPath = QDir::cleanPath(path), cleanDirectory = QDir::cleanPath(directory);
#ifdef Q_OS_WIN
    constexpr auto sensitive = Qt::CaseInsensitive;
#else
    constexpr auto sensitive = Qt::CaseSensitive;
#endif
    return cleanPath.compare(cleanDirectory, sensitive) == 0 ||
        cleanPath.startsWith(cleanDirectory + QLatin1Char('/'), sensitive);
}
}

PluginWorkspace::PluginWorkspace(const QString &directory, PluginManager *manager)
    : QObject(manager), directory_(directory), manager_(manager) {}

QString PluginWorkspace::sourcePath(const QString &plugin) const
{
    if (!Plugins::validId(plugin)) return {};
    if (const auto record = manager_->record(plugin); record && !record->source.isEmpty())
        return record->source;
    const auto preference = ConfigManager::instance().config().pluginConfig.plugins.value(plugin);
    const auto name = preference.sourceName.isEmpty() ? plugin : preference.sourceName;
    if (QFileInfo(name).fileName() != name || name == QStringLiteral(".") || name == QStringLiteral("..")) return {};
    return QDir(manager_->pluginsDirectory()).filePath(name);
}

QString PluginWorkspace::source(const QString &plugin, QString *error)
{
    if (!Plugins::validId(plugin)) { fail(error, QStringLiteral("无效的插件 ID")); return {}; }
    const auto pluginsRoot = manager_->pluginsDirectory();
    if (!QDir().mkpath(pluginsRoot) || QFileInfo(pluginsRoot).isSymLink() || QFileInfo(pluginsRoot).isJunction() ||
        !Plugins::within(directory_, pluginsRoot)) { fail(error, QStringLiteral("插件目录越界或是链接")); return {}; }
    const auto path = sourcePath(plugin);
    if (QFileInfo(path).isDir()) {
        if (!Plugins::within(manager_->pluginsDirectory(), path) || QFileInfo(path).isSymLink() || QFileInfo(path).isJunction()) {
            fail(error, QStringLiteral("插件源目录越界或是链接")); return {};
        }
        return QFileInfo(path).canonicalFilePath();
    }
    fail(error, QStringLiteral("插件源目录不存在"));
    return {};
}

bool PluginWorkspace::create(const QString &plugin, QString *error)
{
    if (!manager_->canPublish() || !Plugins::validId(plugin) || manager_->record(plugin))
        return fail(error, QStringLiteral("无法创建插件：权限不足、ID 无效或已安装"));
    const auto path = sourcePath(plugin);
    if (QFileInfo::exists(path)) return fail(error, QStringLiteral("插件目录已存在，请使用 open_plugin"));
    const auto pluginsRoot = manager_->pluginsDirectory();
    if (!QDir().mkpath(pluginsRoot) || QFileInfo(pluginsRoot).isSymLink() || QFileInfo(pluginsRoot).isJunction() ||
        !Plugins::within(directory_, pluginsRoot)) return fail(error, QStringLiteral("插件目录越界或是链接"));
    QTemporaryDir candidate(QDir(pluginsRoot).filePath(QStringLiteral(".create-XXXXXX")));
    if (!candidate.isValid()) return fail(error, candidate.errorString());
    if (!writeJson(QDir(candidate.path()).filePath(QStringLiteral("manifest.json")),
        {{QStringLiteral("manifestVersion"), 3}, {QStringLiteral("apiVersion"), 3}, {QStringLiteral("id"), plugin},
         {QStringLiteral("name"), plugin}, {QStringLiteral("version"), QStringLiteral("0.1.0")},
         {QStringLiteral("entry"), QStringLiteral("main.mjs")}, {QStringLiteral("permissions"), QJsonObject()},
         {QStringLiteral("contributions"), QJsonObject()}}, error)) return false;
    QSaveFile script(QDir(candidate.path()).filePath(QStringLiteral("main.mjs")));
    const QByteArray content("export function activate(ctx) {}\n");
    if (!script.open(QIODevice::WriteOnly) || script.write(content) != content.size() || !script.commit())
        return fail(error, script.errorString());
    if (!QDir().rename(candidate.path(), path)) return fail(error, QStringLiteral("无法创建插件目录"));
    candidate.setAutoRemove(false);
    return true;
}

QJsonArray PluginWorkspace::list() const
{
    QJsonArray result;
    for (const auto &record : manager_->records()) {
        if (record->key != record->manifest.id) continue;
        result.append(QJsonObject{{QStringLiteral("id"), record->key}, {QStringLiteral("name"), record->manifest.name},
            {QStringLiteral("state"), record->state}, {QStringLiteral("source"), sourcePath(record->key)},
            {QStringLiteral("runningRevision"), QString::fromLatin1(record->manifest.fingerprint)},
            {QStringLiteral("pending"), record->updatePending}, {QStringLiteral("error"), record->failure}});
    }
    return result;
}

QString PluginWorkspace::historyDirectory(const QString &plugin) const
{
    return Plugins::validId(plugin) ? QDir(directory_).filePath(QStringLiteral("plugin-history/") + plugin) : QString();
}
QString PluginWorkspace::versionDirectory(const QString &plugin, const QString &version) const
{
    const auto root = historyDirectory(plugin);
    if (root.isEmpty() || !validVersion(version)) return {};
    const auto path = QDir(root).filePath(version);
    return Plugins::within(directory_, root) && Plugins::within(root, path) ? path : QString();
}
QByteArray PluginWorkspace::fingerprint(const QString &root, QString *error)
{
    QString failure;
    const auto entries = inventory(root, &failure);
    if (!failure.isEmpty()) { fail(error, failure); return {}; }
    QCryptographicHash hash(QCryptographicHash::Sha256);
    for (const auto &entry : entries) {
        hash.addData(entry.toUtf8()); hash.addData(QByteArrayView("\0", 1));
        if (!entry.endsWith(QLatin1Char('/'))) {
            QFile file(QDir(root).filePath(entry));
            QCryptographicHash content(QCryptographicHash::Sha256);
            if (!file.open(QIODevice::ReadOnly) || !content.addData(&file)) { fail(error, file.errorString()); return {}; }
            hash.addData(content.result());
        }
    }
    return hash.result().toHex();
}

QString PluginWorkspace::checkpoint(const QString &plugin, const QString &session, const QString &summary, QString *error)
{
    const auto path = source(plugin, error);
    if (path.isEmpty()) return {};
    const auto before = fingerprint(path, error);
    if (before.isEmpty()) return {};
    const auto root = historyDirectory(plugin);
    const auto container = QFileInfo(root).absolutePath();
    if (!QDir().mkpath(container) || QFileInfo(container).isSymLink() || QFileInfo(container).isJunction() || !Plugins::within(directory_, container)) {
        fail(error, QStringLiteral("版本目录越界或是链接")); return {};
    }
    if (!QDir().mkpath(root) || !Plugins::within(directory_, root)) { fail(error, QStringLiteral("无法创建版本目录")); return {}; }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    QTemporaryDir staging(QDir(root).filePath(QStringLiteral(".checkpoint-XXXXXX")));
    if (!staging.isValid()) { fail(error, staging.errorString()); return {}; }
    const auto target = staging.path();
    if (!copyTree(path, QDir(target).filePath(QStringLiteral("package")), error)) return {};
    if (before != fingerprint(path, error) || before != fingerprint(QDir(target).filePath(QStringLiteral("package")), error)) {
        fail(error, QStringLiteral("备份时源文件发生变化，请重试")); return {};
    }
    const auto active = ConfigManager::instance().config().pluginConfig.plugins.value(plugin).activeRevision;
    if (!writeJson(QDir(target).filePath(QStringLiteral("record.json")),
        {{QStringLiteral("version"), 1}, {QStringLiteral("id"), id}, {QStringLiteral("plugin"), plugin},
         {QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
         {QStringLiteral("session"), session}, {QStringLiteral("summary"), summary.left(1000)},
         {QStringLiteral("fingerprint"), QString::fromLatin1(before)}, {QStringLiteral("activeRevision"), active},
         {QStringLiteral("status"), QStringLiteral("editing")}}, error)) return {};
    if (!QDir().rename(target, QDir(root).filePath(id))) { fail(error, QStringLiteral("无法提交版本快照")); return {}; }
    staging.setAutoRemove(false);
    emit changed();
    return id;
}
QJsonArray PluginWorkspace::versions(const QString &plugin, QString *error) const
{
    QJsonArray result;
    const auto root = historyDirectory(plugin);
    if (root.isEmpty()) { fail(error, QStringLiteral("无效的插件 ID")); return {}; }
    if (!QFileInfo::exists(root)) return result;
    if (!Plugins::within(directory_, root)) { fail(error, QStringLiteral("版本目录越界")); return {}; }
    QList<QJsonObject> records;
    for (const auto &entry : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
        if (versionDirectory(plugin, entry.fileName()).isEmpty() || entry.isJunction()) continue;
        auto value = readJson(QDir(entry.absoluteFilePath()).filePath(QStringLiteral("record.json")), error);
        if (value.isEmpty()) return {};
        if (value.value(QStringLiteral("version")).toInt() != 1 || value.value(QStringLiteral("id")).toString() != entry.fileName() ||
            value.value(QStringLiteral("plugin")).toString() != plugin) { fail(error, QStringLiteral("版本记录不匹配")); return {}; }
        records.append(value);
    }
    std::sort(records.begin(), records.end(), [](const auto &a, const auto &b) {
        return a.value(QStringLiteral("time")).toString() > b.value(QStringLiteral("time")).toString();
    });
    for (const auto &record : records) result.append(record);
    return result;
}
bool PluginWorkspace::changed(const QString &plugin, const QString &version, QString *error) const
{
    if (error) error->clear();
    const auto root = versionDirectory(plugin, version);
    if (root.isEmpty()) { fail(error, QStringLiteral("版本不存在")); return false; }
    const auto record = readJson(QDir(root).filePath(QStringLiteral("record.json")), error);
    if (record.isEmpty()) return false;
    const auto current = fingerprint(sourcePath(plugin), error);
    return !current.isEmpty() && current != record.value(QStringLiteral("fingerprint")).toString().toLatin1();
}
QString PluginWorkspace::difference(const QString &plugin, const QString &version, QString *error) const
{
    const auto root = versionDirectory(plugin, version);
    if (root.isEmpty()) { fail(error, QStringLiteral("版本不存在")); return {}; }
    const auto before = QDir(root).filePath(QStringLiteral("package")), after = sourcePath(plugin);
    QString failure;
    const auto oldFiles = inventory(before, &failure), newFiles = inventory(after, &failure);
    if (!failure.isEmpty()) { fail(error, failure); return {}; }
    auto all = oldFiles + newFiles; all.removeDuplicates(); all.sort();
    QString result;
    for (const auto &file : all) {
        if (file.endsWith(QLatin1Char('/'))) continue;
        const bool oldExists = oldFiles.contains(file), newExists = newFiles.contains(file);
        const auto oldBytes = bytes(QDir(before).filePath(file)), newBytes = bytes(QDir(after).filePath(file));
        if (oldExists == newExists && oldBytes == newBytes) continue;
        result += QStringLiteral("--- %1\n+++ %2\n").arg(oldExists ? file : QStringLiteral("/dev/null"), newExists ? file : QStringLiteral("/dev/null"));
        if (oldBytes.contains('\0') || newBytes.contains('\0')) result += QStringLiteral("（二进制文件变化）\n");
        else {
            const auto a = QString::fromUtf8(oldBytes).split(QLatin1Char('\n')), b = QString::fromUtf8(newBytes).split(QLatin1Char('\n'));
            int start = 0, end = 0;
            while (start < a.size() && start < b.size() && a[start] == b[start]) ++start;
            while (end < a.size() - start && end < b.size() - start && a[a.size()-1-end] == b[b.size()-1-end]) ++end;
            result += QStringLiteral("@@ -%1,%2 +%1,%3 @@\n").arg(start + 1).arg(a.size()-start-end).arg(b.size()-start-end);
            for (qsizetype i = start; i < a.size()-end && result.size() < 256*1024; ++i) result += QLatin1Char('-') + a[i] + QLatin1Char('\n');
            for (qsizetype i = start; i < b.size()-end && result.size() < 256*1024; ++i) result += QLatin1Char('+') + b[i] + QLatin1Char('\n');
        }
        if (result.size() >= 256*1024) { result.truncate(256*1024); result += QStringLiteral("\n…差异已截断\n"); break; }
    }
    return result;
}
bool PluginWorkspace::finish(const QString &plugin, const QString &version, const QString &status, QString *error)
{
    QString localError;
    if (!error) error = &localError;
    error->clear();
    const auto root = versionDirectory(plugin, version);
    if (root.isEmpty()) return fail(error, QStringLiteral("版本不存在"));
    const auto path = QDir(root).filePath(QStringLiteral("record.json"));
    auto record = readJson(path, error);
    if (record.isEmpty()) return false;
    const auto current = fingerprint(sourcePath(plugin), error);
    if (current.isEmpty()) return false;
    if (current == record.value(QStringLiteral("fingerprint")).toString().toLatin1()) {
        if (!QDir(root).removeRecursively()) return fail(error, QStringLiteral("无法删除未变化的备份"));
    } else {
        record.insert(QStringLiteral("status"), status);
        if (!writeJson(path, record, error)) return false;
    }
    if (status == QStringLiteral("applied") || status == QStringLiteral("rolled-back")) {
        const auto history = versions(plugin, error);
        if (error && !error->isEmpty()) return false;
        for (const auto &entry : history) {
            auto previous = entry.toObject();
            const auto id = previous.value(QStringLiteral("id")).toString();
            const auto state = previous.value(QStringLiteral("status")).toString();
            if (id == version || (state != QStringLiteral("pending") && state != QStringLiteral("editing")) ||
                previous.value(QStringLiteral("time")).toString() > record.value(QStringLiteral("time")).toString()) continue;
            previous.insert(QStringLiteral("status"), QStringLiteral("superseded"));
            if (!writeJson(QDir(versionDirectory(plugin, id)).filePath(QStringLiteral("record.json")), previous, error)) return false;
        }
    }
    if (!prune(plugin, error)) return false;
    emit changed(); return true;
}
bool PluginWorkspace::prune(const QString &plugin, QString *error)
{
    QString localError;
    if (!error) error = &localError;
    error->clear();
    const auto records = versions(plugin, error);
    if (error && !error->isEmpty()) return false;
    const auto active = ConfigManager::instance().config().pluginConfig.plugins.value(plugin).activeRevision;
    const auto running = manager_->record(plugin);
    for (qsizetype i = 20; i < records.size(); ++i) {
        const auto record = records[i].toObject();
        const auto status = record.value(QStringLiteral("status")).toString();
        if (status == QStringLiteral("editing") || status == QStringLiteral("pending") || status == QStringLiteral("restoring")) continue;
        const auto path = versionDirectory(plugin, record.value(QStringLiteral("id")).toString());
        if (running && !active.isEmpty() && record.value(QStringLiteral("activeRevision")).toString() == active &&
            Plugins::Manifest::read(QDir(path).filePath(QStringLiteral("package"))).fingerprint == running->manifest.fingerprint) continue;
        if (path.isEmpty() || !QDir(path).removeRecursively()) return fail(error, QStringLiteral("无法清理旧版本"));
    }
    return true;
}
PluginManager::Package PluginWorkspace::validate(const QString &plugin, QString *error)
{
    const auto path = source(plugin, error);
    if (path.isEmpty()) return {};
    auto package = manager_->stagePackage(path, error);
    if (package.directory && package.manifest.id != plugin) { fail(error, QStringLiteral("不能更改现有插件 ID")); return {}; }
    return package;
}

bool PluginWorkspace::exportArchive(const QString &plugin, const QString &target, bool replace, QString *version,
                                   QString *error)
{
    const QFileInfo destination(target);
    const QFileInfo parent(destination.absolutePath());
    if (!Plugins::PackageArchive::hasSuffix(target) || !Plugins::PackageArchive::validFileName(destination.fileName()) ||
        !parent.isDir() || parent.isSymLink() || parent.isJunction() ||
        destination.isSymLink() || destination.isJunction() || (destination.exists() && !destination.isFile()))
        return fail(error, QStringLiteral("请选择有效的 .ctxpkg 文件路径"));
    const auto canonicalTarget = QDir(parent.canonicalFilePath()).filePath(destination.fileName());
    for (const auto &folder : {QStringLiteral("plugins"), QStringLiteral("plugin-versions"),
                               QStringLiteral("plugin-history"), QStringLiteral("plugin-recovery"),
                               QStringLiteral("plugin-data")}) {
        const QFileInfo protectedRoot(QDir(directory_).filePath(folder));
        if (pathInDirectory(canonicalTarget, protectedRoot.absoluteFilePath()) ||
            (!protectedRoot.canonicalFilePath().isEmpty() && pathInDirectory(canonicalTarget, protectedRoot.canonicalFilePath())))
            return fail(error, QStringLiteral("请将插件包保存到插件数据目录之外"));
    }

    const auto sourceDirectory = source(plugin, error);
    if (sourceDirectory.isEmpty()) return false;
    const auto expected = fingerprint(sourceDirectory, error);
    if (expected.isEmpty()) return false;
    const auto package = validate(plugin, error);
    if (!package.directory) return false;
    if (fingerprint(package.directory->path(), error) != expected || fingerprint(sourceDirectory, error) != expected)
        return fail(error, QStringLiteral("打包期间源文件发生变化，请重试"));

    if (replace) {
        QSaveFile output(canonicalTarget);
        if (!output.open(QIODevice::WriteOnly)) return fail(error, output.errorString());
        if (!Plugins::PackageArchive::write(package.directory->path(), output, error)) return false;
        if (!output.commit()) return fail(error, output.errorString());
    } else {
        if (QFileInfo::exists(canonicalTarget)) return fail(error, QStringLiteral("目标插件包已存在，请选择其他路径"));
        QTemporaryFile output(QDir(parent.canonicalFilePath()).filePath(QStringLiteral(".ctxpkg-XXXXXX")));
        if (!output.open()) return fail(error, output.errorString());
        if (!Plugins::PackageArchive::write(package.directory->path(), output, error)) return false;
        if (!output.flush() || !output.rename(canonicalTarget)) return fail(error, output.errorString());
        output.setAutoRemove(false);
    }
    if (version) *version = package.manifest.version;
    return true;
}

PluginWorkspace::ArchiveInstall PluginWorkspace::prepareInstall(const QString &archive, bool fromAgent, QString *error)
{
    if (manager_->recovery() || !manager_->canPublish() || restoring_ || (agentBusy_ && !fromAgent)) {
        fail(error, manager_->recovery() ? QStringLiteral("请退出插件恢复模式后再安装") : QStringLiteral("插件操作正在进行，请稍后重试"));
        return {};
    }
    QTemporaryDir extracted;
    if (!extracted.isValid()) { fail(error, extracted.errorString()); return {}; }
    if (!Plugins::PackageArchive::extract(archive, extracted.path(), error)) return {};
    ArchiveInstall reviewed;
    reviewed.package = manager_->stagePackage(extracted.path(), error);
    if (!reviewed.package.directory) return {};

    manager_->scan();
    const auto id = reviewed.package.manifest.id;
    const QFileInfo pluginsRoot(manager_->pluginsDirectory());
    const auto root = pluginsRoot.canonicalFilePath();
    const auto record = manager_->record(id);
    const auto preference = ConfigManager::instance().config().pluginConfig.plugins.value(id);
    for (const auto &other : manager_->records()) {
        if (other->key.startsWith(id + QLatin1Char('@'))) {
            fail(error, QStringLiteral("存在重复插件 ID，请先处理冲突"));
            return {};
        }
    }
    const auto target = QFileInfo(sourcePath(id));
    if (root.isEmpty() || pluginsRoot.isSymLink() || pluginsRoot.isJunction() ||
        !Plugins::within(directory_, root) || QFileInfo(target.absolutePath()) != pluginsRoot ||
        !Plugins::PackageArchive::validFileName(target.fileName()) || target.isSymLink() || target.isJunction() ||
        (target.exists() && (!record || !target.isDir() || record->manifest.id != id))) {
        fail(error, QStringLiteral("插件源路径不可用，或已被其他文件占用"));
        return {};
    }
    if (target.exists()) {
        reviewed.previousFingerprint = fingerprint(target.absoluteFilePath(), error);
        if (reviewed.previousFingerprint.isEmpty()) return {};
    }
    reviewed.package.source = target.absoluteFilePath();
    reviewed.currentVersion = record && !record->manifest.version.isEmpty() ? record->manifest.version : preference.approvedVersion;
    reviewed.previousRevision = preference.activeRevision;
    reviewed.currentPermissions = preference.grantedPermissions;
    reviewed.replacing = record || !preference.activeRevision.isEmpty() || !preference.approvedVersion.isEmpty();
    return reviewed;
}

bool PluginWorkspace::install(const ArchiveInstall &reviewed, bool fromAgent,
                              PluginManager::PublishCompletion completion, QString *error, bool preserveEnabled)
{
    if (!reviewed.package.directory || manager_->recovery() || !manager_->canPublish() || restoring_ ||
        (agentBusy_ && !fromAgent)) return fail(error, QStringLiteral("当前无法安装插件，请稍后重试"));

    const auto started = std::make_shared<bool>(false);
    const auto commitSource = [this, reviewed, started](QString *failure) {
        const auto &package = reviewed.package;
        const auto id = package.manifest.id;
        const QFileInfo pluginsRoot(manager_->pluginsDirectory());
        const auto root = pluginsRoot.canonicalFilePath();
        const QFileInfo source(package.source);
        const auto preference = ConfigManager::instance().config().pluginConfig.plugins.value(id);
        if (root.isEmpty() || pluginsRoot.isSymLink() || pluginsRoot.isJunction() ||
            !Plugins::within(directory_, root) || pluginsRoot != QFileInfo(source.absolutePath()) ||
            preference.activeRevision != reviewed.previousRevision || source.isSymLink() || source.isJunction() ||
            (source.exists() != !reviewed.previousFingerprint.isEmpty()) ||
            (source.exists() && fingerprint(package.source, failure) != reviewed.previousFingerprint))
            return fail(failure, QStringLiteral("原有插件已发生变化，请重新审阅并安装"));
        // Detect source directories introduced by an external editor since the review.
        for (const auto &entry : QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (entry.absoluteFilePath() == source.absoluteFilePath()) continue;
            if (Plugins::Manifest::read(entry.absoluteFilePath()).id == id)
                return fail(failure, QStringLiteral("存在重复插件 ID，请先处理冲突"));
        }
        const auto recovery = QDir(directory_).filePath(QStringLiteral("plugin-recovery"));
        const auto pending = QDir(recovery).filePath(QStringLiteral("ctxpkg-install"));
        if (!QDir().mkpath(recovery) || !Plugins::within(directory_, recovery) ||
            QFileInfo(recovery).isSymLink() || QFileInfo(recovery).isJunction() || !QDir().mkdir(pending))
            return fail(failure, QStringLiteral("无法创建安装恢复目录，请检查是否有待恢复的安装"));
        *started = true;
        const QDir transaction(pending);
        const auto next = transaction.filePath(QStringLiteral("new"));
        const auto nextFingerprint = fingerprint(package.directory->path(), failure);
        if (nextFingerprint.isEmpty() || !copyTree(package.directory->path(), next, failure) ||
            fingerprint(next, failure) != nextFingerprint) {
            if (failure && failure->isEmpty()) *failure = QStringLiteral("无法准备插件源目录");
            return false;
        }
        const auto candidateRevision = QFileInfo(package.directory->path()).fileName();
        if (!writeJson(transaction.filePath(QStringLiteral("transaction.json")), {
                {QStringLiteral("plugin"), id}, {QStringLiteral("source"), source.fileName()},
                {QStringLiteral("previousRevision"), reviewed.previousRevision}, {QStringLiteral("candidateRevision"), candidateRevision},
                {QStringLiteral("previousFingerprint"), QString::fromLatin1(reviewed.previousFingerprint)},
                {QStringLiteral("candidateFingerprint"), QString::fromLatin1(nextFingerprint)}}, failure)) return false;
        if ((source.exists() && !QDir().rename(package.source, transaction.filePath(QStringLiteral("old")))) ||
            !QDir().rename(next, package.source))
            return fail(failure, QStringLiteral("无法替换插件源目录，文件可能被占用"));
        return true;
    };

    const auto done = [this, started, completion = std::move(completion)](const QString &failure) {
        QString recoveryError, result = failure;
        if (*started && !recoverPackageInstall(&recoveryError)) {
            if (failure.isEmpty())
                emit manager_->notification(QStringLiteral("插件已安装，恢复记录待清理"), recoveryError);
            else
                result += QStringLiteral("；恢复插件源目录失败：") + recoveryError;
        }
        if (completion) completion(result);
    };
    const auto mode = reviewed.replacing || preserveEnabled ? PluginManager::PublishMode::PreserveEnabled
                                                           : PluginManager::PublishMode::EnableOnFirstInstall;
    return manager_->beginPublication(reviewed.package, mode, done, commitSource, error);
}

QByteArray PluginWorkspace::installedFingerprint(const QString &plugin) const
{
    const auto preference = ConfigManager::instance().config().pluginConfig.plugins.value(plugin);
    if (preference.activeRevision.isEmpty()) return {};
    const auto manifest = manager_->installedRevision(preference.activeRevision);
    return manifest.valid() && manifest.id == plugin ? manifest.fingerprint : QByteArray();
}

bool PluginWorkspace::recoverPackageInstall(QString *error)
{
    const auto root = QDir(directory_).filePath(QStringLiteral("plugin-recovery/ctxpkg-install"));
    const QFileInfo info(root);
    if (!info.exists() && !info.isSymLink() && !info.isJunction()) return true;
    if (!info.isDir() || info.isSymLink() || info.isJunction() || !Plugins::within(directory_, root))
        return fail(error, QStringLiteral("安装恢复目录越界"));
    const QDir transaction(root);
    const auto journal = transaction.filePath(QStringLiteral("transaction.json"));
    const auto backup = transaction.filePath(QStringLiteral("old"));
    const auto discarded = transaction.filePath(QStringLiteral("discarded"));
    if (QFileInfo::exists(journal)) {
        if (QFileInfo(journal).isSymLink() || QFileInfo(journal).isJunction()) return fail(error, QStringLiteral("安装恢复记录越界"));
        const auto value = readJson(journal, error);
        const auto id = value.value(QStringLiteral("plugin")).toString();
        const auto name = value.value(QStringLiteral("source")).toString();
        const auto previous = value.value(QStringLiteral("previousRevision")).toString();
        const auto candidate = value.value(QStringLiteral("candidateRevision")).toString();
        const auto previousHash = value.value(QStringLiteral("previousFingerprint")).toString().toLatin1();
        const auto candidateHash = value.value(QStringLiteral("candidateFingerprint")).toString().toLatin1();
        const auto active = ConfigManager::instance().config().pluginConfig.plugins.value(id).activeRevision;
        static const QRegularExpression revision(QStringLiteral("\\Arevision-[A-Za-z0-9]{6}\\z"));
        static const QRegularExpression digest(QStringLiteral("\\A[0-9a-f]{64}\\z"));
        if (!Plugins::validId(id) || !Plugins::PackageArchive::validFileName(name) || !revision.match(candidate).hasMatch() ||
            !digest.match(QString::fromLatin1(candidateHash)).hasMatch() ||
            (!previousHash.isEmpty() && !digest.match(QString::fromLatin1(previousHash)).hasMatch()) ||
            (active != candidate && active != previous))
            return fail(error, QStringLiteral("安装恢复记录损坏，原文件已保留"));
        const auto pluginRoot = manager_->pluginsDirectory();
        const auto target = QDir(pluginRoot).filePath(name);
        const QFileInfo source(target);
        if (!Plugins::within(directory_, pluginRoot) || QFileInfo(pluginRoot).isSymLink() || QFileInfo(pluginRoot).isJunction() ||
            source.isSymLink() || source.isJunction()) return fail(error, QStringLiteral("插件源目录越界"));
        const auto currentHash = source.exists() ? fingerprint(target, error) : QByteArray();
        if ((source.exists() && currentHash.isEmpty()) || (active == candidate && currentHash != candidateHash))
            return fail(error, QStringLiteral("恢复时发现插件源目录已变化，原文件已保留"));
        if (active == previous && currentHash != previousHash) {
            if ((!currentHash.isEmpty() && currentHash != candidateHash) ||
                (!previousHash.isEmpty() && fingerprint(backup, error) != previousHash))
                return fail(error, QStringLiteral("恢复时发现插件源目录或备份已变化，原文件已保留"));
            if ((!currentHash.isEmpty() && !QDir().rename(target, discarded)) ||
                (!previousHash.isEmpty() && !QDir().rename(backup, target)))
                return fail(error, QStringLiteral("无法恢复原插件目录，备份位于 %1").arg(root));
        }
    } else if (QFileInfo::exists(backup) || QFileInfo::exists(discarded)) {
        return fail(error, QStringLiteral("安装恢复记录缺失，原文件已保留"));
    }

    for (const auto &path : {transaction.filePath(QStringLiteral("new")), backup, discarded}) {
        const QFileInfo entry(path);
        if (entry.isSymLink() || entry.isJunction() || (entry.exists() && (!entry.isDir() || !QDir(path).removeRecursively())))
            return fail(error, QStringLiteral("无法清理安装恢复目录：%1").arg(path));
    }
    if ((QFileInfo::exists(journal) && !QFile::remove(journal)) || !QDir().rmdir(root))
        return fail(error, QStringLiteral("无法清理安装恢复记录：%1").arg(root));
    return true;
}

bool PluginWorkspace::apply(const QString &plugin, PluginManager::PublishCompletion completion, QString *error)
{
    auto package = validate(plugin, error);
    if (!package.directory) return false;
    return manager_->publish(package, PluginManager::PublishMode::PreserveEnabled, std::move(completion), error);
}
bool PluginWorkspace::restore(const QString &plugin, const QString &snapshot, QString *error)
{
    const auto path = sourcePath(plugin), parent = QFileInfo(path).absolutePath();
    if (!Plugins::within(manager_->pluginsDirectory(), path) || QFileInfo(path).isSymLink() || QFileInfo(path).isJunction())
        return fail(error, QStringLiteral("插件源目录越界"));
    QTemporaryDir staging(QDir(parent).filePath(QStringLiteral(".restore-XXXXXX")));
    if (!staging.isValid() || !copyTree(snapshot, QDir(staging.path()).filePath(QStringLiteral("new")), error)) return false;
    QDir dir;
    const auto old = QDir(staging.path()).filePath(QStringLiteral("old"));
    if (!dir.rename(path, old)) return fail(error, QStringLiteral("无法替换源目录，文件可能被占用"));
    if (!dir.rename(QDir(staging.path()).filePath(QStringLiteral("new")), path)) {
        if (!dir.rename(old, path)) { staging.setAutoRemove(false); return fail(error, QStringLiteral("恢复失败，原包保留在 %1").arg(old)); }
        return fail(error, QStringLiteral("无法安装恢复包"));
    }
    return true;
}
bool PluginWorkspace::readSnapshotManifest(const QString &plugin, const QString &version,
                                           Plugins::Manifest &out, QString *error) const
{
    const auto root = versionDirectory(plugin, version);
    if (root.isEmpty()) return fail(error, QStringLiteral("版本不存在"));
    const auto record = readJson(QDir(root).filePath(QStringLiteral("record.json")), error);
    const auto target = QDir(root).filePath(QStringLiteral("package"));
    const auto expected = record.value(QStringLiteral("fingerprint")).toString().toLatin1();
    if (expected.isEmpty() || fingerprint(target, error) != expected)
        return fail(error, QStringLiteral("备份包校验失败，未修改源文件"));
    const auto candidate = Plugins::Manifest::read(target);
    if (!candidate.valid() || candidate.id != plugin)
        return fail(error, QStringLiteral("回滚预检失败，未修改源文件：") +
                    (candidate.valid() ? QStringLiteral("插件 ID 不匹配") : candidate.failure));
    out = candidate;
    return true;
}
bool PluginWorkspace::rollback(const QString &plugin, const QString &version, PluginManager::PublishCompletion completion, QString *error, bool fromAgent, const QJsonObject *expectedPermissions)
{
    if (restoring_ || manager_->publishing() || !manager_->canPublish() || (agentBusy_ && !fromAgent)) return fail(error, QStringLiteral("当前无法回滚，请等待插件操作完成或停止 Agent"));
    const auto root = versionDirectory(plugin, version);
    if (root.isEmpty()) return fail(error, QStringLiteral("版本不存在"));
    const auto record = readJson(QDir(root).filePath(QStringLiteral("record.json")), error);
    const auto target = QDir(root).filePath(QStringLiteral("package"));
    const auto expected = record.value(QStringLiteral("fingerprint")).toString().toLatin1();
    if (expected.isEmpty() || fingerprint(target, error) != expected)
        return fail(error, QStringLiteral("备份包校验失败，未修改源文件"));
    // Reject incompatible snapshots before touching source files or creating a recovery journal.
    const auto candidate = Plugins::Manifest::read(target);
    if (!candidate.valid() || candidate.id != plugin)
        return fail(error, QStringLiteral("回滚预检失败，未修改源文件：") +
                    (candidate.valid() ? QStringLiteral("插件 ID 不匹配") : candidate.failure));
    if (expectedPermissions && candidate.permissions != *expectedPermissions)
        return fail(error, QStringLiteral("CONFLICT：目标快照权限已变化，请重新审阅"));
    const auto backup = checkpoint(plugin, {}, QStringLiteral("回滚前备份"), error);
    if (backup.isEmpty()) return false;
    const auto saved = QDir(versionDirectory(plugin, backup)).filePath(QStringLiteral("package"));
    const auto original = fingerprint(saved, error);
    if (original.isEmpty() || fingerprint(sourcePath(plugin), error) != original)
        return fail(error, QStringLiteral("CONFLICT：回滚前源文件发生变化，请重新审阅"));
    const auto recoveryRoot = QDir(directory_).filePath(QStringLiteral("plugin-recovery"));
    if (!QDir().mkpath(recoveryRoot) || !Plugins::within(directory_, recoveryRoot))
        return fail(error, QStringLiteral("无法创建回滚恢复日志"));
    const auto journal = QDir(recoveryRoot).filePath(plugin + QStringLiteral(".json"));
    if (QFileInfo::exists(journal)) return fail(error, QStringLiteral("存在待处理的回滚恢复记录"));
    const auto previousRevision = ConfigManager::instance().config().pluginConfig.plugins.value(plugin).activeRevision;
    if (!writeJson(journal, {{QStringLiteral("version"), 1}, {QStringLiteral("plugin"), plugin},
        {QStringLiteral("targetHash"), record.value(QStringLiteral("fingerprint"))},
        {QStringLiteral("backup"), backup}, {QStringLiteral("activeRevision"), previousRevision}}, error)) return false;
    if (!restore(plugin, target, error)) {
        QString cleanup;
        if (QFileInfo::exists(sourcePath(plugin))) {
            if (!QFile::remove(journal)) cleanup = QStringLiteral("恢复日志清理失败");
            else finish(plugin, backup, QStringLiteral("pending"), &cleanup);
        }
        if (error && !cleanup.isEmpty()) *error += QStringLiteral("；") + cleanup;
        return false;
    }
    restoring_ = true;
    const auto done = [this, plugin, backup, saved, journal, expected, completion](const QString &failure) {
        QString result = failure, storage;
        bool resolved = failure.isEmpty();
        if (!resolved) {
            if (fingerprint(sourcePath(plugin), &storage) != expected)
                result += QStringLiteral("；源文件已变化，保留备份");
            else if (restore(plugin, saved, &storage))
                resolved = true;
            else
                result += QStringLiteral("；恢复回滚前文件失败：") + storage;
        }
        if (resolved) {
            if (!QFile::remove(journal)) result += QStringLiteral("；恢复日志清理失败");
            else if (!finish(plugin, backup, failure.isEmpty() ? QStringLiteral("rolled-back") : QStringLiteral("pending"), &storage))
                result += QStringLiteral("；版本记录保存失败：") + storage;
        }
        restoring_ = false;
        manager_->scan(); emit changed();
        if (completion) completion(result);
    };
    if (!apply(plugin, done, error)) { const auto failure = error ? *error : QStringLiteral("回滚加载失败"); done(failure); return true; }
    return true;
}

bool PluginWorkspace::recover(QString *error)
{
    if (!recoverPackageInstall(error)) return false;
    const auto root = QDir(directory_).filePath(QStringLiteral("plugin-recovery"));
    if (!QFileInfo::exists(root)) return true;
    if (!Plugins::within(directory_, root)) return fail(error, QStringLiteral("恢复日志目录越界"));
    for (const auto &file : QDir(root).entryInfoList({QStringLiteral("*.json")}, QDir::Files | QDir::NoSymLinks)) {
        const auto value = readJson(file.absoluteFilePath(), error);
        const auto plugin = value.value(QStringLiteral("plugin")).toString();
        if (value.value(QStringLiteral("version")).toInt() != 1 || !Plugins::validId(plugin) || file.completeBaseName() != plugin)
            return fail(error, QStringLiteral("回滚恢复日志损坏，原文件保留"));
        const auto backup = value.value(QStringLiteral("backup")).toString();
        const auto version = versionDirectory(plugin, backup);
        if (version.isEmpty()) return fail(error, QStringLiteral("回滚备份不可用"));
        const auto saved = QDir(version).filePath(QStringLiteral("package"));
        const auto record = readJson(QDir(version).filePath(QStringLiteral("record.json")), error);
        if (record.value(QStringLiteral("fingerprint")).toString().isEmpty() ||
            fingerprint(saved, error) != record.value(QStringLiteral("fingerprint")).toString().toLatin1())
            return fail(error, QStringLiteral("回滚备份损坏"));
        const auto active = ConfigManager::instance().config().pluginConfig.plugins.value(plugin).activeRevision;
        // If the revision pointer changed, the atomic publication already committed.
        if (active == value.value(QStringLiteral("activeRevision")).toString()) {
            const auto source = sourcePath(plugin);
            if (!QFileInfo::exists(source)) {
                if (!copyTree(saved, source, error)) return false;
            } else {
                const auto current = fingerprint(source, error);
                if (current.isEmpty()) return false;
                if (current != record.value(QStringLiteral("fingerprint")).toString().toLatin1()) {
                    if (current != value.value(QStringLiteral("targetHash")).toString().toLatin1())
                        return fail(error, QStringLiteral("回滚中断后源文件已变化，已保留源文件和备份：%1").arg(plugin));
                    if (!restore(plugin, saved, error)) return false;
                }
            }
        }
        if (!QFile::remove(file.absoluteFilePath())) return fail(error, QStringLiteral("无法清理回滚恢复日志"));
    }
    return true;
}
