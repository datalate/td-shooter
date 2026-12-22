add_library(td_net STATIC
  src/enet_transport.cpp
  src/loopback_transport.cpp
  src/protocol.cpp)
add_library(td::net ALIAS td_net)

target_include_directories(td_net PUBLIC include)
target_link_libraries(td_net PUBLIC td::core PRIVATE td::options enet)
target_compile_features(td_net PUBLIC cxx_std_23)
