add_library(fm2k_parity STATIC
  parity_serializer.cpp
  trace_io.cpp
)
target_link_libraries(fm2k_parity PUBLIC fm2k_core fm2k_formats)
target_compile_options(fm2k_parity PRIVATE -Wall -Wextra -Wpedantic)

if(FM2K_BUILD_TESTS)
  add_executable(test_parity ${CMAKE_SOURCE_DIR}/tests/test_parity.cpp)
  target_link_libraries(test_parity PRIVATE fm2k_parity)
  target_compile_options(test_parity PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_parity_tests COMMAND test_parity)
endif()

if(TARGET fm2k_vm AND TARGET fm2k_combat AND TARGET fm2k_input)
  add_executable(fm2k_headless headless_main.cpp)
  target_link_libraries(fm2k_headless PRIVATE
    fm2k_parity
    fm2k_combat
    fm2k_vm
    fm2k_input
    fm2k_formats
    fm2k_core
  )
  option(FM2K_HEADLESS_WITH_RENDER "Link fm2k_render into fm2k_headless" ON)
  if(FM2K_HEADLESS_WITH_RENDER AND TARGET fm2k_render)
    target_compile_definitions(fm2k_headless PRIVATE FM2K_HAS_RENDER=1)
    target_link_libraries(fm2k_headless PRIVATE fm2k_render)
  endif()
  target_compile_options(fm2k_headless PRIVATE -Wall -Wextra -Wpedantic)
endif()
