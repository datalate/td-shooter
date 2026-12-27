# Map loading (Tiled .tmj JSON -> core Tilemap + visual layers). No SDL, no file IO:
# callers pass the file contents, so client and server can share it.
add_library(td_mapio STATIC src/tiled.cpp src/mission.cpp)
add_library(td::mapio ALIAS td_mapio)
target_include_directories(td_mapio PUBLIC include)
target_link_libraries(td_mapio PUBLIC td::core PRIVATE td::options nlohmann_json::nlohmann_json)
