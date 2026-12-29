include(FetchContent)

# Prefer a system/package-manager install when available (fast configure),
# otherwise fetch a pinned release from source. Git deps are pinned to commit
# SHAs (tag in the comment); no GIT_SHALLOW, since a shallow clone can't take a SHA.
if(TD_BUILD_CLIENT)
  set(SDL_SHARED ON  CACHE BOOL "" FORCE)
  set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        4efb4a0d95e8187a77f2574d197e6843e483c5bf # release-3.4.22
    SYSTEM # fetched headers must not trip our -Werror set (system installs don't)
    FIND_PACKAGE_ARGS 3.2 CONFIG)
  FetchContent_MakeAvailable(SDL3)
endif()

if(TD_BUILD_TESTS)
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG        2d0a9359a60c51affe2a9bebb1be1dca47868151 # v2.5.3
    SYSTEM
    FIND_PACKAGE_ARGS 2.4 CONFIG)
  FetchContent_MakeAvailable(doctest)
endif()

if(TD_BUILD_CLIENT)
  # stb has no CMake build; MakeAvailable just downloads it.
  FetchContent_Declare(stb
    GIT_REPOSITORY https://github.com/nothings/stb.git
    GIT_TAG        21866938dc8288aec83f31bb02e655a0d3847cd7)
  FetchContent_MakeAvailable(stb)
  add_library(stb INTERFACE)
  target_include_directories(stb SYSTEM INTERFACE "${stb_SOURCE_DIR}")
endif()

# JSON for Tiled maps (used by the SDL-free mapio library, shared by client and server).
FetchContent_Declare(nlohmann_json
  URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
  URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
  SYSTEM
  FIND_PACKAGE_ARGS 3.11 CONFIG)
FetchContent_MakeAvailable(nlohmann_json)

# ENet: UDP transport for multiplayer. Only net/src/enet_transport.cpp sees it.
# Built with its own flags (not our strict warning set).
FetchContent_Declare(enet
  GIT_REPOSITORY https://github.com/lsalzman/enet.git
  GIT_TAG        2662c0de09e36f2a2030ccc2c528a3e4c9e8138a) # v1.3.18
FetchContent_MakeAvailable(enet)
target_include_directories(enet SYSTEM INTERFACE "${enet_SOURCE_DIR}/include")
# ENet's CMakeLists links these itself on MinGW, with the plain (keyword-less)
# signature, so we must not use INTERFACE here; elsewhere on Windows (MSVC) add them.
if(WIN32 AND NOT MINGW)
  target_link_libraries(enet ws2_32 winmm)
endif()
