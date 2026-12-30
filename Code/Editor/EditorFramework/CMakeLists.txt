ez_cmake_init()

ez_requires_editor()

# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(LIBRARY ${PROJECT_NAME})

ez_link_target_qt(TARGET ${PROJECT_NAME} COMPONENTS Core Gui Widgets Svg)

target_link_libraries(${PROJECT_NAME}
  PUBLIC
  ToolsFoundation
  GuiFoundation
  EditorEngineProcessFramework
)

if(EZ_CMAKE_PLATFORM_LINUX AND GLFW_USE_WAYLAND)
  ez_link_target_wayland(${PROJECT_NAME} "stable/linux-dmabuf/linux-dmabuf-v1.xml")
  target_compile_definitions(${PROJECT_NAME} PRIVATE BUILDSYSTEM_EDITOR_USES_WAYLAND)
endif()
