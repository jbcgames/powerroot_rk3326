add_library(fm2k_input STATIC
  input_ring.cpp
  horsies_matcher.cpp
  command_recognizer.cpp
)
target_link_libraries(fm2k_input PUBLIC fm2k_core fm2k_formats)
target_compile_options(fm2k_input PRIVATE -Wall -Wextra -Wpedantic)

if(FM2K_BUILD_TESTS)
  add_executable(test_input ${CMAKE_SOURCE_DIR}/tests/test_input.cpp)
  target_link_libraries(test_input PRIVATE fm2k_input)
  target_compile_options(test_input PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_input_tests COMMAND test_input)
endif()
