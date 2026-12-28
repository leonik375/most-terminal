cmake_minimum_required(VERSION 3.21)

project(most-terminal
    VERSION 0.4.0
    DESCRIPTION "A modern Qt6-based connection manager"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

include(CTest)
option(MOST_BUILD_DESKTOP "Build the Qt Widgets desktop and plugins" ON)
option(MOST_PORTABLE_TESTS_ONLY "Build only tests that require Qt Core" OFF)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core)
add_subdirectory(src/platform)
if(BUILD_TESTING OR MOST_PORTABLE_TESTS_ONLY)
    add_subdirectory(tests/portable)
endif()
if(MOST_PORTABLE_TESTS_ONLY)
    return()
endif()

find_package(libssh 0.11 CONFIG REQUIRED)
include(CheckCXXSymbolExists)
set(CMAKE_REQUIRED_LIBRARIES ssh)
check_cxx_symbol_exists(ssh_bind_new "libssh/libssh.h;libssh/server.h" BIFROST_LIBSSH_SERVER_CALLBACKS)
unset(CMAKE_REQUIRED_LIBRARIES)

if(MOST_BUILD_DESKTOP)
    find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Sql Network)
    if(WIN32)
        find_path(VTERM_INCLUDE_DIR vterm.h REQUIRED)
        find_library(VTERM_LIBRARY NAMES vterm REQUIRED)
    else()
        find_package(qtermwidget6 REQUIRED)
    endif()

    # yaml-cpp — used only by the asbru importer
    find_package(yaml-cpp REQUIRED)
    if(NOT TARGET yaml-cpp::yaml-cpp)
        add_library(yaml-cpp::yaml-cpp ALIAS yaml-cpp)
    endif()

    qt_standard_project_setup()
endif()

add_subdirectory(src)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
