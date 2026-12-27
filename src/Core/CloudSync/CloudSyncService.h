#pragma once

#include "CloudApi.h"
#include "CloudRemoteReminder.h"
#include "CloudStateStore.h"
#include "CloudTypes.h"

#include <QHash>
#include <QJsonArray>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>

#include <array>
#include <functional>
#include <memory>

class QTimer;
class CloudScreen;
class CloudScheduledProfiles;
class UpdateService;
class CurlTransfer;
class PluginManager;
class AutomationService;

// Device side of the CTX centralized control protocol.
//
// Responsibilities are intentionally UI-free: pairing, the 20-30s poll loop,
// independent channel application, atomic state journalling and receipts. The
// settings page and AppComposer observe it through signals and snapshot().
class CloudSyncService final : public QObject
{
    Q_OBJECT
public:
    explicit CloudSyncService(const QString& dataDirectory, QObject* parent = nullptr);
    ~CloudSyncService() override;

    // Used to report blocked/local_edit only when the cloud profile is the
    // profile currently being edited.
    void setProfileEditorDirty(std::function<bool()> dirty) { profileEditorDirty_ = std::move(dirty); }
    void setReminderEditorDirty(std::function<bool()> dirty) { reminderEditorDirty_ = std::move(dirty); }
    void setWindowRulesReload(std::function<bool(QString*)> reload) { windowRulesReload_ = std::move(reload); }
    void setAutomation(AutomationService* service) { automation_ = service; }
    void setPluginTelemetry(std::function<QJsonArray()> read) { pluginTelemetry_ = std::move(read); }
    void setManagedRestart(std::function<QString(const QString&)> restart) { managedRestart_ = std::move(restart); }
    void setPowerOperationGuard(std::function<QString()> guard) { powerOperationGuard_ = std::move(guard); }
    void setUpdateService(UpdateService* updater, std::function<QString()> guard);
    void setPluginManager(PluginManager* plugins);
    void setScheduledProfiles(CloudScheduledProfiles* scheduled);
    bool setPluginInstallAllowed(bool allowed, QString* error = nullptr);
    bool recordUpdateHandoff(const QString& installerPath, QString* error);
    void reportRemoteReminderResult(const QString& deliveryId, const QString& status, const QString& reason = {});

    // Loads the private state, takes the single-instance lock and schedules the
    // first sync. Configuration errors never abort application startup.
    bool start(QString* error = nullptr);
    void stop();
    bool started() const { return started_; }

    Cloud::Snapshot snapshot() const;
    bool busy() const { return inFlight_ || pairing_; }

    using PairCompletion = std::function<void(bool, const QString&)>;
    void pair(const QString& code, PairCompletion completion = {});
    void syncNow();
    bool setEnabled(bool enabled, QString* error = nullptr);
    bool setOrigin(const QString& origin, QString* error = nullptr);
    bool unbind(QString* error = nullptr);
    quint64 settingsRevision() const { return settingsRevision_; }
    // Explicit recovery for a damaged state file; the old file is preserved.
    bool resetState(QString* error = nullptr);

signals:
    void stateChanged();
    void pairingFinished(bool ok, const QString& message);
    void syncFinished(bool ok, const QString& message);
    void displayConfigApplied();
    // Emitted when the managed cloud profile file changed without becoming the
    // current profile, so profile lists can be refreshed.
    void cloudProfileUpdated();
    void cloudProfileSwitchRequested(const QString& profileId);
    void managedNotification(const QString& message);
    void remoteReminderReceived(const RemoteReminderPayload& payload);

private:
    using Step = std::function<void()>;

    void scheduleNext(int milliseconds);
    void tick();
    void beginCycle(bool manual);
    void finishCycle(quint64 token, const QString& error, int nextDelayMs, const QString& diagnostic = {});
    void setStatus(Cloud::Status status);
    void report(const QString& message, const QString& detail = {});

    void resumeJournals(quint64 token, Step done);
    void flushReceipts(quint64 token, Step done);
    void doSync(quint64 token);
    void pollOperation(quint64 token);
    bool recoverOperation(QString* error);
    void executeOperation(quint64 token, const QJsonObject& task);
    void sendOperationResult(quint64 token, const QString& id, const QString& status,
                             const QString& reason, const QString& bootId = {});
    bool updateSupported() const;
    void executeUpdate(quint64 token, const QString& id);
    void updateChanged();
    bool recoverUpdate();
    bool saveUpdateJournal(const QJsonObject& journal, QString* error = nullptr);
    bool finishUpdate(const QString& status, const QString& reason = {}, int targetBuild = 0);
    bool flushUpdateReceipt(quint64 token);
    bool pluginInstallAllowed(const QString& grant) const;
    void executePluginInstall(quint64 token, const QString& id, const QJsonObject& task);
    bool recoverPluginInstall(quint64 token);
    void processNextChannel(quint64 token, int index,
                            const std::array<Cloud::Target, 2>& targets, Step done);
    void processChannel(quint64 token, const Cloud::Target& target, Step done);
    void startApply(quint64 token, const Cloud::Target& target, int attempt, Step done);
    void downloadTarget(quint64 token, const Cloud::Target& target, int attempt, Step done);
    void applyContent(quint64 token, const Cloud::Target& target, int attempt,
                      const QByteArray& contents, Step done);
    void failChannel(quint64 token, const Cloud::Target& target, int attempt,
                     const QString& result, const QString& reason, Step done, const QString& diagnostic = {});
    void completeChannel(quint64 token, const Cloud::Target& target, int attempt,
                         const QString& result, const QString& reason, bool applied, Step done);

    bool persist(const Cloud::State& state, QString* error);
    void finishPairing(bool ok, const QString& message);
    void handleUnauthorized();
    QJsonObject appliedBody() const;
    QJsonObject syncBody() const;
    QJsonObject receiptBody(const Cloud::Target& target, int attempt, const QString& result,
                            const QString& reason) const;
    QByteArray bearer() const;
    bool isCurrentCloudProfile() const;
    bool ensureCloudProfile(QString* error);
    void refreshCloudProfileInfo();
    Cloud::Target parseTarget(const QJsonObject& channels, const QString& kind) const;
    int retryDelay(const CloudApi::Reply& reply, int fallback) const;

    CloudStateStore store_;
    CloudApi* api_;
    std::unique_ptr<CloudScreen> screen_;
    std::unique_ptr<CloudRemoteReminder> remoteReminder_;
    QPointer<CloudScheduledProfiles> scheduledProfiles_;
    QTimer* timer_ = nullptr;
    Cloud::State state_;
    Cloud::Status status_ = Cloud::Status::Unbound;
    QString statusError_;
    PairCompletion pairingCompletion_;
    quint64 settingsRevision_ = 0;
    std::function<bool()> profileEditorDirty_;
    std::function<bool()> reminderEditorDirty_;
    std::function<bool(QString*)> windowRulesReload_;
    std::function<QJsonArray()> pluginTelemetry_;
    std::function<QString(const QString&)> managedRestart_;
    std::function<QString()> powerOperationGuard_;
    QPointer<UpdateService> updater_;
    QPointer<PluginManager> plugins_;
    std::unique_ptr<CurlTransfer> pluginDownload_;
    std::function<QString()> updateGuard_;
    const QString updateInstanceId_;
    quint64 pluginInstallEpoch_ = 0;
    bool started_ = false;
    bool inFlight_ = false;
    bool pairing_ = false;
    bool manual_ = false;
    bool lockHeld_ = false;
    bool managedRestartAccepted_ = false;
    bool qtPowerEnabled_ = false;
    bool qtScreenSnapshotsEnabled_ = false;
    bool qtUpdateEnabled_ = false;
    bool qtPluginInstallEnabled_ = false;
    bool qtRemoteRemindersEnabled_ = false;
    bool qtScheduledProfilesEnabled_ = false;
    bool bootProbeStarted_ = false;
    QString powerBootId_;
    AutomationService* automation_ = nullptr;
    QString ruleSession_;
    quint64 receiptEpoch_ = 0;
    void postRuleResult(quint64 epoch, const QUrl& url, const QByteArray& credential,
                        const QJsonObject& result, int retries);
    qint64 lastRulePoll_ = 0;
    quint64 cycleToken_ = 0;
    int backoffMs_ = 10000;
    int pendingSyncAfterMs_ = 25000;
    QHash<QString, QDateTime> retryAfter_;
    QHash<QString, QString> blockSignature_;
    QString cloudProfileName_;
    bool cloudProfileExists_ = false;
};
