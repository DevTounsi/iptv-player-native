add_executable(test_smoke
    test_smoke.cpp
)

target_link_libraries(test_smoke PRIVATE
    Qt6::Test
    ${IPTV_SQLITE3_TARGET}
    PkgConfig::MPV
)

add_test(NAME test_smoke COMMAND test_smoke)

add_executable(test_app_config
    test_app_config.cpp
)

target_link_libraries(test_app_config PRIVATE
    iptv_core
    Qt6::Test
)

add_test(NAME test_app_config COMMAND test_app_config)

add_executable(test_m3u_parser
    test_m3u_parser.cpp
)

target_link_libraries(test_m3u_parser PRIVATE
    iptv_core
    Qt6::Test
)

add_test(NAME test_m3u_parser COMMAND test_m3u_parser)

add_executable(test_playlist_downloader
    test_playlist_downloader.cpp
)

target_link_libraries(test_playlist_downloader PRIVATE
    iptv_core
    Qt6::Test
    Qt6::Network
)

add_test(NAME test_playlist_downloader COMMAND test_playlist_downloader)

add_executable(test_channel_database
    test_channel_database.cpp
)

target_link_libraries(test_channel_database PRIVATE
    iptv_core
    Qt6::Test
)

add_test(NAME test_channel_database COMMAND test_channel_database)

add_executable(test_mpv_controller
    test_mpv_controller.cpp
)

target_link_libraries(test_mpv_controller PRIVATE
    iptv_player
    Qt6::Test
    Qt6::Network
)

if(WIN32)
    target_link_libraries(test_mpv_controller PRIVATE psapi)
endif()

add_test(NAME test_mpv_controller COMMAND test_mpv_controller)

add_executable(player_mpv_test
    player_mpv_test.cpp
)

target_link_libraries(player_mpv_test PRIVATE
    iptv_player
)

add_executable(test_channel_list_model
    test_channel_list_model.cpp
)

target_link_libraries(test_channel_list_model PRIVATE
    iptv_ui
    Qt6::Test
)

add_test(NAME test_channel_list_model COMMAND test_channel_list_model)

add_executable(test_logo_cache
    test_logo_cache.cpp
)

target_link_libraries(test_logo_cache PRIVATE
    iptv_ui
    Qt6::Test
    Qt6::Network
)

add_test(NAME test_logo_cache COMMAND test_logo_cache)

add_executable(test_session_persistence
    test_session_persistence.cpp
)

target_link_libraries(test_session_persistence PRIVATE
    iptv_core
    Qt6::Test
)

add_test(NAME test_session_persistence COMMAND test_session_persistence)

add_executable(test_xtream_client
    test_xtream_client.cpp
)

target_link_libraries(test_xtream_client PRIVATE
    iptv_core
    Qt6::Test
    Qt6::Network
)

add_test(NAME test_xtream_client COMMAND test_xtream_client)
