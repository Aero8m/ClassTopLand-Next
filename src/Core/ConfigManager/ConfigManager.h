#ifndef CLASSTOPLAND_NEXT_CONFIGMANAGER_H
#define CLASSTOPLAND_NEXT_CONFIGMANAGER_H

#include "../Model/Config.h"
#include <QObject>

class ConfigManager final : public QObject
{
    Q_OBJECT
public:
    static ConfigManager& instance();

    ConfigManager(const ConfigManager&) = delete;
    ConfigManager& operator=(const ConfigManager&) = delete;

    Config& config() noexcept { return config_; }
    const Config& config() const noexcept { return config_; }
    const QString& filePath() const noexcept { return filePath_; }

    // A missing file means a new, default config. A malformed file is an error.
    // Missing settings sections use the defaults from the model (including empty window rules).
    // The supplied path is retained only when loading succeeds.
    enum class LoadDiagnostics { Enabled, Deferred };
    bool load(const QString& filePath, QString* error = nullptr, LoadDiagnostics diagnostics = LoadDiagnostics::Enabled);
    bool save(QString* error = nullptr) const;
    bool commit(const Config& candidate, QString* error = nullptr);
    // Validate a candidate without writing it, so callers that apply external
    // content can distinguish validation failures from save failures.
    static bool validateCandidate(const Config& candidate, QString* error = nullptr);
    static QJsonObject encode(const Config& config);
    static bool decode(const QJsonObject& document, Config& config, QString* error = nullptr);
    quint64 revision() const { return revision_; }
signals:
    void committed(quint64 revision);
    void courseBarChanged();
    void courseBarAppearanceChanged();
    void trayMenuChanged();

private:
    ConfigManager() = default;
    bool writeConfig(const Config& candidate, QString* error, LoadDiagnostics diagnostics = LoadDiagnostics::Enabled) const;

    Config config_{};
    QString filePath_;
    quint64 revision_ = 0;
};

#endif // CLASSTOPLAND_NEXT_CONFIGMANAGER_H
