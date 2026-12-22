add_executable(td_server src/main.cpp)
target_link_libraries(td_server PRIVATE td::core td::mapio td::options)
target_compile_definitions(td_server PRIVATE TD_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
