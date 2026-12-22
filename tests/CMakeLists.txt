add_executable(td_tests
  test_main.cpp
  test_mapio.cpp
  test_math.cpp
  test_collision.cpp
  test_combat.cpp
  test_tilemap.cpp
  test_world.cpp)
target_link_libraries(td_tests PRIVATE td::core td::mapio td::options doctest::doctest)

target_compile_definitions(td_tests PRIVATE TD_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")

add_test(NAME td_tests COMMAND td_tests)
