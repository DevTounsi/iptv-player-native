cmake_minimum_required(VERSION 3.21)

project(player_iptv VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network OpenGL OpenGLWidgets Test)
find_package(SQLite3 REQUIRED)
if(TARGET SQLite3::SQLite3)
    set(IPTV_SQLITE3_TARGET SQLite3::SQLite3)
else()
    set(IPTV_SQLITE3_TARGET SQLite::SQLite3)
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)

# On MSYS2, transitive .pc files may emit POSIX paths like /ucrt64/include that
# fail CMake's native Windows existence check on INTERFACE_INCLUDE_DIRECTORIES.
get_target_property(_mpv_inc PkgConfig::MPV INTERFACE_INCLUDE_DIRECTORIES)
if(_mpv_inc)
    set(_mpv_valid_inc "")
    foreach(_dir IN LISTS _mpv_inc)
        if(EXISTS "${_dir}")
            list(APPEND _mpv_valid_inc "${_dir}")
        endif()
    endforeach()
    set_target_properties(PkgConfig::MPV PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_mpv_valid_inc}")
endif()

add_library(iptv_core STATIC
    src/core/AppConfig.h
    src/core/AppConfig.cpp
    src/core/ChannelDatabase.h
    src/core/ChannelDatabase.cpp
    src/core/ChannelEntry.h
    src/core/M3uParser.h
    src/core/M3uParser.cpp
    src/core/PlaylistDownloader.h
    src/core/PlaylistDownloader.cpp
    src/core/XtreamClient.h
    src/core/XtreamClient.cpp
)

target_include_directories(iptv_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(iptv_core PUBLIC
    Qt6::Core
    Qt6::Network
    ${IPTV_SQLITE3_TARGET}
)

add_library(iptv_player STATIC
    src/player/MpvController.h
    src/player/MpvController.cpp
    src/player/MpvVideoWidget.h
    src/player/MpvVideoWidget.cpp
)

target_link_libraries(iptv_player PUBLIC
    iptv_core
    Qt6::Widgets
    Qt6::OpenGL
    Qt6::OpenGLWidgets
    PkgConfig::MPV
)

add_library(iptv_ui STATIC
    src/ui/LogoCache.h
    src/ui/LogoCache.cpp
    src/ui/ChannelListModel.h
    src/ui/ChannelListModel.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

target_link_libraries(iptv_ui PUBLIC
    iptv_core
    iptv_player
    Qt6::Widgets
    Qt6::Network
)

add_executable(player_iptv
    src/main.cpp
)

target_link_libraries(player_iptv PRIVATE
    iptv_ui
)

install(TARGETS player_iptv RUNTIME DESTINATION bin)

enable_testing()
add_subdirectory(tests)
