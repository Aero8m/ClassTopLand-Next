#include "Automation.h"
#include <QDate>
#include <algorithm>

namespace Automation
{
const QList<Option>& events()
{
    static const QList<Option> list{{"schedule", "课表或固定时刻", {}},
                                    {"date", "指定日期", {"日期 yyyy-MM-dd"}},
                                    {"interval", "周期触发", {"间隔（秒）"}},
                                    {"first", "首节课开始", {}},
                                    {"last", "末节课结束", {}},
                                    {"break", "进入课间", {}},
                                    {"start", "应用启动", {}},
                                    {"exit", "应用退出", {}},
                                    {"switch", "切换到此档案", {}},
                                    {"lock", "锁屏", {}},
                                    {"unlock", "解锁", {}},
                                    {"sleep", "系统休眠", {}},
                                    {"wake", "系统唤醒", {}},
                                    {"opened", "程序启动", {"程序名（含 .exe）"}},
                                    {"closed", "程序退出", {"程序名（含 .exe）"}},
                                    {"fullscreen", "进入全屏", {"程序名（含 .exe）"}},
                                    {"manual", "手动触发", {"全局快捷键（可选，如 Ctrl+Alt+M）"}}};
    return list;
}
const QList<Option>& actions()
{
    static const QList<Option> list{{"notify", "发送提醒", {"正文", "标题（可选）", "显示秒数（默认 5）"}},
                                    {"cmd", "CMD", {"命令"}},
                                    {"powershell", "PowerShell", {"命令"}},
                                    {"launch", "启动程序", {"程序路径", "参数", "工作目录"}},
                                    {"open", "打开文件或网址", {"路径或网址"}},
                                    {"beep", "播放系统铃声", {}},
                                    {"audio", "播放音频", {"音频文件"}},
                                    {"speech", "语音播报", {"播报文本"}},
                                    {"volume", "系统音量", {"音量 0～100"}},
                                    {"mute", "静音", {}},
                                    {"unmute", "取消静音", {}},
                                    {"lock", "锁定电脑", {}},
                                    {"shutdown", "关机", {}},
                                    {"restart", "重启电脑", {}},
                                    {"show", "显示窗口", {"程序名（含 .exe）"}},
                                    {"hide", "隐藏窗口", {"程序名（含 .exe）"}},
                                    {"minimize", "最小化窗口", {"程序名（含 .exe）"}},
                                    {"close", "关闭窗口", {"程序名（含 .exe）"}},
                                    {"barOn", "显示课程条", {}},
                                    {"barOff", "隐藏课程条", {}},
                                    {"timerOn", "显示桌面倒计时", {}},
                                    {"timerOff", "隐藏桌面倒计时", {}},
                                    {"switch", "切换档案", {"档案 ID"}},
                                    {"get", "HTTP GET", {"网址", "请求头（JSON 对象）"}},
                                    {"post", "HTTP POST", {"网址", "请求头（JSON 对象）", "请求体"}},
                                    {"set", "设置变量", {"变量名", "值（可用 {结果}）"}},
                                    {"wait", "等待", {"秒数"}},
                                    {"if", "条件分支", {}},
                                    {"loop", "重复执行", {"次数（1～100）"}},
                                    {"stop", "结束流程", {}}};
    return list;
}
const QList<Option>& conditions()
{
    static const QList<Option> list{{"all", "全部满足 AND", {}},
                                    {"any", "任一满足 OR", {}},
                                    {"not", "取反 NOT", {}},
                                    {"科目", "科目", {"比较值"}},
                                    {"节次", "节次", {"比较值"}},
                                    {"星期", "来源星期", {"星期（1～7）"}},
                                    {"日期", "日期", {"日期 yyyy-MM-dd"}},
                                    {"时间", "时间", {"时间 HH:mm:ss"}},
                                    {"成功", "上一步成功", {"1 成功 / 0 失败"}},
                                    {"结果", "上一步结果", {"比较值"}},
                                    {"code", "退出码或 HTTP 状态码", {"比较值"}},
                                    {"var", "变量", {"比较值", "变量名"}}};
    return list;
}
QString label(const QList<Option>& options, const QString& id)
{
    for (const auto& option : options)
        if (option.id == id) return option.label;
    return id;
}
QJsonObject flow(const ReminderRule& rule)
{
    if (!rule.automation.isEmpty()) return rule.automation;
    return {{"version", 1},
            {"legacy", true},
            {"event", "schedule"},
            {"steps", QJsonArray{QJsonObject{{"type", "notify"}, {"a", rule.text}}}}};
}

static bool known(const QList<Option>& options, const QString& id)
{
    return std::any_of(options.begin(), options.end(), [&](const Option& o) { return o.id == id; });
}
static bool validNodes(const QJsonValue& value, bool test, int depth, int& remaining)
{
    if (!value.isArray() || depth > 12) return false;
    for (const auto& v : value.toArray()) {
        const auto n = v.toObject();
        const auto t = n.value("type").toString();
        const auto a = n.value("a").toString();
        if (--remaining < 0 || (!known(test ? conditions() : actions(), t) && t != "plugin")) return false;
        for (const auto& key : {"a", "b", "c", "op", "save"})
            if (n.contains(key) && !n.value(key).isString()) return false;
        if (t == "plugin" && (n.value("plugin").toString().isEmpty() || n.value("id").toString().isEmpty() ||
                              !n.value("args").isObject()))
            return false;
        if (t == "if" || t == "all" || t == "any" || t == "not") {
            if (n.value("tests").toArray().isEmpty() || !validNodes(n.value("tests"), true, depth + 1, remaining))
                return false;
        }
        if (test && n.contains("op") &&
            !QStringList{"==", "!=", ">", ">=", "<", "<=", "contains"}.contains(n.value("op").toString()))
            return false;
        if (t == "var" && n.value("b").toString().trimmed().isEmpty()) return false;
        if (t == "loop" && (a.toInt() < 1 || a.toInt() > 100)) return false;
        if (t == "wait" && (a.toInt() < 1 || a.toInt() > 86400)) return false;
        if (t == "if" || t == "loop") {
            if (!validNodes(n.value("steps"), false, depth + 1, remaining)) return false;
            if (t == "if" && !validNodes(n.value("else"), false, depth + 1, remaining)) return false;
        }
        if (t == "notify" && (a.trimmed().isEmpty() ||
                              (!n.value("c").toString().isEmpty() &&
                               (n.value("c").toString().toInt() < 1 || n.value("c").toString().toInt() > 3600))))
            return false;
        if (!test)
            for (const auto& o : actions())
                if (o.id == t && !o.fields.isEmpty() && a.trimmed().isEmpty()) return false;
    }
    return true;
}
bool validate(const QJsonObject& f, QString* error)
{
    const auto event = f.value("event").toString();
    const auto arg = f.value("a").toString();
    int remaining = 512;
    bool valid = f.value("version").toInt() == 1 && (known(events(), event) || event == "plugin") &&
                 !f.value("steps").toArray().isEmpty() && validNodes(f.value("steps"), false, 0, remaining);
    if (f.contains("a") && !f.value("a").isString()) valid = false;
    if (event == "date") valid &= QDate::fromString(arg, Qt::ISODate).isValid();
    if (event == "interval") valid &= arg.toInt() > 0 && arg.toInt() <= 86400;
    if (event == "opened" || event == "closed" || event == "fullscreen") valid &= !arg.trimmed().isEmpty();
    if (event == "plugin")
        valid &= !f.value("plugin").toString().isEmpty() && !f.value("id").toString().isEmpty() &&
                 f.value("args").isObject();
    if (f.value("legacy").toBool()) {
        const auto steps = f.value("steps").toArray();
        valid &=
            event == "schedule" && steps.size() == 1 && steps.first().toObject().value("type").toString() == "notify";
    }
    if (!valid && error)
        *error =
            QStringLiteral("请检查触发参数、动作必填项、分支条件及数值范围。至少需要一个动作，最多 512 项、12 层。");
    return valid;
}
void rename(QJsonObject& f, const QHash<QString, QString>& names)
{
    const auto name = f.value("a").toString();
    if (f.value("type") == QStringLiteral("科目") && names.contains(name)) f.insert("a", names.value(name));
    for (auto key : {"steps", "else", "tests"}) {
        if (!f.contains(key)) continue;
        QJsonArray result;
        for (const auto& item : f.value(key).toArray()) {
            auto child = item.toObject();
            rename(child, names);
            result.append(child);
        }
        f.insert(key, result);
    }
}
} // namespace Automation
