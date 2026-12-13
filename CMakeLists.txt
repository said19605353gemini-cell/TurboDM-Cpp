cmake_minimum_required(VERSION 3.20)
project(TurboDM-Cpp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
    # Static CRT (/MT) + explicit Windows 7 SP1 (0x0601) compatibility
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_options(/W4 /utf-8 /EHsc /bigobj)
    add_compile_definitions(
        UNICODE
        _UNICODE
        _CRT_SECURE_NO_WARNINGS
        NOMINMAX
        WIN32_LEAN_AND_MEAN
        _WIN32_WINNT=0x0601
        WINVER=0x0601
        NTDDI_VERSION=0x06010000
        _STL_WIN32_WINNT=0x0601
        _DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR
    )
endif()

add_library(turbodm_core STATIC
    src/core/win7_compat.cpp
    src/core/str_utils.cpp
    src/core/json_mini.cpp
    src/core/crypto_utils.cpp
    src/core/zip_utils.cpp
    src/core/diag_logger.cpp
    src/core/category_classifier.cpp
    src/core/batch_expander.cpp
    src/core/speed_throttler.cpp
    src/core/http_client.cpp
    src/core/url_probe.cpp
    src/core/segmented_engine.cpp
    src/core/hls_engine.cpp
    src/core/site_grabber.cpp
    src/core/video_site.cpp
    src/core/browser_bridge.cpp
    src/core/download_manager.cpp
)

target_include_directories(turbodm_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)

target_link_libraries(turbodm_core PUBLIC
    winhttp
    bcrypt
    crypt32
    advapi32
    ws2_32
    shlwapi
    shell32
    ole32
    user32
    gdi32
)

add_executable(TurboDM WIN32
    src/gui/main.cpp
    src/gui/theme.cpp
    src/gui/main_window.cpp
    src/gui/add_dialog.cpp
    src/gui/progress_dialog.cpp
    src/gui/other_dialogs.cpp
    src/app_manifest.manifest
    src/resources.rc
)

target_include_directories(TurboDM PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
    ${CMAKE_CURRENT_SOURCE_DIR}/src/gui
)

target_link_libraries(TurboDM PRIVATE
    turbodm_core
    comctl32
    comdlg32
    gdiplus
    uxtheme
    dwmapi
    winmm
    version
)

if(MSVC)
    target_link_options(TurboDM PRIVATE
        /SUBSYSTEM:WINDOWS,6.01
        /MANIFESTUAC:NO
        $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>:/LARGEADDRESSAWARE>
    )
endif()

add_custom_command(TARGET TurboDM POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/BrowserExtension"
        "$<TARGET_FILE_DIR:TurboDM>/TarayiciEklentisi"
    COMMENT "Copying BrowserExtension to output/TarayiciEklentisi"
)

enable_testing()

add_executable(TurboDMTests
    tests/test_main.cpp
)

target_include_directories(TurboDMTests PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/src/core
)

target_link_libraries(TurboDMTests PRIVATE turbodm_core)

if(MSVC)
    target_link_options(TurboDMTests PRIVATE /SUBSYSTEM:CONSOLE,6.01)
endif()

add_test(NAME TurboDMIntegrationTests COMMAND TurboDMTests)
