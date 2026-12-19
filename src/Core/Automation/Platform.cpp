#include "Platform.h"
#include "AutomationService.h"
#include <QWidget>
#include <QKeySequence>
#include <QProcess>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <tlhelp32.h>
#include <wtsapi32.h>
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

namespace
{
using Microsoft::WRL::ComPtr;

bool audioLevel(const QString& type, const QString& arg)
{
    ComPtr<IMMDeviceEnumerator> enumerator;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> audio;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&enumerator))) ||
        FAILED(enumerator->GetDefaultAudioEndpoint(eRender, eMultimedia, &device)) ||
        FAILED(device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr,
                                reinterpret_cast<void**>(audio.GetAddressOf()))))
        return false;
    if (type != "volume") return SUCCEEDED(audio->SetMute(type == "mute", nullptr));
    bool ok;
    const int level = arg.toInt(&ok);
    return ok && level >= 0 && level <= 100 && SUCCEEDED(audio->SetMasterVolumeLevelScalar(level / 100.f, nullptr));
}

QHash<DWORD, QString> names()
{
    QHash<DWORD, QString> result;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return result;
    PROCESSENTRY32W p{};
    p.dwSize = sizeof(p);
    if (Process32FirstW(snapshot, &p)) {
        do {
            result.insert(p.th32ProcessID, QString::fromWCharArray(p.szExeFile).toLower());
        } while (Process32NextW(snapshot, &p));
    }
    CloseHandle(snapshot);
    return result;
}
} // namespace
#endif

Automation::Processes Automation::processes()
{
    Processes snapshot;
#ifdef Q_OS_WIN
    const auto list = names();
    snapshot.valid = !list.isEmpty();
    for (const auto& name : list)
        snapshot.running.insert(name);
    const auto hwnd = GetForegroundWindow();
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    RECT r{};
    if (hwnd && IsWindowVisible(hwnd) && GetWindowRect(hwnd, &r) &&
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &m) && r.left <= m.rcMonitor.left &&
        r.top <= m.rcMonitor.top && r.right >= m.rcMonitor.right && r.bottom >= m.rcMonitor.bottom &&
        !(GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION)) {
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        snapshot.fullscreen.insert(list.value(pid));
    }
#endif
    return snapshot;
}

bool Automation::systemAction(const QString& type, const QString& argument)
{
#ifdef Q_OS_WIN
    if (type == "lock") return LockWorkStation();
    if (type == "beep") return MessageBeep(MB_OK);
    if (type == "volume" || type == "mute" || type == "unmute") return audioLevel(type, argument);
    if (type == "shutdown" || type == "restart") {
        wchar_t dir[MAX_PATH]{};
        if (!GetSystemDirectoryW(dir, MAX_PATH)) return false;
        return QProcess::startDetached(QString::fromWCharArray(dir) + "/shutdown.exe",
                                       {type == "shutdown" ? "/s" : "/r", "/t", "0"});
    }
    struct Target {
        QHash<DWORD, QString> list;
        QString name, op;
        bool found;
    } target{names(), argument.toLower(), type, false};
    EnumWindows(
        [](HWND h, LPARAM data) -> BOOL {
            auto& t = *reinterpret_cast<Target*>(data);
            DWORD pid = 0;
            GetWindowThreadProcessId(h, &pid);
            if (pid == GetCurrentProcessId() || t.name.isEmpty() || t.list.value(pid) != t.name ||
                GetWindow(h, GW_OWNER) || (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
                return TRUE;
            if (t.op == "close")
                t.found |= !!PostMessageW(h, WM_CLOSE, 0, 0);
            else if (t.op == "hide" || t.op == "show" || t.op == "minimize")
                t.found |= !!ShowWindowAsync(h, t.op == "hide" ? SW_HIDE : t.op == "show" ? SW_RESTORE : SW_MINIMIZE);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&target));
    return target.found;
#else
    return false;
#endif
}

void AutomationService::shortcuts(bool install)
{
#ifdef Q_OS_WIN
    for (int id : shortcuts_.keys())
        UnregisterHotKey(nullptr, id);
    shortcuts_.clear();
    if (!install) return;
    int id = 0x5200;
    for (const auto& rule : rules_) {
        auto f = Automation::flow(rule);
        if (!rule.enabled || f.value("event") != QStringLiteral("manual") || f.value("a").toString().isEmpty())
            continue;
        const auto seq = QKeySequence::fromString(f.value("a").toString(), QKeySequence::PortableText);
        if (seq.isEmpty()) {
            report(rule.name + tr("：快捷键无效"));
            continue;
        }
        const auto key = seq[0].key();
        const auto mods = seq[0].keyboardModifiers();
        UINT flags = MOD_NOREPEAT;
        if (mods & Qt::ControlModifier) flags |= MOD_CONTROL;
        if (mods & Qt::ShiftModifier) flags |= MOD_SHIFT;
        if (mods & Qt::AltModifier) flags |= MOD_ALT;
        if (mods & Qt::MetaModifier) flags |= MOD_WIN;
        const int vk = key >= Qt::Key_F1 && key <= Qt::Key_F24 ? VK_F1 + key - Qt::Key_F1
                       : ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9)) ? int(key)
                                                                                                            : 0;
        if (seq.count() == 1 && vk && RegisterHotKey(nullptr, ++id, flags, vk))
            shortcuts_.insert(id, rule.id);
        else
            report(rule.name + tr("：快捷键无效或已被占用"));
    }
#endif
}

bool AutomationService::nativeEventFilter(const QByteArray&, void* message, qintptr*)
{
#ifdef Q_OS_WIN
    const auto* msg = static_cast<MSG*>(message);
    if (exiting_) return false;
    if (msg->message == WM_HOTKEY && shortcuts_.contains(int(msg->wParam))) {
        manual(shortcuts_.value(int(msg->wParam)));
        return true;
    }
    if (msg->message != WM_WTSSESSION_CHANGE && msg->message != WM_POWERBROADCAST) return false;
    if (msg->hwnd != reinterpret_cast<HWND>(window_->winId())) return false;
    if (msg->message == WM_WTSSESSION_CHANGE) {
        if (msg->wParam == WTS_SESSION_LOCK) eventRules("lock");
        if (msg->wParam == WTS_SESSION_UNLOCK) eventRules("unlock");
    }
    if (msg->message == WM_POWERBROADCAST) {
        if (msg->wParam == PBT_APMSUSPEND && !asleep_) {
            cancel();
            asleep_ = true;
            eventRules("sleep");
        } else if (asleep_ && (msg->wParam == PBT_APMRESUMEAUTOMATIC || msg->wParam == PBT_APMRESUMESUSPEND)) {
            cancel();
            asleep_ = false;
            eventRules("wake");
        }
    }
#endif
    return false;
}
