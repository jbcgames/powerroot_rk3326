add_library(fm2k_combat STATIC
  combat_engine.cpp
)
target_link_libraries(fm2k_combat PUBLIC fm2k_vm)
target_compile_options(fm2k_combat PRIVATE -Wall -Wextra -Wpedantic)

if(FM2K_BUILD_TESTS)
  add_executable(test_vm_combat ${CMAKE_SOURCE_DIR}/tests/test_vm_combat.cpp)
  target_link_libraries(test_vm_combat PRIVATE fm2k_combat)
  target_compile_options(test_vm_combat PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_vm_combat_tests COMMAND test_vm_combat)
endif()
