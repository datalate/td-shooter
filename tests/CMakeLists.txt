add_executable(td_tests
  test_main.cpp
  test_math.cpp
  test_tilemap.cpp
  test_world.cpp)
target_link_libraries(td_tests PRIVATE td::core td::options doctest::doctest)

add_test(NAME td_tests COMMAND td_tests)
