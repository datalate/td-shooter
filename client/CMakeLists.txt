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

# Release archives ship the SDL3 shared library next to td_client; this rpath
# lets it load that copy. (Added to CMake's build-tree rpath, so dev builds are
# unchanged.)
if(APPLE)
  set_target_properties(td_client PROPERTIES BUILD_RPATH "@executable_path")
  # Embedded Info.plist: marks the bare executable as a game so fullscreen gets
  # Game Mode (see the plist). Survives strip and the ad hoc re-sign in CI.
  set(TD_CLIENT_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/macos/Info.plist")
  target_link_options(td_client PRIVATE "LINKER:-sectcreate,__TEXT,__info_plist,${TD_CLIENT_PLIST}")
  set_property(TARGET td_client APPEND PROPERTY LINK_DEPENDS "${TD_CLIENT_PLIST}")
elseif(UNIX)
  set_target_properties(td_client PROPERTIES BUILD_RPATH "$ORIGIN")
endif()
