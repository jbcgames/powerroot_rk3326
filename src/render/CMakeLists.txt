add_library(fm2k_render STATIC
  software_renderer.cpp
  font_renderer.cpp
)
target_include_directories(fm2k_render PUBLIC
  ${CMAKE_SOURCE_DIR}/include
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_SOURCE_DIR}/third_party/stb
)
target_link_libraries(fm2k_render PUBLIC
  fm2k_core
  fm2k_formats
)
target_compile_options(fm2k_render PRIVATE -Wall -Wextra -Wpedantic)

if(SDL2_INCLUDE_DIR AND SDL2_LIBRARY AND GLES2_INCLUDE_DIR AND GLESv2_LIBRARY)
  add_library(fm2k_render_gles2 STATIC
    gles2_presenter.cpp
  )
  target_include_directories(fm2k_render_gles2 PUBLIC
    ${CMAKE_SOURCE_DIR}/include
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SDL2_INCLUDE_DIR}
    ${GLES2_INCLUDE_DIR}
  )
  target_link_libraries(fm2k_render_gles2 PUBLIC
    fm2k_render
    ${SDL2_LIBRARY}
    ${GLESv2_LIBRARY}
  )
  target_compile_options(fm2k_render_gles2 PRIVATE -Wall -Wextra -Wpedantic)
  if(FM2K_TARGET_RK3326)
    target_compile_definitions(fm2k_render_gles2 PRIVATE FM2K_TARGET_RK3326=1)
  endif()

  add_executable(render_rk3326_preview
    render_rk3326_preview.cpp
  )
  target_link_libraries(render_rk3326_preview PRIVATE fm2k_render_gles2)
  target_compile_options(render_rk3326_preview PRIVATE -Wall -Wextra -Wpedantic)
endif()

if(FM2K_BUILD_TESTS)
  add_executable(test_render ${CMAKE_SOURCE_DIR}/tests/test_render.cpp)
  target_link_libraries(test_render PRIVATE fm2k_render)
  target_compile_options(test_render PRIVATE -Wall -Wextra -Wpedantic)
  add_test(NAME fm2k_render_tests COMMAND test_render)
endif()
