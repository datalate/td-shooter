# Interface target carrying warnings/sanitizer flags for our own code only
# (third-party deps are not affected).
add_library(td_options INTERFACE)
add_library(td::options ALIAS td_options)

if(MSVC)
  target_compile_options(td_options INTERFACE /W4 /permissive- /Zc:__cplusplus /utf-8)
  if(TD_WARNINGS_AS_ERRORS)
    target_compile_options(td_options INTERFACE /WX)
  endif()
else()
  target_compile_options(td_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion
    -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual
    -Wnull-dereference -Wdouble-promotion -Wimplicit-fallthrough)
  if(TD_WARNINGS_AS_ERRORS)
    target_compile_options(td_options INTERFACE -Werror)
  endif()
  if(MINGW AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    # std::print's Windows console path (std::__open_terminal,
    # std::__write_to_terminal) lives in libstdc++'s experimental archive.
    target_link_libraries(td_options INTERFACE stdc++exp)
  endif()
  if(TD_SANITIZE)
    target_compile_options(td_options INTERFACE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(td_options INTERFACE -fsanitize=address,undefined)
  endif()
endif()
