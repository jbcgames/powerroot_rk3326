add_library(fm2k_vm STATIC
  script_vm.cpp
)
target_link_libraries(fm2k_vm PUBLIC fm2k_core fm2k_formats fm2k_input)
target_compile_options(fm2k_vm PRIVATE -Wall -Wextra -Wpedantic)
