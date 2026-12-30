ez_cmake_init()

ez_requires_qt()
ez_requires(EZ_3RDPARTY_ADS_SUPPORT)

# Get the name of this folder as the project name
get_filename_component(PROJECT_NAME ${CMAKE_CURRENT_SOURCE_DIR} NAME_WE)

ez_create_target(LIBRARY ${PROJECT_NAME})

target_link_libraries(${PROJECT_NAME}
  PUBLIC
  ToolsFoundation
  ads
  Core
)

ez_link_target_qt(TARGET ${PROJECT_NAME} COMPONENTS Core Gui Widgets Network Svg COPY_DLLS)

if(EZ_CMAKE_PLATFORM_LINUX AND GLFW_USE_WAYLAND)
  # Needed for QPlatformNativeInterface
  if(NOT TARGET Qt6::GuiPrivate)
    message(FATAL_ERROR "Building the editor with Wayland support requires the private headers of Qt. Install the package 'qt6-base-private-dev' or use './RunCMake.sh --setup'. To build for X11 instead, configure with -DEZ_LINUX_WINDOW_SYSTEM=X11.")
  endif()
  target_link_libraries(${PROJECT_NAME} PRIVATE Qt6::GuiPrivate)

  ez_link_target_wayland(${PROJECT_NAME}
    "unstable/pointer-constraints/pointer-constraints-unstable-v1.xml"
    "unstable/relative-pointer/relative-pointer-unstable-v1.xml"
  )
  target_compile_definitions(${PROJECT_NAME} PRIVATE BUILDSYSTEM_EDITOR_USES_WAYLAND)
endif()
