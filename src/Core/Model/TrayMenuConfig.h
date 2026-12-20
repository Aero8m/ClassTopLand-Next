#ifndef CLASSTOPLAND_NEXT_TRAYMENUCONFIG_H
#define CLASSTOPLAND_NEXT_TRAYMENUCONFIG_H

#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

enum class TrayMenuDensity
{
    Normal,
    Compact
};

struct TrayMenuEntryConfig
{
    QString id;
    bool visible = true;

    bool operator==(const TrayMenuEntryConfig& other) const
    {
        return id == other.id && visible == other.visible;
    }
    bool operator!=(const TrayMenuEntryConfig& other) const { return !(*this == other); }
};

struct TrayMenuConfig
{
    static constexpr int MinColumns = 1;
    static constexpr int MaxColumns = 3;

    static inline const QString SectionShortcuts = QStringLiteral("shortcuts");
    static inline const QString SectionPlugins = QStringLiteral("plugins");
    static inline const QString SectionSchedule = QStringLiteral("schedule");

    static inline const QString ShortcutSettings = QStringLiteral("settings");
    static inline const QString ShortcutProfileEditor = QStringLiteral("profileEditor");
    static inline const QString ShortcutReschedule = QStringLiteral("reschedule");
    static inline const QString ShortcutSwap = QStringLiteral("swap");
    static inline const QString ShortcutPlugins = QStringLiteral("plugins");
    static inline const QString ShortcutAgent = QStringLiteral("agent");

    static QStringList knownSectionIds()
    {
        return {SectionShortcuts, SectionPlugins, SectionSchedule};
    }

    static QStringList knownShortcutIds()
    {
        return {ShortcutSettings, ShortcutProfileEditor, ShortcutReschedule,
                ShortcutSwap, ShortcutPlugins, ShortcutAgent};
    }

    static QList<TrayMenuEntryConfig> defaultSections()
    {
        QList<TrayMenuEntryConfig> result;
        for (const auto& id : knownSectionIds())
            result.append({id, true});
        return result;
    }

    static QList<TrayMenuEntryConfig> defaultShortcuts()
    {
        QList<TrayMenuEntryConfig> result;
        for (const auto& id : knownShortcutIds())
            result.append({id, true});
        return result;
    }

    // Keeps configured ordering while appending any missing known/runtime IDs as visible.
    // Unknown IDs (e.g. disabled or uninstalled plugin buttons) are preserved when keepUnknown is true.
    static QList<TrayMenuEntryConfig> normalizedEntries(const QList<TrayMenuEntryConfig>& configured,
                                                        const QStringList& knownIds,
                                                        bool keepUnknown = false)
    {
        const QSet<QString> known(knownIds.cbegin(), knownIds.cend());
        QSet<QString> seen;
        QList<TrayMenuEntryConfig> result;
        for (const auto& entry : configured) {
            if (entry.id.isEmpty() || seen.contains(entry.id)) continue;
            if (!keepUnknown && !known.contains(entry.id)) continue;
            seen.insert(entry.id);
            result.append(entry);
        }
        for (const auto& id : knownIds) {
            if (seen.contains(id)) continue;
            seen.insert(id);
            result.append({id, true});
        }
        return result;
    }

    int shortcutColumns = 2;
    TrayMenuDensity density = TrayMenuDensity::Normal;
    QList<TrayMenuEntryConfig> sections = defaultSections();
    QList<TrayMenuEntryConfig> shortcuts = defaultShortcuts();
    // Format: "<pluginId>/<buttonId>". Entries for inactive plugins are preserved.
    QList<TrayMenuEntryConfig> pluginButtons;

    bool operator==(const TrayMenuConfig& other) const
    {
        return shortcutColumns == other.shortcutColumns
            && density == other.density
            && sections == other.sections
            && shortcuts == other.shortcuts
            && pluginButtons == other.pluginButtons;
    }
    bool operator!=(const TrayMenuConfig& other) const { return !(*this == other); }
};

#endif // CLASSTOPLAND_NEXT_TRAYMENUCONFIG_H
