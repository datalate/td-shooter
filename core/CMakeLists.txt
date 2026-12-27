add_library(game_core STATIC
  src/ai.cpp
  src/collision.cpp
  src/mission.cpp
  src/pickups.cpp
  src/player_sim.cpp
  src/spatial_grid.cpp
  src/tilemap.cpp
  src/weapons.cpp
  src/world.cpp)
add_library(td::core ALIAS game_core)

target_include_directories(game_core PUBLIC include)
target_link_libraries(game_core PRIVATE td::options)
target_compile_features(game_core PUBLIC cxx_std_23)

# Client prediction re-runs the player sim on another platform/compiler than the
# server: keep float results as close as possible (no fused multiply-add).
if(NOT MSVC)
  target_compile_options(game_core PRIVATE -ffp-contract=off)
endif()
