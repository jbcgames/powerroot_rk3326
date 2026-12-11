add_library(fm2k_app_core STATIC
  game_session.cpp
  demo_runner.cpp
)
target_include_directories(fm2k_app_core PUBLIC
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/src/render
  ${CMAKE_SOURCE_DIR}/src/audio
)
target_link_libraries(fm2k_app_core PUBLIC
  fm2k_combat
  fm2k_render
  fm2k_audio
)
target_compile_options(fm2k_app_core PRIVATE -Wall -Wextra -Wpedantic)

if(TARGET fm2k_render_gles2 AND TARGET fm2k_audio_sdl2)
  add_executable(powerroot3
    main.cpp
  )
  target_link_libraries(powerroot3 PRIVATE
    fm2k_app_core
    fm2k_render_gles2
    fm2k_audio_sdl2
  )
  target_compile_options(powerroot3 PRIVATE -Wall -Wextra -Wpedantic)
  if(FM2K_TARGET_RK3326)
    target_compile_definitions(powerroot3 PRIVATE FM2K_TARGET_RK3326=1)
  endif()
endif()

if(FM2K_BUILD_TESTS)
  add_executable(test_app_flow ${CMAKE_SOURCE_DIR}/tests/test_app_flow.cpp)
  target_link_libraries(test_app_flow PRIVATE fm2k_app_core)
  target_compile_options(test_app_flow PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_app_flow_tests COMMAND test_app_flow)
endif()

add_executable(portmaster_installer
  portmaster_installer.cpp
)
target_compile_options(portmaster_installer PRIVATE -Wall -Wextra -Wpedantic)
