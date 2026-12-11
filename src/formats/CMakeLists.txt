add_library(fm2k_formats STATIC
  rle.cpp
  sprite_cache.cpp
  asset_loader.cpp
)
target_link_libraries(fm2k_formats PUBLIC fm2k_core)
target_compile_options(fm2k_formats PRIVATE -Wall -Wextra -Wpedantic)

if(FM2K_BUILD_TESTS)
  add_executable(test_formats ${CMAKE_SOURCE_DIR}/tests/test_formats.cpp)
  target_link_libraries(test_formats PRIVATE fm2k_formats)
  target_compile_options(test_formats PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_formats_tests COMMAND test_formats)
endif()
