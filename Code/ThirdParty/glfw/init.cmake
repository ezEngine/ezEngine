######################################
### Glfw support
######################################

# On Linux glfw support is required
if(EZ_CMAKE_PLATFORM_LINUX)
  # On linux we want to use GLFW by default
  set (EZ_3RDPARTY_GLFW_SUPPORT ON CACHE BOOL "Use GLFW to manage windows and input")
  message(STATUS "Using GLFW by default")

  # GLFW 3.3 selects the window system at compile time. A Wayland build can't create windows on X11 and vice versa.
  ez_select_linux_window_system(EZ_USE_WAYLAND)
  set (GLFW_USE_WAYLAND ${EZ_USE_WAYLAND} CACHE INTERNAL "Controlled by EZ_LINUX_WINDOW_SYSTEM" FORCE)
else()
  # On all other platforms glfw support is not tested (but might work).
  set (EZ_3RDPARTY_GLFW_SUPPORT OFF CACHE BOOL "Use GLFW to manage windows and input")
  if (NOT EZ_CMAKE_PLATFORM_WINDOWS_DESKTOP)
    mark_as_advanced(FORCE EZ_3RDPARTY_GLFW_SUPPORT)
  endif()
endif()

