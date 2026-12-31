ez_cmake_init()

ez_requires_desktop()

# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(APPLICATION ${PROJECT_NAME})

ez_add_output_ez_prefix(${PROJECT_NAME})

target_link_libraries(${PROJECT_NAME}
  PRIVATE
  Texture
)

# only available, if there is a renderer for this platform
if(TARGET TextureGPU)
  target_link_libraries(${PROJECT_NAME}
    PRIVATE
    TextureGPU
  )

  ez_add_renderers(${PROJECT_NAME})
endif()
