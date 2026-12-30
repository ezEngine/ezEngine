glfw 3.3.7 taken from https://github.com/glfw/glfw

The CMakeScripts had to be changed a little so they are compatible with the ezEngine cmake scripts.

The X11 backend sets the initial fullscreen state before mapping a fullscreen window.
Otherwise the window manager may first constrain it to the desktop work area,
causing an incorrect initial framebuffer size and an extra swapchain recreation.

The Wayland backend is built when GLFW_USE_WAYLAND is enabled, which is controlled by EZ_LINUX_WINDOW_SYSTEM. The CMake scripts find its dependencies through
pkg-config and call wayland-scanner directly, so that extra-cmake-modules is not needed.

The Wayland backend initializes its timer file descriptors to -1. Otherwise glfwTerminate() closes file descriptor 0 when there is no mouse.
