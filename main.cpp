#include <QApplication>
#include <QJsonDocument>
#include "src/Core/ApplicationServices.h"
#include <QDir>
#include <QFile>
#include <QLoggingCategory>
#include <QMessageBox>
#include <QProcess>
#include <QScopeGuard>
#include <QTimer>
#include <ElaApplication.h>
#include <ElaLineEdit.h>
#include <ElaWindow.h>
#include "src/Ui/UiWidgets.h"
#include "src/Ui/PasswordPromptDialog.h"
#include "src/Core/DataMigration/BackupArchive.h"
#include "BuildInfo.h"
#include "src/Core/AppComposer/AppComposer.h"
#include "src/Core/Logger/Logger.h"
#include "src/Core/Model/PasswordProtectionConfig.h"
#include "src/Core/ThemeManager/ThemeManager.h"
#include "src/Core/Plugins/PluginPackageArchive.h"
#include "src/Core/Plugins/PluginPreview.h"
#include "src/TaskbarTrayMenu/TaskbarTrayMenu.h"
#include "src/Utils/SingleInstance/SingleInstance.h"
#include "src/Utils/SingleInstance/PluginPackageChannel.h"
#include "src/Utils/UiAccess/UiAccess.h"
#ifdef Q_OS_LINUX
#include <QThread>
#include "src/Utils/LinuxWindow/LinuxStyleTweaks.h"
#endif
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include "src/Utils/Update/UpdatePlatform.h"
#endif

namespace {
Q_LOGGING_CATEGORY(lcStartup, "ctx.startup")

QString readStartupLogo()
{
    QFile logo(QStringLiteral(":/res/logo.txt"));
    if (!logo.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return QString::fromUtf8(logo.readAll()) +
           QStringLiteral("----------------------------------------------------------------------------------------\n"
                          "                                Powered By Aero8m\n");
}

void printStartupLogo()
{
    const QString banner = readStartupLogo();
    if (banner.isEmpty()) return;

    auto& logger = Logger::instance();
    logger.setStartupBanner(banner);
    if (!Logger::consoleIsInteractive()) return;

    logger.print(Logger::Level::Debug, banner);
    logger.flush();
}

std::optional<int> acquireInstance(SingleInstance& instance, const QString &dataDirectory, const QString &package,
                                   int& argc, char* argv[], bool quietIfAlreadyRunning = false)
{
    QString error;
    const auto result = instance.acquire(&error);
    if (result == SingleInstance::Result::Acquired) return std::nullopt;
    if (result == SingleInstance::Result::AlreadyRunning && package.isEmpty() && quietIfAlreadyRunning) {
        qCInfo(lcStartup) << "Delayed autostart skipped because another instance is already running";
        return 0;
    }

    // Only rejected cold launches need a temporary QApplication for the dialog.
    std::unique_ptr<QApplication> dialogApplication;
    if (!QCoreApplication::instance()) {
        dialogApplication = std::make_unique<QApplication>(argc, argv);
        QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    }
    if (result == SingleInstance::Result::AlreadyRunning && !package.isEmpty()) {
        error = PluginPackageChannel::forward(dataDirectory, package);
        if (error.isEmpty()) {
            qCInfo(lcStartup) << "Forwarded plugin package to the running instance";
            return 0;
        }
        qCWarning(lcStartup) << "Could not forward plugin package to the running instance";
        QMessageBox::information(nullptr, QStringLiteral("无法打开插件包"), error);
    } else if (result == SingleInstance::Result::AlreadyRunning) {
        qCInfo(lcStartup) << "Startup skipped because another instance is running";
        QMessageBox::information(nullptr, QStringLiteral("程序已经运行"),
                                 QStringLiteral("ClassTopLand Next 已经运行，请在系统托盘中打开已有程序。"));
    } else {
        qCCritical(lcStartup) << "Could not acquire the application data directory lock";
        QMessageBox::critical(nullptr, QStringLiteral("启动失败"), error);
    }
    return 1;
}
}

QStringList rawCommandLineArgs(int argc, char* argv[])
{
#ifdef Q_OS_WIN
    int wideArgc = 0;
    const std::unique_ptr<wchar_t*, decltype(&LocalFree)> wideArgv(
        CommandLineToArgvW(GetCommandLineW(), &wideArgc), LocalFree);
    if (wideArgv) {
        QStringList args;
        args.reserve(wideArgc);
        for (int index = 0; index < wideArgc; ++index)
            args.append(QString::fromWCharArray(wideArgv.get()[index]));
        return args;
    }
#endif
    QStringList args;
    args.reserve(argc);
    for (int index = 0; index < argc; ++index)
        args.append(QString::fromLocal8Bit(argv[index]));
    return args;
}

int runUninstallPasswordCheck(int argc, char* argv[])
{
    const QStringList args = rawCommandLineArgs(argc, argv);
    QString dataDirectory = DATA_PATH;
    bool silentCheck = false;
    for (int index = 1; index < args.size(); ++index) {
        const auto& arg = args.at(index);
        if (arg == QStringLiteral("--verify-uninstall-password")) continue;
        if (arg == QStringLiteral("--silent-check")) {
            silentCheck = true;
            continue;
        }
        if (arg == QStringLiteral("--data-dir")) {
            if (index + 1 >= args.size()) return 1;
            dataDirectory = args.at(++index);
            continue;
        }
    }

    const QString configPath = QDir(dataDirectory).filePath(QStringLiteral("MainConfig.json"));
    QFile file(configPath);
    if (!file.exists()) return 0;
    const auto failBlocked = [&](const QString& reason) {
        if (!silentCheck) {
            QApplication app(argc, argv);
            QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
            QMessageBox::critical(nullptr, QStringLiteral("无法验证卸载密码"), reason);
        }
        return 1;
    };
    if (!file.open(QIODevice::ReadOnly))
        return failBlocked(QStringLiteral("无法读取配置文件，已阻止卸载以保护应用。"));
    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
    if (file.error() != QFileDevice::NoError || parseError.error != QJsonParseError::NoError || !document.isObject())
        return failBlocked(QStringLiteral("配置文件已损坏或无法解析，已阻止卸载以保护应用。"));

    Config config;
    if (!ConfigManager::decode(document.object(), config)) {
        const auto root = document.object();
        const auto cfgValue = root.value(QStringLiteral("config"));
        if (!cfgValue.isObject())
            return failBlocked(QStringLiteral("配置文件格式无法识别，已阻止卸载以保护应用。"));
        const auto passwordValue = cfgValue.toObject().value(QStringLiteral("passwordProtectionConfig"));
        if (!passwordValue.isObject() ||
            !PasswordProtection::decodeJson(passwordValue.toObject(), config.passwordProtectionConfig) ||
            !PasswordProtection::validate(config.passwordProtectionConfig))
            return failBlocked(QStringLiteral("配置文件中的密码保护信息无法校验，已阻止卸载以保护应用。"));
    }
    if (!config.passwordProtectionConfig.enabled) return 0;
    if (silentCheck) return 1;

    QApplication app(argc, argv);
    ApplicationServices services;
    QApplication::setApplicationName(QStringLiteral("ClassTopLand Next"));
#ifdef Q_OS_LINUX
    QApplication::setDesktopFileName(QStringLiteral("classtopland-next"));
#endif
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    eApp->init();
#ifdef Q_OS_LINUX
    LinuxStyleTweaks::applyApplicationTweaks(app, eApp->getFontPixelSize());
#endif
    ConfigManager::instance().config() = config;
    ThemeManager::instance().applyConfiguredTheme();

    PasswordPromptDialog dialog(
        QStringLiteral("验证卸载密码"),
        QStringLiteral("ClassTopLand Next 已启用密码保护，请输入密码以继续卸载。"),
        QStringLiteral("验证并卸载"));
    dialog.setValidator([&config](const QString& input) {
        if (input.isEmpty()) return QStringLiteral("请输入密码");
        if (!PasswordProtection::verify(config.passwordProtectionConfig, input))
            return QStringLiteral("密码错误，请重试");
        return QString();
    });
    dialog.positionNear({});
    return dialog.exec() == QDialog::Accepted ? 0 : 1;
}

int main(int argc, char* argv[])
{
    for (int index = 1; index < argc; ++index) {
        const QString arg = QString::fromLocal8Bit(argv[index]);
        if (arg == QStringLiteral("--plugin-preview")) return runPluginPreview(argc, argv);
        if (arg == QStringLiteral("--verify-uninstall-password")) return runUninstallPasswordCheck(argc, argv);
    }
    Logger::instance().addConsoleOutput();
    const auto previousHandler = qInstallMessageHandler(Logger::handleQtMessage);
    const auto restoreHandler = qScopeGuard([previousHandler] { qInstallMessageHandler(previousHandler); });
    printStartupLogo();
    qCInfo(lcStartup) << "Starting ClassTopLand Next, build" << CTX_UPDATE_BUILD_NUMBER
                      << "commit" << CTX_BUILD_COMMIT << "configuration" << CTX_BUILD_TYPE;
#ifdef Q_OS_WIN
    if (UpdatePlatform::installationBusy()) {
        qCWarning(lcStartup) << "Startup blocked by an update in progress";
        QApplication application(argc, argv);
        QMessageBox::information(nullptr, QStringLiteral("正在更新"),
                                 QStringLiteral("请等待 ClassTopLand Next 安装完成。"));
        return 1;
    }
#endif
    const auto startup = UiAccess::inspectStartup(argc, argv, DATA_PATH);
    if (startup.exitRequested) {
        if (startup.exitCode)
            qCWarning(lcStartup) << "UIAccess startup request failed, code" << startup.exitCode;
        return startup.exitCode;
    }
    auto runtimeArguments = startup.arguments;
    int autostartDelaySeconds = 0;
#ifdef Q_OS_LINUX
    const auto delayFlag = QStringLiteral("--autostart-delay");
    const auto delayIndex = runtimeArguments.indexOf(delayFlag);
    if (delayIndex >= 0) {
        bool ok = false;
        const QString rawDelay = runtimeArguments.value(delayIndex + 1);
        const int parsedDelay = rawDelay.toInt(&ok);
        if (runtimeArguments.count(delayFlag) != 1 || delayIndex + 1 >= runtimeArguments.size()
            || !ok || parsedDelay < 0 || parsedDelay > 120) {
            qCWarning(lcStartup) << "Invalid --autostart-delay argument:" << rawDelay;
            return 1;
        }
        autostartDelaySeconds = parsedDelay;
        // Strip before any later restart so restarts never sleep again.
        runtimeArguments.removeAt(delayIndex + 1);
        runtimeArguments.removeAt(delayIndex);
    }
#endif
    QString package;
    const auto installFlag = QStringLiteral("--install-plugin");
    const auto installIndex = runtimeArguments.indexOf(installFlag);
    if (installIndex >= 0) {
        const auto path = runtimeArguments.value(installIndex + 1);
        if (runtimeArguments.count(installFlag) != 1 || !Plugins::PackageArchive::hasSuffix(path)) {
            qCWarning(lcStartup) << "Invalid plugin package launch arguments";
            QApplication application(argc, argv);
            QMessageBox::critical(nullptr, QStringLiteral("无法打开插件包"), QStringLiteral("请提供一个 .ctxpkg 文件路径。"));
            return 1;
        }
        package = QFileInfo(path).absoluteFilePath();
        runtimeArguments.removeAt(installIndex + 1);
        runtimeArguments.removeAt(installIndex);
    }
#ifdef Q_OS_LINUX
    if (autostartDelaySeconds > 0 && package.isEmpty()) {
        qCInfo(lcStartup) << "Delaying startup by" << autostartDelaySeconds << "seconds (--autostart-delay)";
        QThread::sleep(static_cast<unsigned long>(autostartDelaySeconds));
    }
#endif
    SingleInstance instance(startup.dataDirectory);
    // A prepared successor must acknowledge initialization and wait for its
    // predecessor to exit before acquiring the predecessor's data lock.
    if (!startup.handshake)
        if (const auto result = acquireInstance(instance, startup.dataDirectory, package, argc, argv,
                                                autostartDelaySeconds > 0)) return *result;
    QString startupError;
    std::optional<bool> startupUiAccessOverride;
    const QString configPath = QDir(startup.dataDirectory).filePath(QStringLiteral("MainConfig.json"));
    // Bootstrap before Qt creates native windows. Malformed config is reported
    // by AppComposer's existing startup path, without prompting for elevation.
    Config startupConfig;
    const auto readStartupConfig = [&] {
        QFile file(configPath);
        if (!file.exists()) return true;
        if (!file.open(QIODevice::ReadOnly)) return false;
        const auto document = QJsonDocument::fromJson(file.readAll());
        return file.error() == QFileDevice::NoError && document.isObject() &&
               ConfigManager::decode(document.object(), startupConfig);
    };
    if (UiAccess::supported() && !startup.handshake && !QFileInfo::exists(Migration::journal(QDir(startup.dataDirectory))) &&
        readStartupConfig()) {
        const bool requested = startupConfig.courseBarConfig.uiAccessEnabled;
        if (requested != UiAccess::enabled()) {
            UiAccess::Restart restart;
            auto handoffArguments = runtimeArguments;
            if (!package.isEmpty()) handoffArguments << installFlag << package;
            if (restart.prepare(requested, startup.dataDirectory, handoffArguments, &startupError)) {
                restart.commit();
                return 0;
            }
            qCWarning(lcStartup) << "Falling back to the current UIAccess mode, enabled" << UiAccess::enabled();
            startupUiAccessOverride = UiAccess::enabled();
        }
    }
    QApplication a(argc, argv);
    ApplicationServices services;
    if (startupUiAccessOverride) {
        auto& manager = ConfigManager::instance();
        QString saveError;
        if (manager.load(configPath, &saveError)) {
            Config fallback = manager.config();
            fallback.courseBarConfig.uiAccessEnabled = *startupUiAccessOverride;
            if (!manager.commit(fallback, &saveError))
                startupError += QStringLiteral("\n无法保存回退设置：%1\n本次运行仍使用实际可用的置顶模式，未修改磁盘配置。")
                                    .arg(saveError);
        }
    }
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setApplicationName(QStringLiteral("ClassTopLand Next"));
#ifdef Q_OS_LINUX
    QApplication::setDesktopFileName(QStringLiteral("classtopland-next"));
#endif
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    eApp->init();
#ifdef Q_OS_LINUX
    LinuxStyleTweaks::applyApplicationTweaks(a, eApp->getFontPixelSize());
#endif
    if (!UiAccess::finishStartup(startup, nullptr)) return 1;
    if (startup.handshake)
        if (const auto result = acquireInstance(instance, startup.dataDirectory, package, argc, argv)) return *result;

    const QString workingDirectory = QDir::currentPath();
    if (QFileInfo::exists(Migration::journal(QDir(startup.dataDirectory)))) {
        ElaWindow owner;
        owner.show();
        auto* dialog = new AppUi::FormDialog(&owner, QStringLiteral("上次恢复中断"), QStringLiteral("回滚"));
        dialog->message(QStringLiteral("输入上次恢复使用的备份密码，回滚后继续启动。取消将退出应用。"));
        auto* password = dialog->line(QStringLiteral("备份密码"));
        password->setEchoMode(QLineEdit::Password);
        dialog->submit = [&] { return Migration::recover(QDir(startup.dataDirectory), password->text()); };
        if (!AppUi::run(dialog)) return 1;
    }
    std::unique_ptr<UiAccess::Restart> preparedRestart;
#ifdef Q_OS_WIN
    UpdatePlatform::Handoff preparedUpdate;
    QTimer::singleShot(3000, &a, [] { UpdatePlatform::cleanCompleted(); });
#endif
    int exitCode;
    {
        AppComposer app(startup.dataDirectory);
        app.setPluginsDisabled(runtimeArguments.contains(QStringLiteral("--disable-plugins")));
        if (startupUiAccessOverride) app.setStartupUiAccessOverride(*startupUiAccessOverride);
        if (UiAccess::supported()) {
            app.setRestartHandler([&](const Config& config, const QString& directory, QString* error) {
                preparedRestart = std::make_unique<UiAccess::Restart>();
                return preparedRestart->prepare(config.courseBarConfig.uiAccessEnabled,
                                                directory, runtimeArguments, error);
            }, [&] { preparedRestart.reset(); });
        }
#ifdef Q_OS_WIN
        app.setUpdateHandler([&](const UpdateInstaller& installer, bool restartAfterInstall, QString* error) {
            return preparedUpdate.prepare(installer, runtimeArguments, workingDirectory, restartAfterInstall, error);
        });
#endif
        if (!app.startApp()) return 1;
        PluginPackageChannel packageChannel(startup.dataDirectory, [&app](const QString &path) {
            return app.openPluginPackage(path);
        });
        if (!packageChannel.start())
            qCWarning(lcStartup) << "Could not start the plugin package handoff listener";
        if (!package.isEmpty()) {
            QTimer::singleShot(0, &app, [&app, package] {
                const auto error = app.openPluginPackage(package);
                if (!error.isEmpty()) {
                    qCWarning(lcStartup) << "Could not open the plugin package from the launch request";
                    QMessageBox::information(nullptr, QStringLiteral("无法打开插件包"), error);
                }
            });
        }
        if (!startupError.isEmpty()) {
            QTimer::singleShot(0, &a, [startupError] {
                QMessageBox::warning(nullptr, QStringLiteral("增强置顶启动失败"), startupError);
            });
        }
        exitCode = QApplication::exec();
        packageChannel.close();
        // Tear down windows and persist state while the application object is
        // still alive, instead of relying on scope-exit destructor ordering.
        app.shutdown();
        if (auto restore = app.takeRestoreJob()) {
            const auto error = restore();
            if (!error.isEmpty()) QMessageBox::critical(nullptr, QStringLiteral("恢复失败"), error);
        }
    }
#ifdef Q_OS_WIN
    if (TaskbarTrayMenu::isUpdateExitCode(exitCode)) {
        instance.release();
        preparedUpdate.commit();
        return 0;
    }
#endif
    if (exitCode == TaskbarTrayMenu::RestartExitCode) {
        if (preparedRestart) {
            preparedRestart->commit();
            return 0;
        }
        // The fallback restart has no handoff protocol; business teardown and
        // persistence are complete, so release before launching its successor.
        instance.release();
        if (!QProcess::startDetached(QCoreApplication::applicationFilePath(), runtimeArguments, workingDirectory)) {
            const QString error = QStringLiteral("无法重启 ClassTopLand-Next，请手动重新启动应用。");
            qCCritical(lcStartup) << "Could not launch the replacement application process";
            QMessageBox::critical(nullptr, QStringLiteral("重启失败"), error);
            return 1;
        }
        qCInfo(lcStartup) << "Launched the replacement application process";
        return 0;
    }
    qCInfo(lcStartup) << "Application exited, code" << exitCode;
    return exitCode;
}
