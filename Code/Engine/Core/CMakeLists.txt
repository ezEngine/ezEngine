ez_cmake_init()



# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(LIBRARY ${PROJECT_NAME})

ez_enable_strict_warnings(${PROJECT_NAME})

target_link_libraries(${PROJECT_NAME}
  PUBLIC
  Foundation
  Texture
  meshoptimizer
)

if (EZ_3RDPARTY_LUA_SUPPORT)

  target_link_libraries(${PROJECT_NAME}
    PUBLIC
    Lua
  )

endif()

if(EZ_3RDPARTY_GLFW_SUPPORT)

  target_link_libraries(${PROJECT_NAME} PRIVATE glfw)

  if(EZ_CMAKE_PLATFORM_LINUX AND GLFW_USE_WAYLAND)
    target_compile_definitions(${PROJECT_NAME} PRIVATE BUILDSYSTEM_GLFW_USES_WAYLAND)
  endif()

endif()
