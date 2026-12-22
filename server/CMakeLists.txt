# SDL-free server library: shared by the dedicated server, the client's
# in-process single-player server and the tests.
add_library(td_server_lib STATIC src/game_server.cpp)
add_library(td::server ALIAS td_server_lib)
target_include_directories(td_server_lib PUBLIC src)
target_link_libraries(td_server_lib PUBLIC td::core td::net PRIVATE td::options)

if(TD_BUILD_SERVER)
  add_executable(td_server src/main.cpp)
  target_link_libraries(td_server PRIVATE td::server td::mapio td::options)
  target_compile_definitions(td_server PRIVATE TD_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")

  # Headless bot clients (deathmatch testing, soak runs).
  add_executable(td_bots src/bot_main.cpp)
  target_link_libraries(td_bots PRIVATE td::netclient td::mapio td::options)
  target_compile_definitions(td_bots PRIVATE TD_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
endif()
