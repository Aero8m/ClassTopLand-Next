#pragma once
#include <QObject>
#include <QMap>
#include <functional>
#include <optional>
#include "../Core/Model/CourseBarConfig.h"
class PluginManager;
class PluginUiHost;
class ICourseBarComponent;
class CourseRefreshService;
class QWidget;
class CourseBarComponentRegistry final : public QObject
{
    Q_OBJECT
  public:
    CourseBarComponentRegistry(PluginManager *manager, PluginUiHost *ui, QObject *parent = nullptr);
    QMap<QString, QString> types() const;
    QList<CourseBarPreset> pluginPresets() const;
    void previewAppearance(QObject* editor, const CourseBarAppearanceConfig& appearance);
    void endAppearancePreview(QObject* editor);
    const CourseBarAppearanceConfig& displayAppearance(const CourseBarAppearanceConfig& saved) const
    {
        return preview_ ? *preview_ : saved;
    }
    QString name(const CourseBarComponentConfig &config) const;
    QString previewText(const CourseBarComponentConfig &config) const;
    static QString typeId(const CourseBarComponentConfig &config);
    static CourseBarComponentConfig configuration(const QString &typeId);
    ICourseBarComponent *create(const CourseBarComponentConfig &config, CourseRefreshService *courses,
                                QWidget *parent) const;
    void openSettings(const QString &instance, QWidget *parent);
    void prepareRemoval(const QStringList &instances, std::function<void(bool)> completion);
  signals:
    void changed();
    void presetsChanged();
    void appearancePreviewChanged();

  private:
    QObject* previewOwner_ = nullptr;
    QMetaObject::Connection previewCleanup_;
    std::optional<CourseBarAppearanceConfig> preview_;
    PluginManager *manager_;
    PluginUiHost *ui_;
};
