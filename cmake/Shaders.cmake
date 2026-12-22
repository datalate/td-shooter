# Offline shader compilation: GLSL -> SPIR-V (glslangValidator) -> MSL (SPIRV-Cross).
# Outputs are written into assets/shaders/ in the source tree and committed, so
# normal builds (and macOS/Windows users) need no shader tooling.
#
#   cmake --preset debug -DTD_COMPILE_SHADERS=ON
#   cmake --build --preset debug --target td_shaders

option(TD_COMPILE_SHADERS "Add the td_shaders target (needs glslangValidator)" OFF)
if(NOT TD_COMPILE_SHADERS)
  return()
endif()

find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)

set(SPIRV_CROSS_CLI ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_TESTS OFF CACHE BOOL "" FORCE)
set(SPIRV_CROSS_SKIP_INSTALL ON CACHE BOOL "" FORCE)
set(SPIRV_CROSS_ENABLE_C_API OFF CACHE BOOL "" FORCE)
FetchContent_Declare(spirv_cross
  GIT_REPOSITORY https://github.com/KhronosGroup/SPIRV-Cross.git
  GIT_TAG        vulkan-sdk-1.4.370.0
  GIT_SHALLOW    TRUE
  EXCLUDE_FROM_ALL)
FetchContent_MakeAvailable(spirv_cross)

set(_shader_src_dir "${CMAKE_SOURCE_DIR}/shaders/src")
set(_shader_out_dir "${CMAKE_SOURCE_DIR}/assets/shaders")
file(GLOB _shader_sources CONFIGURE_DEPENDS "${_shader_src_dir}/*.vert" "${_shader_src_dir}/*.frag")

set(_outputs "")
foreach(src IN LISTS _shader_sources)
  get_filename_component(name "${src}" NAME)
  set(spv "${_shader_out_dir}/${name}.spv")
  set(msl "${_shader_out_dir}/${name}.msl")
  add_custom_command(
    OUTPUT "${spv}" "${msl}"
    COMMAND "${GLSLANG_VALIDATOR}" -V --target-env vulkan1.0 "${src}" -o "${spv}"
    COMMAND spirv-cross "${spv}" --msl --msl-version 20100 --output "${msl}"
    DEPENDS "${src}" spirv-cross
    COMMENT "Compiling shader ${name}"
    VERBATIM)
  list(APPEND _outputs "${spv}" "${msl}")
endforeach()

add_custom_target(td_shaders DEPENDS ${_outputs})
