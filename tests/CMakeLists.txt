add_executable(td_tests
  test_main.cpp
  test_mapio.cpp
  test_math.cpp
  test_net.cpp
  test_netloop.cpp
  test_collision.cpp
  test_combat.cpp
  test_weapons.cpp
  test_deathmatch.cpp
  test_tilemap.cpp
  test_world.cpp
  test_visibility.cpp
  test_address.cpp
  test_cli.cpp
  test_mission.cpp
  test_pickups.cpp
  test_pacing.cpp
  ${PROJECT_SOURCE_DIR}/client/src/visibility.cpp)
target_link_libraries(td_tests PRIVATE td::core td::mapio td::net td::netclient td::server td::options doctest::doctest)

target_include_directories(td_tests PRIVATE ${PROJECT_SOURCE_DIR}/client/src)
target_compile_definitions(td_tests PRIVATE TD_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")

add_test(NAME td_tests COMMAND td_tests)
