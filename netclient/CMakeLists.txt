# SDL-free client netcode: prediction, reconciliation, clock sync and
# interpolation. Used by the game client, td_bots and the tests.
add_library(td_netclient STATIC
  src/net_client.cpp
  src/prediction.cpp)
add_library(td::netclient ALIAS td_netclient)

target_include_directories(td_netclient PUBLIC include)
target_link_libraries(td_netclient PUBLIC td::core td::net PRIVATE td::options)
target_compile_features(td_netclient PUBLIC cxx_std_23)
