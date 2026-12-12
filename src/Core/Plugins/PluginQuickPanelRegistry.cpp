#include "PluginQuickPanelRegistry.h"
#include <QRegularExpression>
using namespace Qt::StringLiterals;

QString PluginQuickPanelRegistry::validate(const Plugins::Manifest &manifest, const QJsonObject &button)
{
    static const QRegularExpression pattern(u"\\A[a-zA-Z][a-zA-Z0-9_-]{0,63}\\z"_s);
    if (!pattern.match(button.value("id").toString()).hasMatch() ||
        button.value("name").toString().trimmed().isEmpty() || button.value("name").toString().size() > 128)
        return u"快捷按钮 ID 或名称无效"_s;
    for (auto it = button.begin(); it != button.end(); ++it)
    {
        if (QStringList{"name", "id", "type", "target", "tooltip", "icon"}.contains(it.key()))
        {
            if (!it->isString() || it->toString().size() > 512)
                return u"无效的按钮属性："_s + it.key();
        }
        else if (!QStringList{"enabled", "checked", "visible", "closePanelOnClick", "newInstance"}.contains(it.key()) ||
                 !it->isBool())
            return u"无效的按钮属性："_s + it.key();
    }
    const auto icon = button.value("icon").toString();
    if (button.contains("icon") && !Plugins::parseElaIconName(icon))
    {
        QString error;
        if (Plugins::resolvePackageIconImage(manifest.directory, icon, &error).isEmpty())
            return error;
    }
    const auto type = button.value("type").toString();
    if (type != "window" && button.contains("newInstance"))
        return u"仅窗口按钮支持 newInstance"_s;
    if (type == "callback" && !button.contains("target"))
        return {};
    if (type == "window" || type == "page")
        for (const auto &item : manifest.contributions.value(type + 's').toArray())
            if (item.toObject().value("id") == button.value("target"))
                return {};
    return u"快捷按钮类型或目标无效"_s;
}

void PluginQuickPanelRegistry::reset(const Plugins::Manifest &manifest)
{
    buttons_ = manifest.contributions.value("quickPanelButtons").toArray();
    pending_.clear();
    for (const auto &v : buttons_)
        if (v.toObject().value("type") == "callback")
            pending_.append(v.toObject().value("id").toString());
}
QString PluginQuickPanelRegistry::registrationError() const
{
    return pending_.isEmpty() ? QString() : u"未注册快捷按钮回调："_s + pending_.first();
}
QJsonObject PluginQuickPanelRegistry::find(const QString &id) const
{
    for (const auto &v : buttons_)
        if (v.toObject().value("id") == id)
            return v.toObject();
    return {};
}
QString PluginQuickPanelRegistry::change(const Plugins::Manifest &manifest, const QString &op, const QJsonObject &args)
{
    const auto id = args.value("id").toString();
    if (op == "registerButton")
        return pending_.removeOne(id) ? QString() : u"按钮回调未声明或已注册"_s;
    auto item = find(id);
    if (op == "addButton")
    {
        if (!item.isEmpty() || buttons_.size() >= 32)
            return u"按钮 ID 重复或超过 32 个"_s;
        item = args.value("button").toObject();
        if (item.value("id") != id || (item.value("type") == "callback") != args.value("handler").toBool())
            return u"按钮类型与回调不匹配"_s;
        const auto failure = validate(manifest, item);
        if (failure.isEmpty())
            buttons_.append(item);
        return failure;
    }
    if (item.isEmpty())
        return u"快捷按钮不存在"_s;
    if (pending_.contains(id))
        return u"请先注册快捷按钮的回调"_s;
    int index = 0;
    while (buttons_.at(index) != item)
        ++index;
    if (op == "removeButton")
    {
        buttons_.removeAt(index);
        return {};
    }
    const auto patch = args.value("properties").toObject();
    if (op != "updateButton" || patch.isEmpty() || patch.contains("id") || patch.contains("type"))
        return u"无效的按钮更新"_s;
    for (auto i = patch.begin(); i != patch.end(); ++i)
        item.insert(i.key(), i.value());
    const auto failure = validate(manifest, item);
    if (failure.isEmpty())
        buttons_[index] = item;
    return failure;
}
