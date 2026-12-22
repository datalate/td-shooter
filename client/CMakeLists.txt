add_executable(td_client
  src/main.cpp
  src/app.cpp
  src/gpu/gpu_device.cpp)

target_include_directories(td_client PRIVATE src)
target_link_libraries(td_client PRIVATE td::core td::options SDL3::SDL3)

if(WIN32)
  set_target_properties(td_client PROPERTIES WIN32_EXECUTABLE $<CONFIG:Release,MinSizeRel>)
  # Copy SDL3.dll next to the executable.
  add_custom_command(TARGET td_client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:td_client> $<TARGET_FILE_DIR:td_client>
    COMMAND_EXPAND_LISTS)
elseif(APPLE)
  set_target_properties(td_client PROPERTIES MACOSX_BUNDLE OFF)
endif()
