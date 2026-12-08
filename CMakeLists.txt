cmake_minimum_required(VERSION 3.21)
project(wup-desktop VERSION 2.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

option(WUP_BUILD_GUI "Build Qt 6 Widgets GUI" ON)
option(WUP_BUILD_TESTS "Build unit tests" ON)
option(WUP_BUILD_PLATFORM "Build OS platform backend and executables" OFF)

# Locate libwupstream (from wup-homebrew)
set(WUP_HOMEBREW_DIR "" CACHE PATH "Path to wup-homebrew repository containing libwupstream")
if(NOT WUP_HOMEBREW_DIR)
    foreach(_cand
        "${CMAKE_SOURCE_DIR}/.deps/wup-homebrew"
        "${CMAKE_SOURCE_DIR}/../wup-homebrew"
        "${CMAKE_SOURCE_DIR}/../wup-homebrew-main")
        if(EXISTS "${_cand}/libwupstream/wupstream.h")
            set(WUP_HOMEBREW_DIR "${_cand}")
            break()
        endif()
    endforeach()
endif()

if(NOT EXISTS "${WUP_HOMEBREW_DIR}/libwupstream/wupstream.h")
    message(FATAL_ERROR
        "Cannot find wupstream.h. Clone https://github.com/ravensclawx/wup-homebrew into "
        ".deps/wup-homebrew or ../wup-homebrew, or pass -DWUP_HOMEBREW_DIR=/path/to/wup-homebrew")
endif()

set(WUPSTREAM_INCLUDE_DIR "${WUP_HOMEBREW_DIR}/libwupstream")
set(WUPSTREAM_LIBRARY "${WUP_HOMEBREW_DIR}/libwupstream/build/libwupstream.a")
if(NOT EXISTS "${WUPSTREAM_LIBRARY}")
    message(FATAL_ERROR
        "Cannot find ${WUPSTREAM_LIBRARY}. Build libwupstream first: "
        "(cd ${WUPSTREAM_INCLUDE_DIR} && sh build.sh)")
endif()

# Qt 6 dependencies
set(_qt_components Core Gui Network)
if(WUP_BUILD_GUI)
    list(APPEND _qt_components Widgets)
endif()
if(UNIX AND NOT APPLE)
    list(APPEND _qt_components DBus)
endif()
find_package(Qt6 REQUIRED COMPONENTS ${_qt_components})
find_package(Threads REQUIRED)

# Common warning flags
function(wup_apply_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra)
    endif()
endfunction()

# ------------------------------------------------------------------ wup_core
add_library(wup_core STATIC
    src/core/config.cpp
    src/core/ctrl_ipc.cpp
    src/core/default_image.cpp
    src/core/dsu_server.cpp
    src/core/motion_check.cpp
    src/core/session.cpp
)
target_include_directories(wup_core
    PUBLIC
        "${CMAKE_SOURCE_DIR}/src"
        "${WUPSTREAM_INCLUDE_DIR}"
)
target_link_libraries(wup_core
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Network
        Threads::Threads
        "${WUPSTREAM_LIBRARY}"
)
if(WIN32)
    target_compile_definitions(wup_core PUBLIC NOMINMAX)
    target_link_libraries(wup_core PUBLIC ws2_32 winmm)
elseif(UNIX AND NOT APPLE)
    target_link_libraries(wup_core PUBLIC m ${CMAKE_DL_LIBS})
endif()
wup_apply_warnings(wup_core)

# ------------------------------------------------------------------ Platform & Apps (enabled when present)
if(WUP_BUILD_PLATFORM)
    if(UNIX AND NOT APPLE)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(GSTREAMER QUIET gstreamer-1.0 gstreamer-app-1.0)
        endif()
        add_library(wup_platform STATIC
            src/platform/linux/linux_desktop.cpp
            src/platform/linux/linux_gst.cpp
            src/platform/linux/linux_input.cpp
            src/platform/linux/linux_factory.cpp
        )
        target_link_libraries(wup_platform PUBLIC wup_core Qt6::DBus ${CMAKE_DL_LIBS})
        if(GSTREAMER_FOUND)
            target_compile_definitions(wup_platform PRIVATE WUP_HAVE_GSTREAMER_DEV=1)
            target_include_directories(wup_platform PRIVATE ${GSTREAMER_INCLUDE_DIRS})
            target_link_libraries(wup_platform PRIVATE ${GSTREAMER_LIBRARIES})
        endif()
        wup_apply_warnings(wup_platform)
    elseif(WIN32)
        add_library(wup_platform STATIC
            src/platform/windows/win_desktop.cpp
            src/platform/windows/win_video.cpp
            src/platform/windows/win_audio.cpp
            src/platform/windows/win_input.cpp
            src/platform/windows/win_factory.cpp
        )
        target_compile_definitions(wup_platform PRIVATE WINVER=0x0A00 _WIN32_WINNT=0x0A00 NOMINMAX)
        target_link_libraries(wup_platform PUBLIC
            wup_core
            d3d11 dxgi ole32 oleaut32 propsys uuid user32 gdi32 avrt ksuser setupapi cfgmgr32 dwmapi
        )
        wup_apply_warnings(wup_platform)
    endif()

    if(WUP_BUILD_GUI)
        add_library(wup_gui STATIC
            src/gui/i18n.cpp
            src/gui/pad_view.cpp
            src/gui/motion_wizard.cpp
            src/gui/main_window.cpp
        )
        target_link_libraries(wup_gui PUBLIC wup_platform Qt6::Widgets)
        wup_apply_warnings(wup_gui)
    endif()

    add_executable(wup-desktop
        src/cli/main.cpp
    )
    target_link_libraries(wup-desktop PRIVATE wup_platform)
    if(WUP_BUILD_GUI)
        target_compile_definitions(wup-desktop PRIVATE WUP_HAS_GUI=1)
        target_link_libraries(wup-desktop PRIVATE wup_gui)
    endif()
    wup_apply_warnings(wup-desktop)

    if(WIN32 AND WUP_BUILD_GUI)
        set_target_properties(wup-desktop PROPERTIES WIN32_EXECUTABLE OFF)
    endif()
endif()

# ------------------------------------------------------------------ Tests
if(WUP_BUILD_TESTS)
    enable_testing()
    add_executable(test_wup_core tests/cpp/test_core.cpp)
    target_link_libraries(test_wup_core PRIVATE wup_core)
    wup_apply_warnings(test_wup_core)
    add_test(NAME test_wup_core COMMAND test_wup_core)

    if(WUP_BUILD_PLATFORM AND UNIX AND NOT APPLE AND EXISTS "${CMAKE_SOURCE_DIR}/tests/cpp/test_linux_desktop.cpp")
        add_executable(test_linux_desktop tests/cpp/test_linux_desktop.cpp)
        target_link_libraries(test_linux_desktop PRIVATE wup_platform)
        wup_apply_warnings(test_linux_desktop)
        add_test(NAME test_linux_desktop COMMAND test_linux_desktop)
    endif()
endif()
