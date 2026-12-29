cmake_minimum_required(VERSION 3.25)
project(td_shooter VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(TD_BUILD_CLIENT   "Build the SDL3 client"           ON)
option(TD_BUILD_SERVER   "Build the headless server"       ON)
option(TD_BUILD_TESTS    "Build unit tests"                ON)
option(TD_WARNINGS_AS_ERRORS "Treat warnings as errors"    ON)
option(TD_SANITIZE       "Enable ASan + UBSan (GCC/Clang)" OFF)

# The client's display link (client/src/gpu/display_link_mac.mm) is Objective-C++.
# Enabled here, not in client/: CMake requires a language to be enabled in the
# top-most directory using it, otherwise generation can fail with "Missing
# variable CMAKE_OBJCXX_COMPILE_OBJECT" (seen on the macOS release CI).
if(APPLE AND TD_BUILD_CLIENT)
  enable_language(OBJCXX)
endif()

list(APPEND CMAKE_MODULE_PATH "${CMAKE_CURRENT_SOURCE_DIR}/cmake")
include(ProjectOptions)
include(Dependencies)
include(Shaders)

add_subdirectory(core)
add_subdirectory(mapio)
add_subdirectory(net)
add_subdirectory(netclient)
# Always: td_server_lib is used by the client (single player) and the tests;
# the td_server/td_bots executables are gated by TD_BUILD_SERVER inside.
add_subdirectory(server)

if(TD_BUILD_CLIENT)
  add_subdirectory(client)
endif()

if(TD_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()
