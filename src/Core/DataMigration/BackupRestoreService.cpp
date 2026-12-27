#include "DataMigrationService.h"
#include "../Agent/AgentModel.h"
#include "../Agent/AgentPlatform.h"
#include "../CloudSync/CloudStateStore.h"
#include "../ConfigManager/ConfigManager.h"
#include "../Plugins/PluginManifest.h"
#include "../ScheduledProfiles/LocalScheduledProfiles.h"
#include "../ScheduledProfiles/ScheduledProfileTypes.h"
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryDir>

namespace Migration {
using namespace Qt::StringLiterals;
namespace {
const auto configFile = u"MainConfig.json"_s;
const auto cloudFile = u"cloud/state.json"_s;
const auto scheduledManifestFile = u"scheduled-profiles/manifest.json"_s;
const auto scheduledSnapshotsPrefix = u"scheduled-profiles/snapshots/"_s;
const auto secretsFile = u"credentials/keys.json"_s;
const auto missingFile = u"credentials/missing.json"_s;
const QStringList pluginRoots{u"plugins"_s, u"plugin-data"_s, u"plugin-history"_s, u"plugin-versions"_s};

bool ignored(const QString& path)
{
    const auto lower = path.toLower();
    static const QStringList excluded{u"logs"_s, u"cache"_s, u"temp"_s, u"updates"_s, u"plugin-recovery"_s,
                                      u"credentials"_s, u".migration-rollback"_s};
    return excluded.contains(lower.section('/', 0, 0)) || lower.endsWith(u".lock"_s) ||
           lower.endsWith(u".ctxbackup"_s) || lower.endsWith(u".log"_s) || lower.endsWith(u".tmp"_s);
}

QByteArray read(const QString& path)
{
    QFile file(path);
    require(file.open(QIODevice::ReadOnly) && file.size() <= 256 * 1024 * 1024, u"文件无法读取或过大："_s + path);
    const auto result = file.read(file.size());
    require(file.error() == QFileDevice::NoError && result.size() == file.size(), u"读取时文件发生变化："_s + path);
    return result;
}

void collect(const QDir& root, const QString& prefix, Files& files, qint64& size)
{
    const QDir dir(prefix.isEmpty() ? root.absolutePath() : checkedPath(root, prefix));
    require(dir.isReadable(), u"目录不可读："_s + dir.path());
    for (const auto& info : dir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System)) {
        const auto name = prefix.isEmpty() ? info.fileName() : prefix + '/' + info.fileName();
        if (ignored(name)) continue;
        const auto path = checkedPath(root, name);
        if (info.isDir()) collect(root, name, files, size);
        else {
            require(info.isFile() && (size += info.size()) <= 256 * 1024 * 1024 && files.size() < 49999,
                    u"备份超过 256 MiB、文件数过多或包含非常规文件"_s);
            files.insert(name, read(path));
        }
    }
}

QMap<QString, QString> providers(const Config& config)
{
    QMap<QString, QString> result;
    const auto& agent = config.agentConfig;
    for (const auto& item : agent[agent.contains("providers") ? "providers" : "connections"].toArray()) {
        const auto connection = AgentProvider::fromJson(item.toObject()).connection();
        if (!QUuid(connection.id).isNull() && QUuid(connection.id).toString(QUuid::WithoutBraces) == connection.id &&
            !connection.endpoint().isEmpty()) result[connection.id] = connection.endpoint().toString(QUrl::FullyEncoded);
    }
    return result;
}

QByteArray keys(const QMap<QString, QString>& targets)
{
    Array entries;
    for (auto it = targets.begin(); it != targets.end(); ++it) {
        bool failed = false;
        const auto secret = AgentPlatform::readKey(it.key(), it.value(), &failed);
        require(!failed, u"无法读取本应用的 Windows 凭据"_s);
        entries.append(Object{{"id", it.key()}, {"endpoint", it.value()}, {"value", secret}});
    }
    return QJsonDocument(entries).toJson(QJsonDocument::Compact);
}

void setKeys(const QByteArray& data, bool rollback)
{
    for (const QJsonValue entry : QJsonDocument::fromJson(data).array()) {
        const auto id = entry["id"].toString(), endpoint = entry["endpoint"].toString(), key = entry["value"].toString();
        require(!QUuid(id).isNull() && !endpoint.isEmpty(), u"凭据目标无效"_s);
        if (!rollback && key.isEmpty()) continue;
        require(key.isEmpty() ? AgentPlatform::removeKey(id, endpoint) : AgentPlatform::saveKey(id, endpoint, key),
                u"写入 Windows 凭据失败"_s);
    }
}

void externalFiles(const QJsonValue& value, QStringList& warnings)
{
    if (value.isObject()) {
        const auto obj = value.toObject();
        for (const auto& child : obj) externalFiles(child, warnings);
    } else if (value.isArray()) {
        for (const auto& child : value.toArray()) externalFiles(child, warnings);
    } else if (value.isString() && QDir::isAbsolutePath(value.toString()) && !value.toString().startsWith(':'))
        warnings.append(u"绝对路径需在目标设备核对："_s + value.toString());
}

void writeFiles(const QDir& root, const Files& files)
{
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (it.key() == secretsFile || it.key() == missingFile) continue;
        require(!ignored(it.key()), u"不能写入保留路径"_s);
        const auto path = checkedPath(root, it.key());
        require(QDir().mkpath(QFileInfo(path).absolutePath()), u"无法创建目录："_s + path);
        atomicWrite(path, it.value());
    }
}

void removeFiles(const QDir& root, const QStringList& paths)
{
    for (const auto& name : paths) {
        require(!ignored(name), u"无法移除保留文件"_s);
        const auto path = checkedPath(root, name);
        require(!QFileInfo::exists(path) || QFile::remove(path), u"无法移除文件："_s + path);
    }
}

Config decodeConfig(const QByteArray& data)
{
    Config config;
    QString error;
    const auto doc = QJsonDocument::fromJson(data);
    require(doc.isObject(), u"主配置 JSON 损坏"_s);
    if (!ConfigManager::decode(doc.object(), config, &error) || !ConfigManager::validateCandidate(config, &error)) throw error;
    return config;
}

void validateComponents(const Backup& backup)
{
    if (backup.files.contains(cloudFile)) {
        Cloud::State state;
        QString error;
        if (!CloudStateStore::decode(backup.files.value(cloudFile), state, &error)) throw error;
        require(state.cloudProfileId.isEmpty() || backup.profiles.contains(state.cloudProfileId), u"缺少集控档案"_s);
    }
    if (backup.pluginFolders.isEmpty()) return;
    QTemporaryDir staging(QDir::temp().filePath(u"ctx-migration-XXXXXX"_s));
    require(staging.isValid(), u"无法创建校验目录"_s);
    Files selected;
    for (auto it = backup.files.begin(); it != backup.files.end(); ++it)
        if (it.key().startsWith(u"plugins/"_s) || it.key().startsWith(u"plugin-versions/"_s))
            selected.insert(it.key(), it.value());
    writeFiles(QDir(staging.path()), selected);
    for (auto it = backup.pluginFolders.begin(); it != backup.pluginFolders.end(); ++it) {
        const auto manifest = Plugins::Manifest::read(staging.filePath(u"plugins/"_s + it.value()));
        require(manifest.valid() && manifest.id == it.key(), it.key() + u" 插件校验失败："_s + manifest.failure);
        const auto revision = backup.config.pluginConfig.plugins.value(it.key()).activeRevision;
        if (!revision.isEmpty()) {
            require(QRegularExpression(u"^revision-[a-zA-Z0-9]{6}$"_s).match(revision).hasMatch(), u"插件版本目录无效"_s);
            const auto version = Plugins::Manifest::read(checkedPath(QDir(staging.path()), u"plugin-versions/"_s + revision));
            require(version.valid() && version.id == it.key(), u"插件发布版本无效："_s + it.key());
        }
    }
}
}

bool credentialsMatch(const Backup& backup, const Config& target)
{
    const auto allowed = providers(target);
    for (const QJsonValue entry : QJsonDocument::fromJson(backup.files.value(secretsFile)).array()) {
        if (entry["value"].toString().isEmpty()) continue;
        if (allowed.value(entry["id"].toString()) != entry["endpoint"].toString()) return false;
    }
    return true;
}

void inspect(Backup& backup)
{
    backup.config = decodeConfig(backup.files.value(configFile));
    externalFiles(ConfigManager::encode(backup.config), backup.warnings);
    for (auto it = backup.files.begin(); it != backup.files.end(); ++it) {
        const auto& path = it.key();
        require(!ignored(path) || path == secretsFile, u"包含保留路径："_s + path);
        if (path == u"agent/sessions.json"_s) {
            const auto sessions = QJsonDocument::fromJson(it.value());
            require(it.value().size() <= 8 * 1024 * 1024 && sessions.isArray(), u"AI Agent 会话文件损坏或过大"_s);
            QSet<QString> ids;
            for (const QJsonValue session : sessions.array()) {
                const auto id = session["id"].toString();
                require(!QUuid(id).isNull() && QUuid(id).toString(QUuid::WithoutBraces) == id && !ids.contains(id),
                        u"AI Agent 会话 ID 无效或重复"_s);
                ids.insert(id);
            }
        }
        if (path.startsWith(u"plugin-data/"_s) && path.endsWith(u"/storage.json"_s) && path.count('/') == 2) {
            const auto store = QJsonDocument::fromJson(it.value()).object();
            require(it.value().size() <= 1024 * 1024 && store["schemaVersion"].toInt() == 1 && store["values"].isObject(),
                    u"插件私有数据损坏或版本不兼容："_s + path);
        }
        if (path.startsWith(u"profiles/"_s) && path.count('/') == 1 && path.endsWith(u".json"_s, Qt::CaseInsensitive)) {
            Profile profile;
            QString error;
            if (!ProfileExchange::decode(it.value(), Format::NativeJson, profile, nullptr, &error)) throw path + u"："_s + error;
            const auto id = QFileInfo(path).completeBaseName();
            if (profile.name.trimmed().isEmpty()) profile.name = id;
            backup.profiles.insert(id, profile);
            externalFiles(QJsonDocument::fromJson(it.value()).object(), backup.warnings);
        }
        if (path.startsWith(u"plugins/"_s) && path.count('/') == 2 && path.endsWith(u"/manifest.json"_s)) {
            const auto id = QJsonDocument::fromJson(it.value()).object()["id"].toString();
            require(Plugins::validId(id) && !backup.pluginFolders.contains(id), u"插件 ID 无效或重复："_s + id);
            backup.pluginFolders[id] = path.section('/', 1, 1);
        }
    }
    if (backup.files.contains(scheduledManifestFile)) {
        QList<LocalScheduledProfiles::Entry> entries;
        QString error;
        if (!LocalScheduledProfiles::validateManifestBytes(backup.files.value(scheduledManifestFile), entries, &error))
            throw u"定时档案清单无效："_s + error;
        for (const auto& entry : entries) {
            if (!entry.snapshotAvailable) continue;
            const auto snapKey = scheduledSnapshotsPrefix + entry.id + u".json"_s;
            require(backup.files.contains(snapKey), u"缺少定时档案快照："_s + entry.title);
            Profile decoded;
            if (!ScheduledProfiles::decodeSnapshot(backup.files.value(snapKey), entry.formatVersion,
                                                   entry.sha256, /*allowFileAudio=*/true, decoded, &error))
                throw u"定时档案快照损坏（"_s + entry.title + u"）："_s + error;
        }
    }
    require(backup.profiles.contains(backup.config.profileName), u"备份缺少当前档案"_s);
    const auto allowed = providers(backup.config);
    const auto secrets = QJsonDocument::fromJson(backup.files.value(secretsFile));
    require(secrets.isArray(), u"备份凭据结构无效"_s);
    for (const QJsonValue entry : secrets.array()) {
        const auto id = entry["id"].toString();
        require(allowed.contains(id) && allowed[id] == entry["endpoint"].toString() && entry["value"].isString(), u"凭据与供应商不匹配"_s);
    }
    backup.warnings.removeDuplicates();
    validateComponents(backup);
}

Backup capture(const QDir& root)
{
    Backup backup;
    qint64 size = 0;
    collect(root, {}, backup.files, size);
    const auto config = decodeConfig(backup.files.value(configFile));
    backup.files.insert(secretsFile, keys(providers(config)));
    inspect(backup);
    return backup;
}

QString recover(const QDir& root, const QString& password)
{
    try {
        const auto files = openArchive(journal(root), password, true).files;
        const auto missing = QJsonDocument::fromJson(files.value(missingFile));
        require(missing.isArray(), u"回滚清单损坏"_s);
        removeFiles(root, missing.toVariant().toStringList());
        writeFiles(root, files);
        if (files.contains(secretsFile)) setKeys(files.value(secretsFile), true);
        require(QFile::remove(journal(root)), u"无法清理回滚记录"_s);
        return {};
    } catch (const QString& error) { return error; }
}


QString restore(const QDir& root, const Backup& backup, const Options& options, const QString& password)
{
    bool started = false;
    try {
        require(!QFileInfo::exists(journal(root)), u"已有未完成的恢复任务"_s);
        Files changes, previous;
        QStringList missing, obsolete;
        auto config = decodeConfig(read(checkedPath(root, configFile)));
        if (options.settings) {
            auto next = backup.config;
            next.profileName = config.profileName;
            next.pluginConfig = config.pluginConfig;
            next.agentConfig = config.agentConfig;
            config = next;
        }
        if (options.agent) config.agentConfig = backup.config.agentConfig;
        QMap<QString, QString> ids;
        QSet<QString> used;
        const QDir profiles(checkedPath(root, u"profiles"_s));
        for (const auto& file : profiles.entryList({u"*.json"_s}, QDir::Files | QDir::NoSymLinks)) {
            Profile profile;
            if (ProfileExchange::readFile(profiles.filePath(file), Format::NativeJson, profile))
                used.insert((profile.name.trimmed().isEmpty() ? QFileInfo(file).completeBaseName() : profile.name).toCaseFolded());
        }
        if (options.profiles) {
            for (auto it = backup.profiles.begin(); it != backup.profiles.end(); ++it) {
                auto profile = it.value();
                profile.name = uniqueName(profile.name, used);
                const auto id = uuid();
                require(!profiles.exists(id + u".json"_s), u"新档案 ID 冲突"_s);
                ids.insert(it.key(), id);
                QByteArray bytes;
                QString error;
                if (!ProfileExchange::serialize(profile, Format::NativeJson, bytes, nullptr, &error)) throw error;
                changes[u"profiles/"_s + id + u".json"_s] = bytes;
            }
        }
        if (options.current) {
            require(ids.contains(backup.config.profileName), u"切换需要导入对应档案"_s);
            config.profileName = ids[backup.config.profileName];
        }

        QMap<QString, QString> prefixes;
        if (options.agent) prefixes.insert(u"agent/"_s, u"agent/"_s);
        if (options.cloud) {
            require(backup.files.contains(cloudFile), u"备份没有集控状态"_s);
            prefixes.insert(u"cloud/"_s, u"cloud/"_s);
        }
        if (options.plugins) {
            QMap<QString, QString> installed;
            const QDir plugins(checkedPath(root, u"plugins"_s));
            for (const auto& dir : plugins.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const auto path = checkedPath(root, u"plugins/"_s + dir + u"/manifest.json"_s);
                if (!QFileInfo::exists(path)) continue;
                const auto id = QJsonDocument::fromJson(read(path)).object()["id"].toString();
                if (!id.isEmpty()) installed[id] = dir;
            }
            QSet<QString> skippedVersions;
            for (auto it = backup.pluginFolders.begin(); it != backup.pluginFolders.end(); ++it) {
                const auto& id = it.key();
                const auto folder = installed.value(id, it.value());
                const bool conflict = plugins.exists(folder) || installed.contains(id) || config.pluginConfig.plugins.contains(id) ||
                    QFileInfo::exists(root.filePath(u"plugin-data/"_s + id));
                if (conflict && !options.replace.contains(id)) {
                    skippedVersions.insert(backup.config.pluginConfig.plugins.value(id).activeRevision);
                    continue;
                }
                require(!plugins.exists(folder) || installed.value(id) == folder, u"其他插件已占用目录："_s + folder);
                prefixes[u"plugins/"_s + it.value() + '/'] = u"plugins/"_s + folder + '/';
                for (const auto& category : {u"plugin-data/"_s, u"plugin-history/"_s})
                    prefixes[category + id + '/'] = category + id + '/';
                PluginPreference preference;
                preference.sourceName = folder;
                preference.activeRevision = backup.config.pluginConfig.plugins.value(id).activeRevision;
                if (!preference.activeRevision.isEmpty()) {
                    const auto version = u"plugin-versions/"_s + preference.activeRevision + '/';
                    require(!QFileInfo::exists(root.filePath(version)) ||
                            config.pluginConfig.plugins.value(id).activeRevision == preference.activeRevision,
                            u"插件版本目录冲突："_s + id);
                    prefixes[version] = version;
                }
                config.pluginConfig.plugins[id] = preference;
            }
            // Preserve detached plugin data and historical revisions on a fresh device.
            // Never overwrite existing stores outside the explicitly selected plugins.
            for (auto it = backup.files.begin(); it != backup.files.end(); ++it) {
                if (it.key().count('/') < 2) continue;
                const auto category = it.key().section('/', 0, 0);
                if (category != u"plugin-data"_s && category != u"plugin-history"_s && category != u"plugin-versions"_s) continue;
                const auto folder = it.key().section('/', 1, 1);
                if (category == u"plugin-versions"_s && skippedVersions.contains(folder)) continue;
                if (category != u"plugin-versions"_s && (backup.pluginFolders.contains(folder) ||
                    installed.contains(folder) || config.pluginConfig.plugins.contains(folder))) continue;
                const auto relative = category + '/' + folder;
                if (!QFileInfo::exists(checkedPath(root, relative))) prefixes[relative + '/'] = relative + '/';
            }
        }
        for (auto it = backup.files.begin(); it != backup.files.end(); ++it) {
            const auto& path = it.key();
            const auto first = path.section('/', 0, 0);
            const auto prefix = path.section('/', 0, pluginRoots.contains(first) ? 1 : 0) + '/';
            if (path.startsWith(prefix) && prefixes.contains(prefix)) changes[prefixes.value(prefix) + path.mid(prefix.size())] = it.value();
            else if (options.other && !ignored(path) && !pluginRoots.contains(first.toLower()) &&
                     !QStringList{u"agent"_s, u"cloud"_s, u"profiles"_s, u"scheduled-profiles"_s, u"mainconfig.json"_s}.contains(first.toLower())) {
                if (!QFileInfo::exists(checkedPath(root, path))) changes[path] = it.value();
            }
        }
        if (options.other && backup.files.contains(scheduledManifestFile) &&
            !QFileInfo::exists(checkedPath(root, scheduledManifestFile))) {
            changes[scheduledManifestFile] = backup.files.value(scheduledManifestFile);
            QList<LocalScheduledProfiles::Entry> entries;
            QString manifestError;
            if (!LocalScheduledProfiles::validateManifestBytes(backup.files.value(scheduledManifestFile), entries, &manifestError))
                throw manifestError;
            for (const auto& entry : entries) {
                if (!entry.snapshotAvailable) continue;
                const auto snapKey = scheduledSnapshotsPrefix + entry.id + u".json"_s;
                if (backup.files.contains(snapKey))
                    changes[snapKey] = backup.files.value(snapKey);
            }
        }
        if (options.cloud) {
            auto state = QJsonDocument::fromJson(changes.value(cloudFile)).object();
            const auto source = state["cloud_profile_id"].toString();
            if (!source.isEmpty()) {
                require(ids.contains(source), u"集控恢复需要导入关联档案"_s);
                state["cloud_profile_id"] = ids[source];
            }
            changes[cloudFile] = QJsonDocument(state).toJson();
        }
        QString error;
        if (!ConfigManager::validateCandidate(config, &error)) throw error;
        changes[configFile] = QJsonDocument(ConfigManager::encode(config)).toJson();
        // Snapshot replaced subtrees, including files absent from the incoming backup.
        qint64 size = 0;
        for (const auto& prefix : std::as_const(prefixes)) {
            const auto folder = prefix.chopped(1);
            if (QFileInfo::exists(checkedPath(root, folder))) collect(root, folder, previous, size);
        }
        QSet<QString> oldPaths, newPaths;
        for (const auto& path : changes.keys()) newPaths.insert(path.toCaseFolded());
        for (const auto& path : previous.keys()) {
            oldPaths.insert(path.toCaseFolded());
            if (!newPaths.contains(path.toCaseFolded())) obsolete.append(path);
        }
        for (const auto& path : changes.keys()) {
            const auto target = checkedPath(root, path);
            if (!QFileInfo::exists(target)) missing.append(path);
            else if (!oldPaths.contains(path.toCaseFolded())) previous[path] = read(target);
        }
        previous[missingFile] = QJsonDocument(Array::fromStringList(missing)).toJson();
        if (options.credentials) {
            require(credentialsMatch(backup, config), u"恢复凭据需要同时恢复对应的供应商配置"_s);
            QMap<QString, QString> incoming;
            for (const QJsonValue entry : QJsonDocument::fromJson(backup.files.value(secretsFile)).array())
                if (!entry["value"].toString().isEmpty()) incoming.insert(entry["id"].toString(), entry["endpoint"].toString());
            previous[secretsFile] = keys(incoming);
        }
        atomicWrite(journal(root), seal(previous, password, true));
        started = true;
        removeFiles(root, obsolete);
        writeFiles(root, changes);
        if (options.credentials) setKeys(backup.files.value(secretsFile), false);
        require(QFile::remove(journal(root)), u"无法提交恢复事务"_s);
        return {};
    } catch (const QString& failure) {
        if (!started) return failure;
        const auto rollback = recover(root, password);
        return failure + (rollback.isEmpty() ? u"\n已回滚"_s : u"\n回滚失败："_s + rollback);
    }
}
}
