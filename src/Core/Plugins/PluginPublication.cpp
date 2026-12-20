#include "PluginManager.h"
#include "PluginIo.h"
#include "PluginPackageArchive.h"
#include "PluginRuntime.h"
#include "PluginContracts.h"
#include "PluginWorkspace.h"

#include "../ConfigManager/ConfigManager.h"
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>
#include <QTemporaryDir>
#include <QTimer>
#include <utility>

namespace
{
bool fail(QString *error, const QString &message)
{
    if (error) *error = message;
    return false;
}

bool removeManagedDirectory(const QString &parentRoot, const QString &targetPath, const QString &label, QString *error)
{
    const QFileInfo info(targetPath);
    if (!info.exists() && !info.isSymLink() && !info.isJunction())
        return true;
    const auto parentCanonical = QFileInfo(parentRoot).canonicalFilePath();
    const auto targetCanonical = info.canonicalFilePath();
    if (info.isSymLink() || info.isJunction() || !info.isDir() || parentCanonical.isEmpty() ||
        targetCanonical.isEmpty() || !Plugins::within(parentRoot, targetPath) ||
        QFileInfo(targetCanonical).canonicalPath().compare(parentCanonical,
#ifdef Q_OS_WIN
                                                         Qt::CaseInsensitive
#else
                                                         Qt::CaseSensitive
#endif
                                                         ) != 0) {
        return fail(error, QStringLiteral("%1路径越界或是链接").arg(label));
    }
    if (!QDir(targetPath).removeRecursively())
        return fail(error, QStringLiteral("无法删除%1，文件可能正被占用").arg(label));
    return true;
}
}

PluginManager::Package PluginManager::stagePackage(const QString &source, QString *error) const
{
    const auto root = QDir(directory_).filePath(QStringLiteral("plugin-versions"));
    const auto sourcePath = QFileInfo(source).canonicalFilePath();
    if (sourcePath.isEmpty() || QFileInfo(source).isSymLink() || QFileInfo(source).isJunction() ||
        !QDir().mkpath(root) || !Plugins::within(directory_, root)) {
        fail(error, QStringLiteral("插件来源或版本目录不可用"));
        return {};
    }
    auto snapshot = std::make_shared<QTemporaryDir>(QDir(root).filePath(QStringLiteral("revision-XXXXXX")));
    if (!snapshot->isValid()) {
        fail(error, snapshot->errorString());
        return {};
    }
    QDirIterator entries(sourcePath, QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System,
                         QDirIterator::Subdirectories);
    const QDir sourceDir(sourcePath), targetDir(snapshot->path());
    qint64 size = 0;
    int count = 0;
    while (entries.hasNext()) {
        const auto path = entries.next();
        const auto info = entries.fileInfo();
        const auto relative = sourceDir.relativeFilePath(path);
        const auto target = targetDir.filePath(relative);
        if (info.isSymLink() || info.isJunction() || !Plugins::within(sourcePath, path) ||
            ++count > 512 || (info.isFile() && (size += info.size()) > 16 * 1024 * 1024)) {
            fail(error, QStringLiteral("插件包包含链接、越界路径或超出大小限制"));
            return {};
        }
        const bool copied = info.isDir() ? QDir().mkpath(target)
            : info.isFile() && QDir().mkpath(QFileInfo(target).absolutePath()) && QFile::copy(path, target);
        if (!copied) {
            fail(error, QStringLiteral("无法复制插件文件：%1").arg(relative));
            return {};
        }
    }
    auto manifest = Plugins::Manifest::read(snapshot->path());
    if (!manifest.valid()) {
        fail(error, manifest.failure);
        return {};
    }
    return {manifest, std::move(snapshot), sourcePath};
}

Plugins::Manifest PluginManager::installedRevision(const QString &revision) const
{
    static const QRegularExpression name(QStringLiteral("\\Arevision-[A-Za-z0-9]{6}\\z"));
    const auto root = QDir(directory_).filePath(QStringLiteral("plugin-versions"));
    const auto path = QDir(root).filePath(revision);
    if (!name.match(revision).hasMatch() || !Plugins::within(directory_, root) ||
        !Plugins::within(root, path)) {
        Plugins::Manifest missing;
        missing.failure = QStringLiteral("已发布版本目录不可用");
        return missing;
    }
    return Plugins::Manifest::read(path);
}

bool PluginManager::canPublish() const
{
    return !writesBlocked_ && !quiescing_ && !stopped_ && !publication_ && !uninstallation_;
}

bool PluginManager::uninstall(const QString &key, bool removeData, UninstallCompletion completion, QString *error)
{
    if (!canPublish() || (workspace_ && (workspace_->busy() || workspace_->agentBusy())))
        return fail(error, QStringLiteral("当前无法卸载插件，请稍后重试"));
    const auto record = records_.value(key);
    if (!record)
        return fail(error, QStringLiteral("插件不存在"));
    if (record->state == QStringLiteral("启动中") || record->state == QStringLiteral("停止中"))
        return fail(error, QStringLiteral("插件正在启动或停止，请稍后重试"));
    auto transaction = std::make_unique<Uninstallation>();
    transaction->key = key;
    transaction->target = record;
    transaction->removeData = removeData;
    transaction->completion = std::move(completion);
    uninstallation_ = std::move(transaction);
    auto proceed = [this, key](bool allowed) {
        if (!uninstallation_ || uninstallation_->key != key)
            return;
        if (!allowed) {
            const auto transaction = std::move(uninstallation_);
            if (transaction->completion)
                transaction->completion(QStringLiteral("已取消卸载"));
            emit changed();
            return;
        }
        uninstallation_->prepared = true;
        const auto target = uninstallation_->target;
        uninstallation_->wasRunning = bool(target->runtime);
        if (target->runtime)
            stopRecord(target, false);
        else
            QTimer::singleShot(0, this, &PluginManager::finishUninstallation);
    };
    if (record->runtime && preparePluginStop && record->key == record->manifest.id)
        preparePluginStop(record->manifest.id, std::move(proceed));
    else
        proceed(true);
    emit changed();
    return true;
}

void PluginManager::finishUninstallation()
{
    if (!uninstallation_ || !uninstallation_->prepared || stopped_)
        return;
    const auto transaction = std::move(uninstallation_);
    if (writesBlocked_) {
        if (transaction->completion)
            transaction->completion(QStringLiteral("应用正在退出"));
        emit changed();
        return;
    }
    if (transaction->wasRunning)
        QMetaObject::invokeMethod(io_, [] {}, Qt::BlockingQueuedConnection);

    const auto record = transaction->target;
    const auto id = record->manifest.id;
    const bool isDuplicate = !id.isEmpty() && transaction->key.startsWith(id + QLatin1Char('@'));
    const QString configId = isDuplicate ? QString()
        : (Plugins::validId(transaction->key) ? transaction->key
                                             : (Plugins::validId(id) ? id : QString()));

    QString failure;
    if (isDuplicate && (record->source.isEmpty() ||
        QFileInfo(record->source).isSymLink() || QFileInfo(record->source).isJunction() ||
        QFileInfo(record->source).fileName() != transaction->key.mid(id.size() + 1) ||
        Plugins::Manifest::read(record->source).id != id)) {
        scan();
        emit changed();
        if (transaction->completion) transaction->completion(QStringLiteral("冲突插件的源目录已变化，请重新确认"));
        return;
    }
    if (!record->source.isEmpty()) {
        if (!removeManagedDirectory(pluginsDirectory(), record->source, QStringLiteral("插件目录"), &failure)) {
            scan();
            emit changed();
            if (transaction->completion)
                transaction->completion(failure);
            return;
        }
    }

    QStringList warnings;
    if (!configId.isEmpty()) {
        const auto previousPreference = ConfigManager::instance().config().pluginConfig.plugins.value(configId);
        auto candidate = ConfigManager::instance().config();
        bool configChanged = candidate.pluginConfig.plugins.remove(configId) > 0;
        for (auto it = candidate.courseBarConfig.components.begin(); it != candidate.courseBarConfig.components.end();) {
            if (it->type == CourseBarComponentType::Plugin &&
                it->typeId.startsWith(configId + QLatin1Char('/'))) {
                it = candidate.courseBarConfig.components.erase(it);
                configChanged = true;
            } else {
                ++it;
            }
        }
        QString configError;
        if (configChanged && !ConfigManager::instance().commit(candidate, &configError)) {
            records_.remove(transaction->key);
            scan();
            emit contributionsChanged();
            emit changed();
            if (transaction->completion)
                transaction->completion(QStringLiteral("插件目录已移除，但配置清理失败：") + configError);
            return;
        }

        const auto versionsRoot = QDir(directory_).filePath(QStringLiteral("plugin-versions"));
        if (QFileInfo::exists(versionsRoot) && Plugins::within(directory_, versionsRoot) &&
            !QFileInfo(versionsRoot).isSymLink() && !QFileInfo(versionsRoot).isJunction()) {
            QSet<QString> activeRevisions;
            const auto remaining = ConfigManager::instance().config().pluginConfig.plugins;
            for (auto it = remaining.cbegin(); it != remaining.cend(); ++it) {
                if (!it->activeRevision.isEmpty())
                    activeRevisions.insert(it->activeRevision);
            }
            static const QRegularExpression revisionName(QStringLiteral("\\Arevision-[A-Za-z0-9]{6}\\z"));
            if (!previousPreference.activeRevision.isEmpty() &&
                revisionName.match(previousPreference.activeRevision).hasMatch() &&
                !activeRevisions.contains(previousPreference.activeRevision)) {
                QString error;
                if (!removeManagedDirectory(versionsRoot, QDir(versionsRoot).filePath(previousPreference.activeRevision),
                                            QStringLiteral("已发布插件版本"), &error))
                    warnings.append(error);
            }
            for (const auto &entry : QDir(versionsRoot).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                if (!revisionName.match(entry.fileName()).hasMatch() || activeRevisions.contains(entry.fileName()) ||
                    entry.isSymLink() || entry.isJunction())
                    continue;
                if (Plugins::Manifest::read(entry.absoluteFilePath()).id == configId) {
                    QString error;
                    if (!removeManagedDirectory(versionsRoot, entry.absoluteFilePath(),
                                                QStringLiteral("旧发布插件版本"), &error))
                        warnings.append(error);
                }
            }
        }

        if (transaction->removeData) {
            const auto dataRoot = QDir(directory_).filePath(QStringLiteral("plugin-data"));
            if (QFileInfo::exists(dataRoot) && Plugins::within(directory_, dataRoot) &&
                !QFileInfo(dataRoot).isSymLink() && !QFileInfo(dataRoot).isJunction()) {
                QString error;
                if (!removeManagedDirectory(dataRoot, QDir(dataRoot).filePath(configId),
                                            QStringLiteral("插件私有数据"), &error))
                    warnings.append(error);
            }
            const auto historyRoot = QDir(directory_).filePath(QStringLiteral("plugin-history"));
            if (QFileInfo::exists(historyRoot) && Plugins::within(directory_, historyRoot) &&
                !QFileInfo(historyRoot).isSymLink() && !QFileInfo(historyRoot).isJunction()) {
                QString error;
                if (!removeManagedDirectory(historyRoot, QDir(historyRoot).filePath(configId),
                                            QStringLiteral("插件版本历史"), &error))
                    warnings.append(error);
            }
            const auto recoveryRoot = QDir(directory_).filePath(QStringLiteral("plugin-recovery"));
            const auto recoveryFile = QDir(recoveryRoot).filePath(configId + QStringLiteral(".json"));
            const QFileInfo recoveryInfo(recoveryFile);
            if ((recoveryInfo.exists() || recoveryInfo.isSymLink() || recoveryInfo.isJunction()) &&
                !recoveryInfo.isSymLink() && !recoveryInfo.isJunction() && recoveryInfo.isFile() &&
                Plugins::within(recoveryRoot, recoveryFile)) {
                if (!QFile::remove(recoveryFile))
                    warnings.append(QStringLiteral("无法删除插件恢复记录"));
            }
        }
    }

    records_.remove(transaction->key);
    scan();
    emit contributionsChanged();
    emit changed();
    if (transaction->completion)
        transaction->completion(warnings.join(QStringLiteral("；")));
}

bool PluginManager::pin(const std::shared_ptr<Record> &record, bool enable, QString *error, bool approve)
{
    auto candidate = ConfigManager::instance().config();
    auto &preference = candidate.pluginConfig.plugins[record->manifest.id];
    Package package;
    if (preference.activeRevision.isEmpty()) {
        package = stagePackage(record->manifest.directory, error);
        if (!package.directory) return false;
        if (package.manifest.id != record->manifest.id ||
            package.manifest.fingerprint != record->manifest.fingerprint)
            return fail(error, QStringLiteral("插件文件已变化，请重新扫描并审阅"));
        preference.activeRevision = QFileInfo(package.directory->path()).fileName();
        preference.sourceName = QFileInfo(record->source).fileName();
    }
    if (enable || approve) {
        if (enable) preference.enabled = true;
        preference.grantedPermissions = record->manifest.permissions;
        preference.approvedVersion = record->manifest.version;
        preference.fault.clear();
    }
    if (!package.directory && !enable && !approve) return true;
    if (!ConfigManager::instance().commit(candidate, error)) return false;
    if (package.directory) {
        package.directory->setAutoRemove(false);
        record->manifest = package.manifest;
    }
    return true;
}

bool PluginManager::publish(const Package &package, PublishMode mode, PublishCompletion completion, QString *error)
{
    return beginPublication(package, mode, std::move(completion), {}, error);
}

bool PluginManager::beginPublication(const Package &package, PublishMode mode, PublishCompletion completion,
                                     PrepareSource prepareSource, QString *error)
{
    if (!canPublish())
        return fail(error, QStringLiteral("当前无法发布插件，或已有发布任务"));
    if (!package.directory || !package.manifest.valid())
        return fail(error, QStringLiteral("插件包尚未通过校验"));
    const auto id = package.manifest.id;
    const auto source = QFileInfo(package.source);
    if (source.isSymLink() || source.isJunction() ||
        QFileInfo(source.absolutePath()) != QFileInfo(pluginsDirectory()) ||
        (source.exists() ? !source.isDir() || !Plugins::within(pluginsDirectory(), package.source) : !prepareSource))
        return fail(error, QStringLiteral("插件源包必须位于 plugins 的直接子目录"));
    for (const auto &record : records_)
        if (record->key != id && record->manifest.id == id)
            return fail(error, QStringLiteral("存在重复插件 ID，请重新扫描并处理冲突"));
    const auto previous = records_.value(id);
    if ((previous && (previous->key != id || previous->manifest.id != id ||
                      previous->state == QStringLiteral("停止中") || previous->state == QStringLiteral("启动中"))) ||
        (previous && !previous->source.isEmpty() && previous->source != package.source))
        return fail(error, QStringLiteral("插件 ID、来源或运行状态已变化"));
    auto transaction = std::make_unique<Publication>();
    transaction->package = package;
    transaction->previous = previous;
    transaction->completion = std::move(completion);
    transaction->prepareSource = std::move(prepareSource);
    transaction->mode = mode;
    transaction->candidate = std::make_shared<Record>();
    transaction->candidate->manifest = package.manifest;
    transaction->candidate->key = id;
    transaction->candidate->source = package.source;
    publication_ = std::move(transaction);
    auto proceed = [this, id](bool allowed) {
        if (!publication_ || publication_->candidate->manifest.id != id) return;
        if (!allowed) {
            const auto transaction=std::move(publication_);
            if(transaction->completion) transaction->completion(QStringLiteral("已取消重载"));
            emit changed(); return;
        }
        publication_->prepared=true;
        const auto previous=publication_->previous;
        publication_->wasRunning=previous && previous->state==QStringLiteral("运行中");
        if(previous && previous->runtime) stopRecord(previous,false);
        else QTimer::singleShot(0,this,&PluginManager::activatePublication);
    };
    if(previous && previous->runtime && preparePluginStop) preparePluginStop(id,std::move(proceed));
    else proceed(true);
    emit changed();
    return true;
}

void PluginManager::activatePublication()
{
    if (!publication_ || !publication_->prepared || stopped_) return;
    const auto record = publication_->candidate;
    if (writesBlocked_) {
        finishPublication(QStringLiteral("应用正在退出"));
        return;
    }
    const auto current = Plugins::Manifest::read(record->manifest.directory);
    if (!current.valid() || current.fingerprint != record->manifest.fingerprint) {
        finishPublication(QStringLiteral("已审阅的插件包发生变化，请重新审阅"));
        return;
    }
    records_[record->key] = record;
    startRecord(record);
    if (!record->runtime)
        finishPublication(record->failure.isEmpty() ? QStringLiteral("候选插件无法启动") : record->failure);
}

void PluginManager::finishPublication(const QString &error)
{
    if (!publication_ || stopped_) return;
    const auto record = publication_->candidate;
    if (error.isEmpty()) {
        const auto registrationError=record->registrationError();
        if(!registrationError.isEmpty()) { finishPublication(registrationError); return; }
        QString saveError;
        if (publication_->prepareSource && !publication_->prepareSource(&saveError)) {
            finishPublication(saveError.isEmpty() ? QStringLiteral("无法准备插件源文件") : saveError);
            return;
        }
        auto candidate = ConfigManager::instance().config();
        auto &preference = candidate.pluginConfig.plugins[record->key];
        const bool firstPublication = preference.activeRevision.isEmpty() && preference.approvedVersion.isEmpty();
        preference.activeRevision = QFileInfo(publication_->package.directory->path()).fileName();
        preference.sourceName = QFileInfo(record->source).fileName();
        if (firstPublication && publication_->mode == PublishMode::EnableOnFirstInstall)
            preference.enabled = true;
        preference.grantedPermissions = record->manifest.permissions;
        preference.approvedVersion = record->manifest.version;
        preference.fault.clear();
        if (!ConfigManager::instance().commit(candidate, &saveError)) {
            finishPublication(saveError);
            return;
        }
        publication_->package.directory->setAutoRemove(false);
        const auto transaction = std::move(publication_);
        if (preference.enabled) {
            record->state = QStringLiteral("运行中");
            publishUi(record);
            emit contributionsChanged();
        } else {
            stopRecord(record, false);
        }
        emit changed();
        if (transaction->completion) transaction->completion({});
        return;
    }
    if (record->runtime) {
        publication_->failure = error;
        stopRecord(record, false);
        return;
    }
    const auto transaction = std::move(publication_);
    if (transaction->previous) {
        records_[record->key] = transaction->previous;
        if (transaction->wasRunning && !writesBlocked_)
            startRecord(transaction->previous);
    } else {
        records_.remove(record->key);
    }
    emit changed();
    if (transaction->completion) transaction->completion(error);
}

