#include <QApplication>
#include <QDir>
#include <QMessageBox>
#include <QProcess>
#include <QTimer>
#include <ElaApplication.h>
#include "src/Core/AppComposer/AppComposer.h"
#include "src/Core/Plugins/PluginPackageArchive.h"
#include "src/Core/Plugins/PluginPreview.h"
#include "src/TaskbarTrayMenu/TaskbarTrayMenu.h"
#include "src/Utils/SingleInstance/SingleInstance.h"
#include "src/Utils/SingleInstance/PluginPackageChannel.h"
#include "src/Utils/UiAccess/UiAccess.h"
#ifdef Q_OS_WIN
#include "src/Utils/Update/UpdatePlatform.h"
#endif

namespace {
std::optional<int> acquireInstance(SingleInstance& instance, const QString &dataDirectory, const QString &package,
                                   int& argc, char* argv[])
{
    QString error;
    const auto result = instance.acquire(&error);
    if (result == SingleInstance::Result::Acquired) return std::nullopt;

    // Only rejected cold launches need a temporary QApplication for the dialog.
    std::unique_ptr<QApplication> dialogApplication;
    if (!QCoreApplication::instance()) {
        dialogApplication = std::make_unique<QApplication>(argc, argv);
        QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    }
    if (result == SingleInstance::Result::AlreadyRunning && !package.isEmpty()) {
        error = PluginPackageChannel::forward(dataDirectory, package);
        if (error.isEmpty()) return 0;
        QMessageBox::information(nullptr, QStringLiteral("无法打开插件包"), error);
    } else if (result == SingleInstance::Result::AlreadyRunning)
        QMessageBox::information(nullptr, QStringLiteral("程序已经运行"),
                                 QStringLiteral("ClassTopLand Next 已经运行，请在系统托盘中打开已有程序。"));
    else
        QMessageBox::critical(nullptr, QStringLiteral("启动失败"), error);
    return 1;
}
}

int main(int argc, char* argv[])
{
    for(int index=1;index<argc;++index)
        if(QString::fromLocal8Bit(argv[index])==QStringLiteral("--plugin-preview")) return runPluginPreview(argc,argv);
#ifdef Q_OS_WIN
    if (UpdatePlatform::installationBusy()) {
        QApplication application(argc, argv);
        QMessageBox::information(nullptr, QStringLiteral("正在更新"),
                                 QStringLiteral("请等待 ClassTopLand Next 安装完成。"));
        return 1;
    }
#endif
    const auto startup = UiAccess::inspectStartup(argc, argv, DATA_PATH);
    if (startup.exitRequested) return startup.exitCode;
    auto runtimeArguments = startup.arguments;
    QString package;
    const auto installFlag = QStringLiteral("--install-plugin");
    const auto installIndex = runtimeArguments.indexOf(installFlag);
    if (installIndex >= 0) {
        const auto path = runtimeArguments.value(installIndex + 1);
        if (runtimeArguments.count(installFlag) != 1 || !Plugins::PackageArchive::hasSuffix(path)) {
            QApplication application(argc, argv);
            QMessageBox::critical(nullptr, QStringLiteral("无法打开插件包"), QStringLiteral("请提供一个 .ctxpkg 文件路径。"));
            return 1;
        }
        package = QFileInfo(path).absoluteFilePath();
        runtimeArguments.removeAt(installIndex + 1);
        runtimeArguments.removeAt(installIndex);
    }
    SingleInstance instance(startup.dataDirectory);
    // A prepared successor must acknowledge initialization and wait for its
    // predecessor to exit before acquiring the predecessor's data lock.
    if (!startup.handshake)
        if (const auto result = acquireInstance(instance, startup.dataDirectory, package, argc, argv)) return *result;
    QString startupError;
    std::optional<bool> startupUiAccessOverride;
    const QString configPath = QDir(startup.dataDirectory).filePath(QStringLiteral("MainConfig.json"));
    // Bootstrap before Qt creates native windows. Malformed config is reported
    // by AppComposer's existing startup path, without prompting for elevation.
    if (UiAccess::supported() && !startup.handshake && ConfigManager::instance().load(configPath)) {
        const bool requested = ConfigManager::instance().config().courseBarConfig.uiAccessEnabled;
        if (requested != UiAccess::enabled()) {
            UiAccess::Restart restart;
            auto handoffArguments = runtimeArguments;
            if (!package.isEmpty()) handoffArguments << installFlag << package;
            if (restart.prepare(requested, startup.dataDirectory, handoffArguments, &startupError)) {
                restart.commit();
                return 0;
            }
            Config fallback = ConfigManager::instance().config();
            fallback.courseBarConfig.uiAccessEnabled = UiAccess::enabled();
            startupUiAccessOverride = fallback.courseBarConfig.uiAccessEnabled;
            QString saveError;
            if (!ConfigManager::instance().commit(fallback, &saveError))
                startupError += QStringLiteral("\n无法保存回退设置：%1\n本次运行仍使用实际可用的置顶模式，未修改磁盘配置。")
                                    .arg(saveError);
        }
    }
    QApplication a(argc, argv);
    QApplication::setQuitOnLastWindowClosed(false);
    QApplication::setApplicationName(QStringLiteral("ClassTopLand Next"));
    QApplication::setWindowIcon(QIcon(QStringLiteral(":/res/images/icon.png")));
    eApp->init();
    QString handoffError;
    if (!UiAccess::finishStartup(startup, &handoffError)) return 1;
    if (startup.handshake)
        if (const auto result = acquireInstance(instance, startup.dataDirectory, package, argc, argv)) return *result;

    const QString workingDirectory = QDir::currentPath();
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
            Logger::instance().log(Logger::Level::Warning, QStringLiteral("Unable to receive plugin package handoffs: %1")
                                   .arg(packageChannel.errorString()));
        if (!package.isEmpty()) {
            QTimer::singleShot(0, &app, [&app, package] {
                const auto error = app.openPluginPackage(package);
                if (!error.isEmpty()) QMessageBox::information(nullptr, QStringLiteral("无法打开插件包"), error);
            });
        }
        if (!startupError.isEmpty()) {
            Logger::instance().log(Logger::Level::Warning,
                                   QStringLiteral("Could not start in the configured UIAccess mode: %1").arg(startupError));
            Logger::instance().flush();
            QTimer::singleShot(0, &a, [startupError] {
                QMessageBox::warning(nullptr, QStringLiteral("增强置顶启动失败"), startupError);
            });
        }
        exitCode = QApplication::exec();
        packageChannel.close();
        // Tear down windows and persist state while the application object is
        // still alive, instead of relying on scope-exit destructor ordering.
        app.shutdown();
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
            Logger::instance().log(Logger::Level::Error, "Could not restart ClassTopLand-Next. Please restart the application manually.");
            Logger::instance().flush();
            QMessageBox::critical(nullptr, QStringLiteral("重启失败"), error);
            return 1;
        }
        return 0;
    }
    return exitCode;
}
