cmake_minimum_required(VERSION 3.24)
project(power_root_rk3326 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FM2K_TARGET_RK3326 "Build for RK3326 target (KMSDRM/GLES2)" OFF)
option(FM2K_BUILD_TESTS "Build unit and integration tests" ON)

find_path(SDL2_INCLUDE_DIR NAMES SDL.h PATH_SUFFIXES SDL2)
find_library(SDL2_LIBRARY NAMES SDL2)
if(NOT SDL2_INCLUDE_DIR OR NOT SDL2_LIBRARY)
  message(FATAL_ERROR "SDL2 headers or library not found")
endif()

find_path(GLES2_INCLUDE_DIR NAMES GLES2/gl2.h)
find_library(GLESv2_LIBRARY NAMES GLESv2)
if(NOT GLES2_INCLUDE_DIR OR NOT GLESv2_LIBRARY)
  message(FATAL_ERROR "OpenGL ES 2.0 headers or libGLESv2 not found")
endif()

# Core deterministic simulation utilities (zero SDL/GLES dependencies)
add_library(fm2k_core STATIC
  src/core/binary_reader.cpp
  src/core/crc32.cpp
  src/core/path_resolver.cpp
  src/core/rng.cpp
  src/core/shift_jis.cpp
)
target_include_directories(fm2k_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_options(fm2k_core PRIVATE -Wall -Wextra -Wpedantic)

# Smoke test preserved from Phase 1
add_executable(hello_rk3326
  src/platform/hello_rk3326.cpp
)
target_include_directories(hello_rk3326 PRIVATE
  ${SDL2_INCLUDE_DIR}
  ${GLES2_INCLUDE_DIR}
)
target_link_libraries(hello_rk3326 PRIVATE
  ${SDL2_LIBRARY}
  ${GLESv2_LIBRARY}
)
target_compile_options(hello_rk3326 PRIVATE -Wall -Wextra -Wpedantic)
if(FM2K_TARGET_RK3326)
  target_compile_definitions(hello_rk3326 PRIVATE FM2K_TARGET_RK3326=1)
endif()

if(FM2K_BUILD_TESTS)
  enable_testing()
  add_executable(test_core tests/test_core.cpp)
  target_link_libraries(test_core PRIVATE fm2k_core)
  target_compile_options(test_core PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_core_tests COMMAND test_core)
endif()

foreach(_mod formats input vm combat render audio parity app)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/src/${_mod}/CMakeLists.txt")
    add_subdirectory("src/${_mod}")
  endif()
endforeach()
