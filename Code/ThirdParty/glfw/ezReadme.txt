glfw 3.3.7 taken from https://github.com/glfw/glfw

The CMakeScripts had to be changed a little so they are compatible with the ezEngine cmake scripts.

The X11 backend sets the initial fullscreen state before mapping a fullscreen window.
Otherwise the window manager may first constrain it to the desktop work area,
causing an incorrect initial framebuffer size and an extra swapchain recreation.