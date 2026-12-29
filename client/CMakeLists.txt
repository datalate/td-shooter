add_executable(td_client
  src/main.cpp
  src/app.cpp
  src/assets.cpp
  src/audio.cpp
  src/hud.cpp
  src/input_mapper.cpp
  src/menu.cpp
  src/shop.cpp
  src/text.cpp
  src/vfx.cpp
  src/visibility.cpp
  src/gpu/gpu_device.cpp
  src/gpu/renderer.cpp
  src/gpu/shader.cpp
  src/gpu/sprite_batch.cpp
  src/gpu/triangle_batch.cpp
  src/gpu/texture.cpp)

# Third-party implementation TU: built without our strict warning set.
add_library(td_client_thirdparty STATIC src/stb_impl.cpp)
target_link_libraries(td_client_thirdparty PUBLIC stb)

target_include_directories(td_client PRIVATE src)
target_link_libraries(td_client PRIVATE td::core td::mapio td::netclient td::server td::options td_client_thirdparty SDL3::SDL3)
# Development fallback when assets/ is not next to the executable.
target_compile_definitions(td_client PRIVATE TD_SOURCE_ASSET_DIR="${CMAKE_SOURCE_DIR}/assets")

if(WIN32)
  set_target_properties(td_client PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release,MinSizeRel>)
  # Copy SDL3.dll next to the executable.
  add_custom_command(TARGET td_client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:td_client> $<TARGET_FILE_DIR:td_client>
    COMMAND_EXPAND_LISTS)
endif()

# Release archives ship the SDL3 shared library with td_client (next to it, or
# in the macOS bundle's Frameworks); this rpath lets it load that copy. (Added to CMake's build-tree rpath, so dev builds are
# unchanged.)
if(APPLE)
  # An .app bundle (td_client.app/Contents/MacOS/td_client): macOS only grants
  # Game Mode (fullscreen CPU/GPU priority, direct-to-display presentation, much
  # steadier frame pacing) to bundles whose Info.plist declares a game.
  # Release archives put libSDL3.0.dylib in Contents/Frameworks.
  set_target_properties(td_client PROPERTIES
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist"
    BUILD_RPATH "@executable_path/../Frameworks")
  # Display link for frame pacing (gpu/display_link.hpp). ARC; the __bridge cast
  # is a C-style cast by syntax, hence -Wno-old-style-cast for this file only.
  # (OBJCXX is enabled in the top-level CMakeLists.txt.)
  target_sources(td_client PRIVATE src/gpu/display_link_mac.mm)
  set_source_files_properties(src/gpu/display_link_mac.mm PROPERTIES
    COMPILE_OPTIONS "-fobjc-arc;-Wno-old-style-cast")
  target_link_libraries(td_client PRIVATE "-framework AppKit" "-framework QuartzCore")
elseif(UNIX)
  set_target_properties(td_client PROPERTIES BUILD_RPATH "$ORIGIN")
endif()
