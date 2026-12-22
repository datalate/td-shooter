add_executable(td_server src/main.cpp)
target_link_libraries(td_server PRIVATE td::core td::options)
