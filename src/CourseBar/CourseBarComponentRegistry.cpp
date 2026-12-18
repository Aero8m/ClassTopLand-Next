#include "CourseBarComponentRegistry.h"
#include "ICourseBarComponent.h"
#include "CourseBarItem.h"
#include "BuiltinComponents/Date/Date.h"
#include "BuiltinComponents/CourseView/CourseView.h"
#include "BuiltinComponents/Countdown/Countdown.h"
#include "BuiltinComponents/TextTip/TextTip.h"
#include "../Core/Plugins/PluginManager.h"
#include "../Ui/Plugins/PluginUiHost.h"
#include "../Ui/Plugins/PluginNativeView.h"
#include <QVBoxLayout>
#include <QLabel>
#include <QEvent>
#include <QScreen>

class ScriptCourseBarComponent final : public ICourseBarComponent
{
  public:
    ScriptCourseBarComponent(const CourseBarComponentConfig &config, PluginUiHost *ui, QWidget *parent)
        : ICourseBarComponent(parent), name_(config.typeId)
    {
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(0);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        view_ = ui->createComponent(config.typeId, config.instanceId, config.settings, this);
        if (!view_)
        {
            auto *label = new CourseBarItem(this);
            label->setText(QStringLiteral("插件不可用"));
            label->setToolTip(config.typeId);
            view_ = label;
        }
        layout->addWidget(view_);
        view_->installEventFilter(this);
        if(auto *native=qobject_cast<PluginNativeView *>(view_.data()))
            connect(native,&PluginNativeView::availabilityChanged,this,[this]{notifyPreferredSizeChanged();});
        updateMetrics();
    }
    QString getName() override
    {
        return name_;
    }
    QSize sizeHint() const override
    {
        return QSize(view_ ? qMax(0, view_->sizeHint().width()) : 0, metrics().height);
    }
    bool isAvailable() const override
    {
        const auto *view = qobject_cast<PluginNativeView *>(view_.data());
        return view_ && (!view || view->available());
    }

  protected:
    void updateMetrics() override
    {
        setFixedHeight(metrics().height);
        if (auto *native = qobject_cast<PluginNativeView *>(view_.data())) native->applyMetrics(metrics());
        else if (auto *item = qobject_cast<CourseBarItem *>(view_.data())) item->setMetrics(metrics());
    }
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (watched == view_ && (event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show ||
                                 event->type() == QEvent::Hide))
            notifyPreferredSizeChanged();
        return ICourseBarComponent::eventFilter(watched, event);
    }

  private:
    QString name_;
    QPointer<QWidget> view_;
};
CourseBarComponentRegistry::CourseBarComponentRegistry(PluginManager *manager, PluginUiHost *ui,
                                                       QObject *parent)
    : QObject(parent), manager_(manager), ui_(ui)
{
    // A preset-only plugin must not recreate live component views. A new runtime
    // generation, even with identical component IDs, still needs fresh views.
    auto generations = [manager] {
        QMap<QString, quint64> result;
        for (const auto& record : manager->records())
            if (record->state == QStringLiteral("运行中") && !record->components.isEmpty())
                result.insert(record->manifest.id, record->generation);
        return result;
    };
    connect(manager, &PluginManager::contributionsChanged, this,
            [this, generations, previous = generations()]() mutable {
        const auto current = generations();
        if (previous != current) {
            previous = current;
            emit changed();
        }
        emit presetsChanged();
    });
}
void CourseBarComponentRegistry::previewAppearance(QObject* editor, const CourseBarAppearanceConfig& appearance)
{
    if (previewOwner_ != editor) {
        disconnect(previewCleanup_);
        previewOwner_ = editor;
        previewCleanup_ = connect(editor, &QObject::destroyed, this, &CourseBarComponentRegistry::endAppearancePreview);
    }
    preview_ = appearance;
    emit appearancePreviewChanged();
}

void CourseBarComponentRegistry::endAppearancePreview(QObject* editor)
{
    if (previewOwner_ != editor) return;
    disconnect(previewCleanup_);
    previewOwner_ = nullptr;
    preview_.reset();
    emit appearancePreviewChanged();
}

QList<CourseBarPreset> CourseBarComponentRegistry::pluginPresets() const
{
    QList<CourseBarPreset> result;
    for (const auto& record : manager_->records()) {
        if (record->state != QStringLiteral("运行中")) continue;
        const auto& manifest = record->manifest;
        for (const auto& value : manifest.contributions.value("courseBarPresets").toArray()) {
            const auto entry = value.toObject();
            CourseBarPreset preset{manifest.id + '/' + entry.value("id").toString(),
                                   entry.value("name").toString(), {}, manifest.name};
            QString error;
            if (CourseBarAppearanceConfig::parse(entry.value("appearance"), preset.appearance, &error))
                result.append(preset);
            else qWarning() << preset.id << error;
        }
    }
    return result;
}

QMap<QString, QString> CourseBarComponentRegistry::types() const
{
    QMap<QString, QString> result{{QStringLiteral("builtin/date"), QStringLiteral("内置 · 日期")},
                                  {QStringLiteral("builtin/courseView"), QStringLiteral("内置 · 课程查看")},
                                  {QStringLiteral("builtin/countdown"), QStringLiteral("内置 · 倒计时")},
                                  {QStringLiteral("builtin/textTip"), QStringLiteral("内置 · 文本提示")}};
    const auto pluginTypes = manager_->componentTypes();
    for (auto it = pluginTypes.begin(); it != pluginTypes.end(); ++it)
        result.insert(it.key(), it.value());
    return result;
}
QString CourseBarComponentRegistry::typeId(const CourseBarComponentConfig &config)
{
    switch (config.type)
    {
    case CourseBarComponentType::Date:
        return QStringLiteral("builtin/date");
    case CourseBarComponentType::CourseView:
        return QStringLiteral("builtin/courseView");
    case CourseBarComponentType::Countdown:
        return QStringLiteral("builtin/countdown");
    case CourseBarComponentType::TextTip:
        return QStringLiteral("builtin/textTip");
    case CourseBarComponentType::Plugin:
        return config.typeId;
    }
    return {};
}
CourseBarComponentConfig CourseBarComponentRegistry::configuration(const QString &type)
{
    CourseBarComponentConfig config;
    config.typeId = type;
    if (type == QStringLiteral("builtin/date"))
        config.type = CourseBarComponentType::Date;
    else if (type == QStringLiteral("builtin/courseView"))
        config.type = CourseBarComponentType::CourseView;
    else if (type == QStringLiteral("builtin/countdown"))
        config.type = CourseBarComponentType::Countdown;
    else if (type == QStringLiteral("builtin/textTip"))
        config.type = CourseBarComponentType::TextTip;
    else
        config.type = CourseBarComponentType::Plugin;
    config.keepVisibleWhenCollapsed =
        CourseBarComponentConfig::defaultKeepVisibleWhenCollapsed(config.type);
    return config;
}
QString CourseBarComponentRegistry::name(const CourseBarComponentConfig &config) const
{
    return types().value(typeId(config), QStringLiteral("不可用插件 · ") + config.typeId);
}
QString CourseBarComponentRegistry::previewText(const CourseBarComponentConfig &config) const
{
    const auto parts = config.typeId.split('/');
    if (parts.size() != 2)
        return QStringLiteral("插件不可用");
    const auto definition = manager_->definition(parts[0], QStringLiteral("component"), parts[1]);
    return definition.value(QStringLiteral("previewText"))
        .toString(definition.isEmpty() ? QStringLiteral("插件不可用") : QStringLiteral("静态预览"))
        .left(160);
}
ICourseBarComponent *CourseBarComponentRegistry::create(const CourseBarComponentConfig &config,
                                                        CourseRefreshService *courses, QWidget *parent) const
{
    switch (config.type)
    {
    case CourseBarComponentType::Date:
        return new Date(parent);
    case CourseBarComponentType::CourseView:
        return courses ? new CourseView(courses, parent) : new CourseView(parent);
    case CourseBarComponentType::Countdown:
        return courses ? new Countdown(courses, parent) : new Countdown(parent);
    case CourseBarComponentType::TextTip:
    {
        auto *tip = new TextTip(parent);
        tip->setText(config.text);
        return tip;
    }
    case CourseBarComponentType::Plugin:
    {
        return new ScriptCourseBarComponent(config, ui_, parent);
    }
    }
    return nullptr;
}
void CourseBarComponentRegistry::openSettings(const QString &instance, QWidget *parent)
{
    ui_->openComponent(instance, parent);
}
void CourseBarComponentRegistry::prepareRemoval(const QStringList &instances, std::function<void(bool)> completion)
{
    ui_->prepareComponents(instances, std::move(completion));
}
