cmake_minimum_required(VERSION 3.24)
project(GraphiteDockWindows VERSION 0.33.0 LANGUAGES CXX)
if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

option(GRAPHITE_BUILD_TESTS "Build dock logic tests" ON)
configure_file(resources/Version.h.in GraphiteVersion.h @ONLY)
if(WIN32)
    enable_language(RC)
    configure_file(resources/Product.rc.in Product.rc @ONLY)
    add_executable(GraphiteDock WIN32
        "${CMAKE_CURRENT_BINARY_DIR}/Product.rc"
        src/ui/ContextMenu.cpp
        src/ui/TrayPanel.cpp
        src/platform/TraySource.cpp
        src/settings/Config.cpp
        src/platform/Startup.cpp
        src/platform/Taskbar.cpp
        src/diagnostics/Report.cpp
        src/graphics/DockBackBuffer.cpp
        src/main.cpp
        src/music/MediaService.cpp
        src/music/MusicPanel.cpp
        src/activation/ActivationService.cpp
        src/graphics/D2DRenderer.cpp
        src/graphics/D2DRenderer.h
        src/themes/DockTheme.cpp
        src/themes/DockTheme.h
    )

    target_compile_features(GraphiteDock PRIVATE cxx_std_20)
    target_include_directories(GraphiteDock PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(GraphiteDock PRIVATE
        UNICODE
        _UNICODE
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        STRICT
        WINVER=0x0A00
        _WIN32_WINNT=0x0A00
        NTDDI_VERSION=0x0A00000B
        GRAPHITE_DOCK_VERSION="${PROJECT_VERSION}"
    )
    target_link_libraries(GraphiteDock PRIVATE
        psapi
        d2d1
        dwrite
        wininet
        windowsapp
        shcore
        d3d11
        comdlg32
        windowscodecs
        shell32
        propsys
        shlwapi
        dwmapi
        uuid
        user32
        gdi32
        msimg32
        ole32
        oleaut32
        uiautomationcore
        winmm
        comctl32
        advapi32
    )

    set_target_properties(GraphiteDock PROPERTIES
        OUTPUT_NAME "GraphiteDock"
        CXX_EXTENSIONS OFF
    )

    if(MSVC)
        target_compile_options(GraphiteDock PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:/W4;/permissive-;/Zc:__cplusplus;/utf-8;/EHsc>")
        target_link_options(GraphiteDock PRIVATE /DYNAMICBASE /NXCOMPAT)
    endif()

    # Preserve user-owned config files between builds. Theme packs and icons are
    # immutable app resources and may be refreshed from the project assets.
    add_custom_command(TARGET GraphiteDock POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets-themes"
            "$<TARGET_FILE_DIR:GraphiteDock>/assets-themes"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets-icons"
            "$<TARGET_FILE_DIR:GraphiteDock>/assets-icons"
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/assets-icon-themes"
            "$<TARGET_FILE_DIR:GraphiteDock>/assets-icon-themes"
        COMMAND ${CMAKE_COMMAND}
            "-DSOURCE_CONFIG_DIR=${CMAKE_CURRENT_SOURCE_DIR}/config"
            "-DDESTINATION_CONFIG_DIR=$<TARGET_FILE_DIR:GraphiteDock>/config"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/CopyDefaultConfig.cmake"
        VERBATIM
    )

    install(TARGETS GraphiteDock RUNTIME DESTINATION .)
    install(DIRECTORY assets-themes DESTINATION .)
    install(DIRECTORY assets-icons DESTINATION .)
    install(DIRECTORY assets-icon-themes DESTINATION .)
    install(DIRECTORY config DESTINATION .)
    install(FILES ../AUTHORS ../COPYING ../COPYING.LGPL2.1 ../COPYRIGHT DESTINATION licenses)
elseif(NOT GRAPHITE_BUILD_TESTS)
    message(FATAL_ERROR "The desktop app requires Windows. Only tests are portable.")
endif()

if(GRAPHITE_BUILD_TESTS)
    enable_testing()
    set(suites DockRulesTests ActivationTests MusicTests StyleTests MotionTests CoreTests PerformanceTests PreferencesTests PopupRulesTests PanelTests TrayRulesTests)
    if(WIN32)
        if("$ENV{RUNNER_ENVIRONMENT}" STREQUAL "github-hosted")
            list(APPEND suites ShellLayoutTest)
        endif()
        list(APPEND suites HoverRenderTest HiddenWindowTest WindowsResourcesTest PopupResourcesTest TaskbarTest TrayPanelTest IntegrationTest)
    endif()
    foreach(suite IN LISTS suites)
        add_executable(${suite} tests/${suite}.cpp)
        target_compile_features(${suite} PRIVATE cxx_std_20)
        target_include_directories(${suite} PRIVATE src)
        if(MSVC)
            target_compile_options(${suite} PRIVATE /UNDEBUG /utf-8)
        else()
            target_compile_options(${suite} PRIVATE -UNDEBUG)
        endif()
        add_test(NAME ${suite} COMMAND ${suite})
    endforeach()
    if(WIN32)
        if(TARGET ShellLayoutTest)
            target_compile_definitions(ShellLayoutTest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN STRICT WINVER=0x0A00 _WIN32_WINNT=0x0A00)
            target_link_libraries(ShellLayoutTest PRIVATE user32 gdi32 shell32 dwmapi)
            set_tests_properties(ShellLayoutTest PROPERTIES TIMEOUT 20 RUN_SERIAL TRUE SKIP_RETURN_CODE 77)
        endif()
        target_sources(HoverRenderTest PRIVATE src/graphics/DockBackBuffer.cpp src/graphics/D2DRenderer.cpp)
        target_compile_definitions(HoverRenderTest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN STRICT WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(HoverRenderTest PRIVATE user32 gdi32 d2d1 ole32 windowscodecs uuid)
        set_tests_properties(HoverRenderTest PROPERTIES TIMEOUT 30)
        target_sources(IntegrationTest PRIVATE src/platform/TraySource.cpp)
        target_compile_definitions(IntegrationTest PRIVATE GRAPHITE_SHELL_TEST UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN STRICT WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(IntegrationTest PRIVATE user32 gdi32 advapi32 shell32 dwmapi ole32 oleaut32 uuid uiautomationcore)
        set_tests_properties(IntegrationTest PROPERTIES TIMEOUT 20)
        target_sources(TrayPanelTest PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/Product.rc" src/graphics/DockBackBuffer.cpp src/ui/TrayPanel.cpp src/ui/ContextMenu.cpp)
        target_compile_definitions(TrayPanelTest PRIVATE GRAPHITE_TRAY_TEST UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN STRICT WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(TrayPanelTest PRIVATE user32 gdi32 dwmapi d2d1 dwrite ole32 windowscodecs wininet shell32 uuid)
        set_tests_properties(TrayPanelTest PROPERTIES TIMEOUT 25)
        target_sources(TaskbarTest PRIVATE src/platform/Taskbar.cpp src/platform/Startup.cpp)
        target_compile_definitions(TaskbarTest PRIVATE GRAPHITE_TASKBAR_TEST UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(TaskbarTest PRIVATE user32 advapi32 shell32 gdi32)
        set_tests_properties(TaskbarTest PROPERTIES TIMEOUT 40)
        target_sources(PopupResourcesTest PRIVATE src/graphics/DockBackBuffer.cpp src/ui/ContextMenu.cpp)
        target_compile_definitions(PopupResourcesTest PRIVATE GRAPHITE_POPUP_TEST UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(PopupResourcesTest PRIVATE user32 gdi32 dwmapi d2d1 dwrite windowscodecs ole32 uuid)
        set_tests_properties(PopupResourcesTest PROPERTIES TIMEOUT 20)
        target_sources(WindowsResourcesTest PRIVATE src/graphics/DockBackBuffer.cpp src/settings/Config.cpp src/platform/Startup.cpp)
        target_compile_definitions(WindowsResourcesTest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(WindowsResourcesTest PRIVATE user32 gdi32 advapi32 shell32)
        target_sources(HiddenWindowTest PRIVATE src/activation/ActivationService.cpp)
        target_compile_definitions(HiddenWindowTest PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN WINVER=0x0A00 _WIN32_WINNT=0x0A00)
        target_link_libraries(HiddenWindowTest PRIVATE user32 shell32 dwmapi ole32)
        set_tests_properties(HiddenWindowTest PROPERTIES TIMEOUT 10)
    endif()
endif()
