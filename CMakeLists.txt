cmake_minimum_required(VERSION 3.16)
project(xowm VERSION 0.2.0 LANGUAGES CXX)

include(GNUInstallDirs)
include(CTest)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Core Gui Widgets Xml DBus)
find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED xcb xcb-ewmh xcb-icccm xcb-randr xcb-keysyms)

add_executable(xowm
    src/main.cpp
    src/config/config.hpp
    src/config/config.cpp
    src/config/settings_backup.hpp
    src/config/settings_backup.cpp
    src/theme/theme_engine.hpp
    src/theme/theme_engine.cpp
    src/core/x11_atoms.hpp
    src/core/x11_atoms.cpp
    src/core/wallpaper.hpp
    src/core/wallpaper.cpp
    src/core/display_power.hpp
    src/core/display_power.cpp
    src/core/window_frame.hpp
    src/core/window_frame.cpp
    src/core/wm_core.hpp
    src/core/wm_core.cpp
    src/panel/panel.hpp
    src/panel/panel.cpp
    src/panel/system_controls.hpp
    src/panel/system_controls.cpp
    src/notifs/notif_service.hpp
    src/notifs/notif_service.cpp
    src/setup/setup_window.hpp
    src/setup/setup_window.cpp
    src/desktop/app_catalog.cpp
    src/desktop/mime_database.cpp
    src/tray/dbus_menu.cpp
    src/tray/tray_service.cpp
)

add_executable(xowm-nm src/applets/xowm_nm.cpp)
add_executable(xowm-pa src/applets/xowm_pa.cpp)
add_executable(xowm-controlpanel src/applets/xowm_controlpanel.cpp)
add_executable(xowm-powerset src/applets/xowm_powerset.cpp src/config/config.cpp)
target_include_directories(xowm-powerset PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
foreach(applet_target IN ITEMS xowm-nm xowm-pa xowm-controlpanel xowm-powerset)
    target_compile_options(${applet_target} PRIVATE -Wall -Wextra -Wpedantic)
    target_link_libraries(${applet_target} PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
endforeach()

target_include_directories(xowm PRIVATE
    ${XCB_INCLUDE_DIRS}
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(xowm PRIVATE
    -Wall -Wextra -Wpedantic
)

target_link_libraries(xowm PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Xml
    Qt6::DBus
    ${XCB_LIBRARIES}
    ${CMAKE_DL_LIBS}
)

# Compatibility symlinks inside build directory so existing scripts/keybinds keep working
add_custom_command(TARGET xowm POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E create_symlink xowm "${CMAKE_CURRENT_BINARY_DIR}/xotic-wm"
    COMMAND ${CMAKE_COMMAND} -E create_symlink xowm "${CMAKE_CURRENT_BINARY_DIR}/xowm-setup"
    COMMENT "Creating xotic-wm and xowm-setup compatibility symlinks"
)

install(TARGETS xowm xowm-nm xowm-pa xowm-controlpanel xowm-powerset
        RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(CODE "
    execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink xowm \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/xotic-wm\")
    execute_process(COMMAND ${CMAKE_COMMAND} -E create_symlink xowm \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${CMAKE_INSTALL_BINDIR}/xowm-setup\")
")
install(FILES xowm.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/xsessions)
install(FILES xowm-nm.desktop xowm-pa.desktop xowm-controlpanel.desktop xowm-powerset.desktop
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications)

if(BUILD_TESTING)
    add_executable(config_test tests/config_test.cpp src/config/config.cpp src/config/settings_backup.cpp src/theme/theme_engine.cpp src/desktop/mime_database.cpp src/desktop/app_catalog.cpp)
    target_include_directories(config_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(config_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    add_test(NAME config_test COMMAND config_test)
    add_test(NAME xowm_nm_version COMMAND xowm-nm --version)
    add_test(NAME xowm_pa_version COMMAND xowm-pa --version)
    add_test(NAME xowm_controlpanel_version COMMAND xowm-controlpanel --version)
    add_test(NAME xowm_powerset_version COMMAND xowm-powerset --version)

    add_executable(system_controls_test
        tests/system_controls_test.cpp
        src/panel/system_controls.cpp
        src/config/config.cpp
        src/theme/theme_engine.cpp)
    target_include_directories(system_controls_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
    target_link_libraries(system_controls_test PRIVATE Qt6::Core Qt6::Gui Qt6::Widgets)
    add_test(NAME system_controls_test COMMAND system_controls_test)
    set_tests_properties(system_controls_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()
