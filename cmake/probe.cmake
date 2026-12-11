foreach(_p
  "/opt/rk3326-sysroot"
  "/opt/rk3326-sysroot/usr/include"
  "/opt/rk3326-sysroot/usr/include/SDL2/SDL.h"
  "/usr/include/SDL2/SDL.h"
  "/usr/include/GLES2/gl2.h"
  "/usr/lib/aarch64-linux-gnu/libSDL2.so"
  "/usr/lib/aarch64-linux-gnu/libGLESv2.so"
)
  if(EXISTS "${_p}")
    message(STATUS "EXISTS: ${_p}")
  else()
    message(STATUS "MISSING: ${_p}")
  endif()
endforeach()
message(FATAL_ERROR "Probe done")
