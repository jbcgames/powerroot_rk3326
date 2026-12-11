cmake_minimum_required(VERSION 3.24)

if(NOT TARGET fm2k_core)
  project(fm2k_audio_standalone LANGUAGES CXX)
  set(CMAKE_CXX_STANDARD 20)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
  option(FM2K_BUILD_TESTS "Build unit and integration tests" ON)
  get_filename_component(FM2K_ROOT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../.." ABSOLUTE)

  add_library(fm2k_core STATIC
    ${FM2K_ROOT_DIR}/src/core/binary_reader.cpp
    ${FM2K_ROOT_DIR}/src/core/crc32.cpp
    ${FM2K_ROOT_DIR}/src/core/path_resolver.cpp
    ${FM2K_ROOT_DIR}/src/core/rng.cpp
    ${FM2K_ROOT_DIR}/src/core/shift_jis.cpp
  )
  target_include_directories(fm2k_core PUBLIC ${FM2K_ROOT_DIR}/include)
  target_compile_options(fm2k_core PRIVATE -Wall -Wextra -Wpedantic)
else()
  set(FM2K_ROOT_DIR "${CMAKE_SOURCE_DIR}")
endif()

add_library(fm2k_audio STATIC
  ${CMAKE_CURRENT_SOURCE_DIR}/wav_decoder.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/bgm_streamer.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/audio_mixer.cpp
)
target_include_directories(fm2k_audio PUBLIC
  ${FM2K_ROOT_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}
)
target_link_libraries(fm2k_audio PUBLIC fm2k_core)
target_compile_options(fm2k_audio PRIVATE -Wall -Wextra -Wpedantic)

# Optional SDL2 audio output driver (separate target so headless sims stay SDL-free)
if(NOT SDL2_INCLUDE_DIR)
  find_path(SDL2_INCLUDE_DIR NAMES SDL.h PATH_SUFFIXES SDL2)
endif()
if(NOT SDL2_LIBRARY)
  find_library(SDL2_LIBRARY NAMES SDL2)
endif()

if(SDL2_INCLUDE_DIR AND SDL2_LIBRARY)
  add_library(fm2k_audio_sdl2 STATIC
    ${CMAKE_CURRENT_SOURCE_DIR}/sdl2_audio_output.cpp
  )
  target_include_directories(fm2k_audio_sdl2 PUBLIC
    ${FM2K_ROOT_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SDL2_INCLUDE_DIR}
  )
  target_link_libraries(fm2k_audio_sdl2 PUBLIC
    fm2k_audio
    ${SDL2_LIBRARY}
  )
  target_compile_options(fm2k_audio_sdl2 PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(FM2K_BUILD_TESTS)
  enable_testing()
  add_executable(test_audio ${FM2K_ROOT_DIR}/tests/test_audio.cpp)
  target_link_libraries(test_audio PRIVATE fm2k_audio)
  target_compile_options(test_audio PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_audio_tests COMMAND test_audio)
endif()
