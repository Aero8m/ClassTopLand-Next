#include "UpdatePlatform.h"
#include "UpdateWindows.h"
#include "../../Core/Update/UpdateService.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QSaveFile>
#include <vector>

namespace {
Q_LOGGING_CATEGORY(lcUpdatePlatform, "ctx.update")

bool extractLauncher(const QString& path)
{
    const auto resource = FindResource(nullptr, TEXT("CTL_UPDATE_LAUNCHER"), RT_RCDATA);
    if (!resource) return false;
    const auto size = SizeofResource(nullptr, resource);
    const auto loaded = LoadResource(nullptr, resource);
    const auto bytes = loaded ? static_cast<const char*>(LockResource(loaded)) : nullptr;
    if (!bytes || !size) return false;

    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes, size) == size && file.commit();
}

QString winError(const QString& message, DWORD code)
{
    return message + QStringLiteral(" (Windows %1)").arg(code);
}
}

bool UpdatePlatform::supported()
{
#if defined(_M_X64) || defined(__x86_64__)
    return true;
#else
    return false;
#endif
}

std::optional<QString> UpdatePlatform::otherInstalledCommit()
{
    using namespace UpdateWindows;
    const auto directory = registeredDirectory();
    if (directory.empty()) return std::nullopt;

    const QDir installedDirectory(QString::fromStdWString(directory));
    const QFileInfo installed(installedDirectory.filePath(QString::fromWCharArray(AppName)));
    if (!installed.isFile()) return std::nullopt;
    const auto installedPath = installed.canonicalFilePath();
    const auto currentPath = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    if (!installedPath.isEmpty() && installedPath.compare(currentPath, Qt::CaseInsensitive) == 0)
        return std::nullopt;
    return QString::fromStdWString(registrationValue(L"DisplayVersion")).toLower();
}

bool UpdatePlatform::installationBusy()
{
    using namespace UpdateWindows;
    Handle gate(OpenEventW(SYNCHRONIZE, FALSE, GateName));
    return gate || GetLastError() == ERROR_ACCESS_DENIED;
}

QString UpdatePlatform::installationError(const QString& stageName)
{
    const auto unknown = QCoreApplication::translate("UpdatePlatform", "客户端重新启动后未达到目标 Build。");
    static const QRegularExpression stagePattern(QStringLiteral("\\AClassTopLand-Next-update-[A-Za-z0-9]{6}\\z"));
    if (!stagePattern.match(stageName).hasMatch()) return unknown;
    const QFileInfo stage(QDir::temp().filePath(stageName));
    if (!stage.isDir() || stage.isSymLink() || stage.isJunction()) return unknown;
    const QFileInfo marker(QDir(stage.filePath()).filePath(QString::fromWCharArray(UpdateWindows::Completed)));
    if (!marker.isFile() || marker.isSymLink() || marker.size() != sizeof(DWORD)) return unknown;
    QFile file(marker.filePath());
    DWORD result = 0;
    if (!file.open(QIODevice::ReadOnly)
        || file.read(reinterpret_cast<char*>(&result), sizeof(result)) != sizeof(result)) return unknown;
    if (result == ERROR_CANCELLED)
        return QCoreApplication::translate("UpdatePlatform", "Windows 安装授权已取消。");
    if (result == ERROR_SUCCESS_REBOOT_REQUIRED || result == 8)
        return QCoreApplication::translate("UpdatePlatform", "安装需要重新启动 Windows。");
    if (result != ERROR_SUCCESS)
        return QCoreApplication::translate("UpdatePlatform", "安装程序失败（Windows %1）。").arg(result);
    return unknown;
}

void UpdatePlatform::cleanCompleted()
{
    QDir temp = QDir::temp();
    const auto jobs = temp.entryInfoList({QStringLiteral("ClassTopLand-Next-update-*")}, QDir::Dirs | QDir::NoSymLinks);
    for (const auto& job : jobs) {
        if (job.isSymLink() || job.isJunction()) continue;
        const QDir directory(job.absoluteFilePath());
        const auto marker = directory.filePath(QString::fromWCharArray(UpdateWindows::Completed));
        const QFileInfo markerInfo(marker);
        if (!markerInfo.isFile() || markerInfo.isSymLink()) continue;
        const auto helper = directory.filePath(QString::fromWCharArray(UpdateWindows::LauncherName));
        const QFileInfo helperInfo(helper);
        if (helperInfo.isSymLink()) continue;
        if (helperInfo.exists() && !QFile::remove(helper)) continue;
        for (const auto& name : directory.entryList({QStringLiteral("ClassTopLand-Next-setup_build_*-amd64.exe")},
                                                    QDir::Files | QDir::NoSymLinks)) {
            const QString pkgPath = directory.filePath(name);
            if (!QFileInfo(pkgPath).isSymLink())
                QFile::remove(pkgPath);
        }
        QFile::remove(marker);
        temp.rmdir(job.fileName());
    }
}

UpdatePlatform::Handoff::~Handoff()
{
    if (commit_) CloseHandle(commit_);
}

bool UpdatePlatform::Handoff::prepare(const UpdateInstaller& installer, const QStringList& arguments,
                                      const QString& workingDirectory, bool restartAfterInstall, QString* error)
{
    using namespace UpdateWindows;
    const auto fail = [error](const char* stage, const QString& message, DWORD code = ERROR_SUCCESS) {
        qCWarning(lcUpdatePlatform) << "Update handoff preparation failed, stage" << stage << "Win32 code" << code;
        *error = message;
        return false;
    };
    if (commit_ || !supported() || installer.sha256.size() != 32 || installer.size <= 0
        || !QFileInfo(installer.path).isFile()) {
        return fail("validate_installer", QStringLiteral("当前无法准备安装。"));
    }

    const QFileInfo package(installer.path);
    const auto helper = package.dir().filePath(QString::fromWCharArray(LauncherName));
    if (!extractLauncher(helper)) {
        return fail("extract_launcher", QStringLiteral("无法准备更新辅助程序。"));
    }

    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    Handle gate(CreateEventW(&inheritable, TRUE, FALSE, GateName));
    const DWORD gateError = GetLastError();
    if (!gate || gateError == ERROR_ALREADY_EXISTS) {
        return fail("acquire_installation_gate", gateError == ERROR_ALREADY_EXISTS || gateError == ERROR_ACCESS_DENIED
            ? QStringLiteral("另一个安装正在进行。")
            : winError(QStringLiteral("无法锁定安装目录。"), gateError), gateError);
    }
    Handle parent(OpenProcess(SYNCHRONIZE, TRUE, GetCurrentProcessId()));
    Handle commit(CreateEventW(&inheritable, TRUE, FALSE, nullptr));
    if (!parent || !commit) {
        const DWORD code = GetLastError();
        return fail("open_handoff_handles", winError(QStringLiteral("无法准备退出交接。"), code), code);
    }

    SIZE_T bytes = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    if (!bytes) {
        const DWORD code = GetLastError();
        return fail("query_process_attributes", winError(QStringLiteral("无法准备安装进程。"), code), code);
    }
    std::vector<unsigned char> buffer(bytes);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &bytes)) {
        const DWORD code = GetLastError();
        return fail("initialize_process_attributes", winError(QStringLiteral("无法准备安装进程。"), code), code);
    }

    const auto nativeHelper = QDir::toNativeSeparators(helper).toStdWString();
    std::wstring command = quote(nativeHelper);
    HANDLE handles[]{parent.get(), commit.get(), gate.get()};
    for (const HANDLE handle : handles) command += L" " + std::to_wstring(reinterpret_cast<quintptr>(handle));
    command += L" " + quote(package.fileName().toStdWString())
            + L" " + std::to_wstring(installer.size)
            + L" " + QString::fromLatin1(installer.sha256.toHex()).toStdWString();
    command += L" " + quote(modulePath());
    command += L" " + quote(QDir::toNativeSeparators(workingDirectory).toStdWString());
    if (!restartAfterInstall) command += L" " + quote(ExitAfterUpdate);
    else for (const auto& argument : arguments) command += L" " + quote(argument.toStdWString());

    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    const auto directory = QDir::toNativeSeparators(package.absolutePath()).toStdWString();
    const bool started = UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                                   handles, sizeof(handles), nullptr, nullptr)
        && CreateProcessW(nativeHelper.c_str(), command.data(), nullptr, nullptr, TRUE,
                          EXTENDED_STARTUPINFO_PRESENT, nullptr, directory.c_str(), &startup.StartupInfo, &process);
    const DWORD startError = GetLastError();
    DeleteProcThreadAttributeList(list);
    if (!started) {
        return fail("start_launcher", winError(QStringLiteral("无法启动更新辅助程序。"), startError), startError);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    commit_ = commit.release();
    return true;
}

void UpdatePlatform::Handoff::commit()
{
    if (!commit_) return;
    if (SetEvent(commit_)) {
        qCInfo(lcUpdatePlatform) << "Update handoff signaled";
    } else {
        const DWORD code = GetLastError();
        qCWarning(lcUpdatePlatform) << "Could not signal update handoff, Win32 code" << code;
    }
}
