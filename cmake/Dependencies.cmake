include(FetchContent)

# Prefer a system/package-manager install when available (fast configure),
# otherwise fetch a pinned release from source.
if(TD_BUILD_CLIENT)
  set(SDL_SHARED ON  CACHE BOOL "" FORCE)
  set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  FetchContent_Declare(SDL3
    GIT_REPOSITORY https://github.com/libsdl-org/SDL.git
    GIT_TAG        release-3.4.8
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS 3.2 CONFIG)
  FetchContent_MakeAvailable(SDL3)
endif()

if(TD_BUILD_TESTS)
  FetchContent_Declare(doctest
    GIT_REPOSITORY https://github.com/doctest/doctest.git
    GIT_TAG        v2.5.3
    GIT_SHALLOW    TRUE
    FIND_PACKAGE_ARGS 2.4 CONFIG)
  FetchContent_MakeAvailable(doctest)
endif()
