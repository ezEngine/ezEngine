ez_cmake_init()

ez_requires_renderer()

# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(APPLICATION ${PROJECT_NAME})

target_link_libraries(${PROJECT_NAME}
  PUBLIC
  TestFramework
  RendererCore
  TextureGPU
)

if(EZ_CMAKE_PLATFORM_ANDROID)
  add_custom_target(${PROJECT_NAME}PackageData
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${EZ_ROOT}/Output/ShaderCache/VULKAN/ ${CMAKE_CURRENT_BINARY_DIR}/package/Assets/Output/ShaderCache/VULKAN/
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${EZ_ROOT}/Data/UnitTests/RendererTest/ ${CMAKE_CURRENT_BINARY_DIR}/package/Assets/Data/UnitTests/RendererTest/
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${EZ_ROOT}/Data/UnitTests/SharedData/ ${CMAKE_CURRENT_BINARY_DIR}/package/Assets/Data/UnitTests/SharedData/
    COMMAND ${CMAKE_COMMAND} -E copy_directory
      ${EZ_ROOT}/Data/Base/Shaders/ ${CMAKE_CURRENT_BINARY_DIR}/package/Assets/Data/Base/Shaders/)
  add_dependencies(${PROJECT_NAME} ${PROJECT_NAME}PackageData)
endif()

ez_add_renderers(${PROJECT_NAME})

ez_ci_add_test(${PROJECT_NAME} NEEDS_HW_ACCESS)

