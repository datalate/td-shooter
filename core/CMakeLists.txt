add_library(game_core STATIC
  src/ai.cpp
  src/collision.cpp
  src/spatial_grid.cpp
  src/tilemap.cpp
  src/weapons.cpp
  src/world.cpp)
add_library(td::core ALIAS game_core)

target_include_directories(game_core PUBLIC include)
target_link_libraries(game_core PRIVATE td::options)
target_compile_features(game_core PUBLIC cxx_std_23)
