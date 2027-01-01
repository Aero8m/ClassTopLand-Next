cmake_minimum_required(VERSION 4.0)
project(ClassTopLand-Next)

execute_process(COMMAND git rev-parse HEAD
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        OUTPUT_VARIABLE CTX_BUILD_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
string(TIMESTAMP CTX_BUILD_TIME "%Y-%m-%dT%H:%M:%SZ" UTC)
set(CTX_UPDATE_BUILD_NUMBER 0 CACHE STRING "Release sequence used by the Autobuild updater")
if (NOT CTX_UPDATE_BUILD_NUMBER MATCHES "^(0|[1-9][0-9]*)$" OR CTX_UPDATE_BUILD_NUMBER GREATER 2147483647)
    message(FATAL_ERROR "CTX_UPDATE_BUILD_NUMBER must be an integer from 0 to 2147483647")
endif ()
configure_file(cmake/BuildInfo.h.in generated/BuildInfo.h @ONLY)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
if (WIN32 AND NOT CMAKE_PREFIX_PATH)
    set(CMAKE_PREFIX_PATH "C:/Qt/6.9.3/msvc2022_64/lib/cmake" CACHE STRING "Package search prefixes")
endif ()

find_package(Qt6 COMPONENTS
        Concurrent
        Multimedia
        WebSockets
        TextToSpeech
        Core
        Gui
        Widgets
        Qml
        Network
        UiTools
        REQUIRED)
if (NOT TARGET Qt6::WidgetsPrivate)
    find_package(Qt6 REQUIRED COMPONENTS WidgetsPrivate)
endif ()
if (NOT TARGET Qt6::QmlPrivate)
    find_package(Qt6 REQUIRED COMPONENTS QmlPrivate)
endif ()
find_package(Qt6ZlibPrivate QUIET)
if (TARGET Qt6::ZlibPrivate)
    set(CTX_PLUGIN_ZLIB Qt6::ZlibPrivate)
else ()
    find_package(ZLIB REQUIRED)
    set(CTX_PLUGIN_ZLIB ZLIB::ZLIB)
endif ()

if (NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/yaml-cpp/CMakeLists.txt")
    message(FATAL_ERROR "yaml-cpp submodule is missing. Run: git submodule update --init --recursive")
endif ()

# AUTO INSERT THE MSVC PROPERTIES

# Keep CTest disabled when configuring third-party dependencies.
set(BUILD_TESTING OFF CACHE BOOL "" FORCE)
set(YAML_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(YAML_CPP_INSTALL OFF CACHE BOOL "" FORCE)
set(YAML_MSVC_SHARED_RT ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/yaml-cpp)

add_subdirectory(third_party/ElaWidgetTools-Plus/ElaWidgetTools)

include(cmake/Curl.cmake)

add_library(classtopland_core STATIC
        src/Core/Model/CourseBarAppearanceConfig.cpp
        src/Core/Model/CourseBarAppearanceConfig.h
        src/Core/Model/Automation.h
        src/Core/Model/Automation.cpp
        src/Core/Model/ReminderConfig.cpp
        src/Core/Model/ReminderConfig.h
        src/Core/Model/TrayMenuConfig.h
        src/Core/Model/PasswordProtectionConfig.cpp
        src/Core/Model/PasswordProtectionConfig.h
        src/Core/Reminders/ReminderService.cpp
        src/Core/Reminders/ReminderService.h
        src/Core/ProfileValidation/ProfileOperations.cpp
        src/Core/ProfileValidation/ProfileOperations.h
        src/Core/ProfileValidation/ProfileValidation.cpp
        src/Core/ProfileValidation/ProfileValidation.h
        src/Core/DateSchedule/DateSchedule.cpp
        src/Core/DateSchedule/DateSchedule.h
        src/Core/ConfigManager/ConfigManager.cpp
        src/Core/ApplicationServices.h
        src/Core/ConfigManager/ConfigManager.h
        src/Core/CourseRefreshService/CourseRefreshService.cpp
        src/Core/CourseRefreshService/CourseRefreshService.h
        src/Core/ProfileManager/ProfileExchange.cpp
        src/Core/DataMigration/Converters.h
        src/Core/DataMigration/Converters.cpp
        src/Core/DataMigration/ClassIslandConverter.cpp
        src/Core/DataMigration/ClassWidgets1Converter.cpp
        src/Core/DataMigration/ClassWidgets2Converter.cpp
        src/Core/ProfileManager/ProfileExchange.h
        src/Core/ProfileManager/ProfileManager.cpp
        src/Core/ProfileManager/ProfileManager.h
        src/Core/ScheduledProfiles/ScheduledProfileTypes.cpp
        src/Core/ScheduledProfiles/ScheduledProfileTypes.h
        src/Core/ScheduledProfiles/LocalScheduledProfiles.cpp
        src/Core/ScheduledProfiles/LocalScheduledProfiles.h
        src/Core/ScheduledProfiles/ScheduledProfileCoordinator.cpp
        src/Core/ScheduledProfiles/ScheduledProfileCoordinator.h
        src/ProfileEditWindow/ProfileEditSession.cpp
        src/ProfileEditWindow/ProfileEditSession.h)
target_link_libraries(classtopland_core PUBLIC Qt6::Core PRIVATE yaml-cpp::yaml-cpp)
if (MSVC)
    target_compile_options(classtopland_core PRIVATE /utf-8)
endif ()

option(CTX_BUILD_TESTS "Build ClassTopLand Next tests" OFF)
if (CTX_BUILD_TESTS)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    enable_testing()
    add_subdirectory(tests)
endif ()

add_executable(ClassTopLand-Next
        main.cpp
        src/Core/DataMigration/BackupArchive.h
        src/Core/DataMigration/BackupArchive.cpp
        src/Core/DataMigration/BackupRestoreService.cpp
        src/Core/DataMigration/DataMigrationService.cpp
        src/Core/DataMigration/DataMigrationService.h
        src/SettingsWindow/tabs/DataMigrationSettingsTab.cpp
        src/SettingsWindow/tabs/DataMigrationSettingsTab.h
        src/SettingsWindow/tabs/DebugSettingsTab.cpp
        src/SettingsWindow/tabs/DebugSettingsTab.h
        src/AgentWindow/AgentWindow.cpp
        src/AgentWindow/AgentWindow.h
        src/Core/Agent/AgentModel.cpp
        src/Core/Agent/AgentModel.h
        src/Core/Agent/AgentCatalog.cpp
        src/Core/Agent/AgentCatalog.h
        src/Core/Agent/AgentPlatform.cpp
        src/Core/Agent/AgentPlatform.h
        src/Core/Agent/AgentFiles.cpp
        src/Core/Agent/AgentFiles.h
        src/Core/Agent/AgentToolRegistry.cpp
        src/Core/Agent/AgentToolRegistry.h
        src/Core/Agent/AgentTools.cpp
        src/Core/Agent/AgentAppController.cpp
        src/Core/Agent/AgentAppController.h
        src/Core/Agent/AgentService.cpp
        src/Core/Agent/AgentService.h
        src/SettingsWindow/tabs/AutomationEditor.h
        src/SettingsWindow/tabs/AutomationEditor.cpp
        src/SettingsWindow/tabs/AutomationSettingsTab.h
        src/SettingsWindow/tabs/AutomationSettingsTab.cpp
        src/SettingsWindow/tabs/ReminderSettingsTab.cpp
        src/SettingsWindow/tabs/ReminderSettingsTab.h
        src/Core/Audio/EdgeSpeech.cpp
        src/Core/Audio/EdgeSpeech.h
        src/Core/Audio/EdgeSpeechAuth.cpp
        src/Core/Audio/EdgeSpeechAuth.h
        src/Core/Audio/SpeechCache.cpp
        src/Core/Audio/SpeechCache.h
        src/Core/Audio/AudioService.cpp
        src/Core/Audio/AudioService.h
        src/Core/Plugins/PluginAudio.cpp
        src/Core/Plugins/PluginIo.cpp
        src/Core/Plugins/PluginIo.h
        src/Core/Plugins/PluginManager.cpp
        src/Core/Plugins/PluginManager.h
        src/Core/Plugins/PluginSettings.cpp
        src/Core/Plugins/PluginPublication.cpp
        src/Core/Plugins/PluginPackageArchive.cpp
        src/Core/Plugins/PluginPackageArchive.h
        src/Core/Plugins/PluginWorkspace.cpp
        src/Core/Plugins/PluginWorkspace.h
        src/Core/Plugins/PluginContracts.cpp
        src/Core/Plugins/PluginContracts.h
        src/Core/Automation/AutomationRun.h
        src/Core/Automation/AutomationRun.cpp
        src/Core/Automation/AutomationService.h
        src/Core/Automation/AutomationService.cpp
        src/Core/Automation/Platform.h
        src/Core/Automation/Platform.cpp
        src/Core/Plugins/PluginActionRegistry.cpp
        src/Core/Plugins/PluginActionRegistry.h
        src/Core/Plugins/PluginContributions.cpp
        src/Core/Plugins/PluginQuickPanelRegistry.cpp
        src/Core/Plugins/PluginQuickPanelRegistry.h
        src/Core/Plugins/PluginWindowProperties.cpp
        src/Core/Plugins/PluginWindowProperties.h
        src/Ui/Plugins/PluginWindow.cpp
        src/Ui/Plugins/PluginWindow.h
        src/Ui/Plugins/PluginWindowManager.cpp
        src/Ui/Plugins/PluginWindowManager.h
        src/Ui/MarkdownDocument.cpp
        src/Ui/MarkdownDocument.h
        src/Ui/SettingsLayout.cpp
        src/Ui/SettingsLayout.h
        src/Ui/Plugins/PluginPageWidgets.cpp
        src/Ui/Plugins/PluginPageWidgets.h
        src/Ui/Plugins/PluginWidgetRegistry.cpp
        src/Ui/Plugins/PluginWidgetRegistry.h
        src/Ui/Plugins/PluginNativeView.cpp
        src/Ui/Plugins/PluginNativeView.h
        src/PluginCenterWindow/PluginCenterWindow.cpp
        src/PluginCenterWindow/PluginCenterWindow.h
        src/PluginCenterWindow/pages/PluginMarketPage.cpp
        src/PluginCenterWindow/pages/PluginMarketPage.h
        src/PluginCenterWindow/pages/PluginMainPage.cpp
        src/PluginCenterWindow/pages/PluginMainPage.h
        src/Core/Plugins/PluginPreview.cpp
        src/Core/Plugins/PluginPreview.h
        src/Core/Plugins/PluginManifest.cpp
        src/Core/Plugins/PluginManifest.h
        src/Core/Plugins/MarketPackageDownload.h
        src/Core/Plugins/PluginRuntime.cpp
        src/Core/Plugins/PluginRuntime.h
        src/Core/Plugins/PluginWatchdog.cpp
        src/Core/Plugins/PluginWatchdog.h
        src/Core/Plugins/ProfileMutationService.cpp
        src/Core/Plugins/ProfileMutationService.h
        src/Ui/Plugins/PluginUiHost.cpp
        src/Ui/Plugins/PluginUiHost.h
        src/Ui/Plugins/PluginHistoryDialog.cpp
        src/Ui/Plugins/PluginHistoryDialog.h
        src/Ui/Plugins/PluginIconCard.cpp
        src/Ui/Plugins/PluginIconCard.h
        src/Core/Model/PluginConfig.h
        src/CourseBar/CourseBarComponentRegistry.h
        src/CourseBar/CourseBarComponentRegistry.cpp
        src/SettingsWindow/tabs/PluginSettingsTab.h
        src/SettingsWindow/tabs/PluginSettingsTab.cpp

        resourecs.qrc
        src/VERSION.h

        src/Core/Model/AppearanceConfig.h
        src/Core/Model/Class.h
        src/Core/Model/Config.h
        src/Core/Model/DesktopCountdownConfig.h
        src/DesktopCountdown/DesktopCountdown.cpp
        src/DesktopCountdown/DesktopCountdown.h
        src/SettingsWindow/tabs/DesktopCountdownSettingsTab.cpp
        src/SettingsWindow/tabs/DesktopCountdownSettingsTab.h
        src/Core/Model/WindowInterceptionConfig.h
        src/Core/WindowInterception/WindowInterceptionService.cpp
        src/Core/WindowInterception/WindowInterceptionService.h
        src/Core/Model/CourseBarConfig.h
        src/Core/Model/Profile.h
        src/Core/Model/Schedule.h
        src/Core/Model/Subject.h
        src/Core/Model/TimeLine.h
        src/ScheduleAdjustments/DateScheduleWidgets.cpp
        src/ScheduleAdjustments/DateScheduleWidgets.h

        src/Core/AppComposer/AppComposer.cpp
        src/Core/AppComposer/AppComposer.h
        src/Onboarding/OnboardingController.cpp
        src/Onboarding/OnboardingController.h
        src/Onboarding/OnboardingOverlay.cpp
        src/Onboarding/OnboardingOverlay.h
        src/Core/AppComposer/PluginSettingsHost.cpp
        src/Core/CloudSync/CloudApi.cpp
        src/Core/CloudSync/CloudApi.h
        src/Core/CloudSync/CloudDisplayConfig.cpp
        src/Core/CloudSync/CloudDisplayConfig.h
        src/Core/CloudSync/CloudEndpoint.cpp
        src/Core/CloudSync/CloudEndpoint.h
        src/Core/CloudSync/CloudOperations.cpp
        src/Core/CloudSync/CloudOperations.h
        src/Core/CloudSync/CloudPower.cpp
        src/Core/CloudSync/CloudPower.h
        src/Core/CloudSync/CloudRemoteReminder.cpp
        src/Core/CloudSync/CloudRemoteReminder.h
        src/Core/CloudSync/CloudScheduledProfiles.cpp
        src/Core/CloudSync/CloudScheduledProfiles.h
        src/Core/CloudSync/CloudScreen.cpp
        src/Core/CloudSync/CloudScreen.h
        src/Core/CloudSync/CloudStateStore.cpp
        src/Core/CloudSync/CloudStateStore.h
        src/Core/CloudSync/CloudSyncService.cpp
        src/Core/CloudSync/CloudPluginInstall.cpp
        src/Core/CloudSync/CloudSyncService.h
        src/Core/CloudSync/CloudTypes.h
        src/Core/Logger/Logger.cpp
        src/Core/Logger/Logger.h
        src/Core/ThemeManager/ThemeManager.cpp
        src/Core/ThemeManager/ThemeManager.h

        src/CourseBar/CourseBar.cpp
        src/CourseBar/CourseBar.h
        src/CourseBar/ICourseBarComponent.h
        src/CourseBar/ICourseBarComponent.cpp
        src/CourseBar/CourseBarItem.cpp
        src/CourseBar/CourseBarItem.h
        src/Core/Plugins/PluginUiPolicy.cpp
        src/Core/Plugins/PluginUiPolicy.h
        src/CourseBar/CourseBarStylePainter.h
        src/CourseBar/CourseBarPresetRegistry.cpp
        src/CourseBar/CourseBarPresetRegistry.h
        src/SettingsWindow/tabs/CourseBarAppearanceEditor.h
        src/SettingsWindow/tabs/CourseBarAppearanceEditor.cpp
        src/SettingsWindow/tabs/CourseBarPreview.h
        src/SettingsWindow/tabs/CourseBarPreview.cpp
        src/CourseBar/CourseBarMetrics.h
        src/CourseBar/CourseBarLabel.h
        src/CourseBar/CourseBarText.h
        src/CourseBar/BuiltinComponents/CourseView/CourseView.cpp
        src/CourseBar/BuiltinComponents/CourseView/CourseView.h
        src/CourseBar/BuiltinComponents/Date/Date.cpp
        src/CourseBar/BuiltinComponents/Date/Date.h
        src/CourseBar/BuiltinComponents/Countdown/Countdown.cpp
        src/CourseBar/BuiltinComponents/Countdown/Countdown.h
        src/CourseBar/BuiltinComponents/TextTip/TextTip.cpp
        src/CourseBar/BuiltinComponents/TextTip/TextTip.h

        src/Ui/UiWidgets.cpp
        src/Ui/UiWidgets.h
        src/Ui/PasswordPromptDialog.cpp
        src/Ui/PasswordPromptDialog.h
        src/Ui/FullscreenReminderOverlay.cpp
        src/Ui/FullscreenReminderOverlay.h
        src/ProfileEditWindow/ProfileEditWindow.cpp
        src/ProfileEditWindow/ProfileEditWindow.h
        src/ProfileEditWindow/tabs/ProfileInfoTab.cpp
        src/ProfileEditWindow/tabs/ProfileInfoTab.h
        src/ProfileEditWindow/tabs/SchedulesTab.cpp
        src/ProfileEditWindow/tabs/SchedulesTab.h
        src/ProfileEditWindow/tabs/SubjectsTab.cpp
        src/ProfileEditWindow/tabs/SubjectsTab.h
        src/ProfileEditWindow/tabs/TimeLinesTab.cpp
        src/ProfileEditWindow/tabs/TimeLinesTab.h
        src/ProfileEditWindow/widgets/TimeLineCanvas.cpp
        src/ProfileEditWindow/widgets/TimeLineCanvas.h

        src/SettingsWindow/SettingsWindow.cpp
        src/SettingsWindow/SettingsWindow.h
        src/SettingsWindow/tabs/HomeSettingsTab.cpp
        src/SettingsWindow/tabs/HomeSettingsTab.h
        src/SettingsWindow/tabs/AgentSettingsTab.cpp
        src/SettingsWindow/tabs/AgentSettingsTab.h
        src/Core/Update/CurlTransfer.cpp
        src/Core/Update/CurlTransfer.h
        src/Core/Update/UpdateService.cpp
        src/Core/Update/UpdateService.h
        src/SettingsWindow/tabs/UpdateSettingsTab.cpp
        src/SettingsWindow/tabs/UpdateSettingsTab.h
        src/SettingsWindow/AboutDialog.cpp
        src/SettingsWindow/AboutDialog.h
        src/SettingsWindow/tabs/AppearanceSettingsTab.cpp
        src/SettingsWindow/tabs/AppearanceSettingsTab.h
        src/SettingsWindow/tabs/CloudSettingsTab.cpp
        src/SettingsWindow/tabs/CloudSettingsTab.h
        src/SettingsWindow/tabs/CourseBarSettingsTab.cpp
        src/SettingsWindow/tabs/CourseBarSettingsTab.h
        src/SettingsWindow/tabs/ProfileSettingsTab.cpp
        src/SettingsWindow/tabs/ProfileSettingsTab.h
        src/SettingsWindow/tabs/ScheduledProfileDialog.cpp
        src/SettingsWindow/tabs/ScheduledProfileDialog.h
        src/SettingsWindow/tabs/ScheduledProfilesSettingsTab.cpp
        src/SettingsWindow/tabs/ScheduledProfilesSettingsTab.h
        src/SettingsWindow/tabs/WindowInterceptionSettingsTab.cpp
        src/SettingsWindow/tabs/WindowInterceptionSettingsTab.h
        src/SettingsWindow/tabs/PasswordProtectionSettingsTab.cpp
        src/SettingsWindow/tabs/PasswordProtectionSettingsTab.h

        src/TaskbarTrayMenu/TaskbarTrayMenu.cpp
        src/TaskbarTrayMenu/TaskbarTrayMenu.h

        src/Utils/GlassHelper/RoundedBackdrop.cpp
        src/Utils/GlassHelper/RoundedBackdrop.h
        src/Utils/GlassHelper/GlassHelper.cpp
        src/Utils/GlassHelper/GlassHelper.h
        src/Utils/SupportFunctions.h
        src/Utils/UiAccess/UiAccess.cpp
        src/Utils/UiAccess/UiAccess.h
        src/Utils/SingleInstance/SingleInstance.h
        src/Utils/SingleInstance/PluginPackageChannel.cpp
        src/Utils/SingleInstance/PluginPackageChannel.h
        src/Utils/LinuxWindow/LinuxWindowHelper.cpp
        src/Utils/LinuxWindow/LinuxWindowHelper.h
        src/Utils/LinuxWindow/LinuxStyleTweaks.cpp
        src/Utils/LinuxWindow/LinuxStyleTweaks.h
        src/VERSION.h)

if (MSVC)
    target_compile_options(ClassTopLand-Next PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
endif ()

if (WIN32)
    target_link_libraries(ClassTopLand-Next windowsapp dwmapi coremessaging wtsapi32)
    option(CTX_ENABLE_SCREEN_PREVIEW "Build Windows screen preview support" ON)
    if (CTX_ENABLE_SCREEN_PREVIEW)
        target_compile_definitions(ClassTopLand-Next PRIVATE CTX_SCREEN_PREVIEW)
        target_link_libraries(ClassTopLand-Next d3d11)
    endif ()
    set_target_properties(ClassTopLand-Next PROPERTIES
            WIN32_EXECUTABLE "$<CONFIG:Release>")
    enable_language(RC)
    target_sources(ClassTopLand-Next PRIVATE app.rc)
    add_executable(ClassTopLand-Next-Update WIN32
            src/Utils/Update/UpdateLauncher.cpp
            src/Utils/Update/UpdateWindows.h)
    set_target_properties(ClassTopLand-Next-Update PROPERTIES AUTOMOC OFF AUTORCC OFF AUTOUIC OFF)
    target_link_libraries(ClassTopLand-Next-Update PRIVATE bcrypt shell32 user32 advapi32)
    if (MSVC)
        target_compile_options(ClassTopLand-Next-Update PRIVATE /utf-8)
        target_link_options(ClassTopLand-Next-Update PRIVATE "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
    endif ()
    set(update_launcher_resource "${CMAKE_CURRENT_BINARY_DIR}/generated/$<CONFIG>/UpdateLauncher.rc")
    add_custom_command(OUTPUT "${update_launcher_resource}"
            COMMAND ${CMAKE_COMMAND}
            "-DLAUNCHER=$<TARGET_FILE:ClassTopLand-Next-Update>"
            "-DRESOURCE_FILE=${update_launcher_resource}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedUpdateLauncher.cmake"
            DEPENDS ClassTopLand-Next-Update "${CMAKE_CURRENT_SOURCE_DIR}/cmake/EmbedUpdateLauncher.cmake"
            VERBATIM)
    target_sources(ClassTopLand-Next PRIVATE
            "${update_launcher_resource}"
            src/Utils/Update/UpdatePlatform.cpp
            src/Utils/Update/UpdatePlatform.h)
    target_include_directories(ClassTopLand-Next PRIVATE
            "$<$<COMPILE_LANGUAGE:RC>:${CMAKE_CURRENT_SOURCE_DIR}>")
    set_source_files_properties(app.rc PROPERTIES OBJECT_DEPENDS
            "${CMAKE_CURRENT_SOURCE_DIR}/icon.ico")
    target_compile_definitions(ClassTopLand-Next PRIVATE
            "$<$<AND:$<COMPILE_LANGUAGE:RC>,$<CONFIG:Debug>>:_DEBUG>")
endif ()

add_library(classtopland_windows INTERFACE)
if (WIN32)
    target_link_libraries(classtopland_windows INTERFACE user32 advapi32 shell32 ole32 oleaut32 uuid)
    if (MSVC)
        target_link_options(ClassTopLand-Next PRIVATE "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
    endif ()
    add_custom_command(TARGET ClassTopLand-Next POST_BUILD
            COMMAND ${CMAKE_COMMAND} "-DAPP_FILE=$<TARGET_FILE:ClassTopLand-Next>"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/NormalizeWindowsExecutable.cmake"
            VERBATIM)
endif ()

target_include_directories(ClassTopLand-Next PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
target_compile_definitions(ClassTopLand-Next PRIVATE CTX_BUILD_TYPE="$<CONFIG>")
target_link_libraries(ClassTopLand-Next
        Qt6::Concurrent
        Qt6::Multimedia
        Qt6::WebSockets
        Qt6::TextToSpeech
        $<$<PLATFORM_ID:Windows>:bcrypt>
        classtopland_core
        classtopland_windows
        ${CTX_PLUGIN_ZLIB}
        Qt::Core
        Qt::Gui
        Qt::Widgets
        Qt6::QmlPrivate
        Qt::Network
        CURL::libcurl
        Qt::UiTools
        Ela::WidgetTools
)

if (CMAKE_SYSTEM_NAME STREQUAL "Linux")
    target_sources(ClassTopLand-Next PRIVATE
            src/Utils/LinuxDesktop/LinuxDesktopIntegration.cpp
            src/Utils/LinuxDesktop/LinuxDesktopIntegration.h
            src/SettingsWindow/tabs/LinuxSettingsTab.cpp
            src/SettingsWindow/tabs/LinuxSettingsTab.h)
    find_package(X11 QUIET)
    if (X11_FOUND)
        target_compile_definitions(ClassTopLand-Next PRIVATE CTX_HAVE_X11)
        target_link_libraries(ClassTopLand-Next X11::X11)
    endif ()
    option(CTX_USE_LAYERSHELL_QT "Enable optional Wayland LayerShellQt support" ON)
    if (CTX_USE_LAYERSHELL_QT)
        find_package(LayerShellQt QUIET)
        if (LayerShellQt_FOUND AND TARGET LayerShellQt::Interface)
            target_compile_definitions(ClassTopLand-Next PRIVATE CTX_HAVE_LAYER_SHELL)
            target_link_libraries(ClassTopLand-Next LayerShellQt::Interface)
        else ()
            message(STATUS "LayerShellQt not found; building without Wayland layer-shell support")
        endif ()
    endif ()
    option(CTX_USE_KWINDOWSYSTEM "Enable optional KDE KWindowSystem blur support" ON)
    if (CTX_USE_KWINDOWSYSTEM)
        find_package(KF6WindowSystem QUIET)
        if (KF6WindowSystem_FOUND AND TARGET KF6::WindowSystem)
            target_compile_definitions(ClassTopLand-Next PRIVATE CTX_HAVE_KWINDOWSYSTEM)
            target_link_libraries(ClassTopLand-Next KF6::WindowSystem)
        else ()
            message(STATUS "KF6WindowSystem not found; building without KWindowSystem blur support")
        endif ()
    endif ()
endif ()

if (CTX_CURL_LICENSE)
    add_custom_command(TARGET ClassTopLand-Next POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CTX_CURL_LICENSE}" "$<TARGET_FILE_DIR:ClassTopLand-Next>/LICENSE.libcurl.txt"
        VERBATIM)
endif ()

if (WIN32 AND NOT ELAWIDGETTOOLS_BUILD_STATIC_LIB)
    add_custom_command(TARGET ClassTopLand-Next POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:ElaWidgetTools>"
            "$<TARGET_FILE_DIR:ClassTopLand-Next>"
            VERBATIM)
endif ()

if (WIN32 AND NOT DEFINED CMAKE_TOOLCHAIN_FILE)
    set(DEBUG_SUFFIX)
    if (MSVC AND CMAKE_BUILD_TYPE MATCHES "Debug")
        set(DEBUG_SUFFIX "d")
    endif ()
    # Use the Qt package actually found, even when several prefixes are supplied.
    get_filename_component(QT_INSTALL_PATH "${Qt6_DIR}/../../.." ABSOLUTE)
    if (EXISTS "${QT_INSTALL_PATH}/plugins/platforms/qwindows${DEBUG_SUFFIX}.dll")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/platforms/")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                "${QT_INSTALL_PATH}/plugins/platforms/qwindows${DEBUG_SUFFIX}.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/platforms/")
    endif ()
    if (EXISTS "${QT_INSTALL_PATH}/plugins/imageformats/qjpeg${DEBUG_SUFFIX}.dll")
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E make_directory
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/imageformats/"
                COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${QT_INSTALL_PATH}/plugins/imageformats/qjpeg${DEBUG_SUFFIX}.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>/plugins/imageformats/")
    endif ()
    foreach (QT_LIB Core Gui Widgets Qml QmlModels Network)
        add_custom_command(TARGET ${PROJECT_NAME} POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy
                "${QT_INSTALL_PATH}/bin/Qt6${QT_LIB}${DEBUG_SUFFIX}.dll"
                "$<TARGET_FILE_DIR:${PROJECT_NAME}>")
    endforeach (QT_LIB)
endif ()

# Deploy the matching Qt tools, TLS backends and compiler runtime.
if (WIN32)
    add_custom_command(TARGET ClassTopLand-Next POST_BUILD
        COMMAND "$<TARGET_FILE:Qt6::windeployqt>" --no-translations --no-system-d3d-compiler --no-opengl-sw "$<TARGET_FILE:ClassTopLand-Next>"
        VERBATIM)
endif ()
