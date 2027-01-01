#pragma once

#include <GuiFoundation/GuiFoundationDLL.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)

class QWidget;
struct wl_display;
struct wl_interface;
struct wl_pointer;
struct wl_surface;

/// Access to the Wayland connection of Qt, for features that Qt doesn't expose.
///
/// Only available in builds that have Wayland support enabled. All functions have to be called on the main thread.
/// Events for Wayland objects are dispatched by the Qt event loop.
class EZ_GUIFOUNDATION_DLL ezQtWaylandUtils
{
public:
  /// Returns true if Qt currently uses Wayland. If this is false, no other function may be called.
  static bool IsWayland();

  static wl_display* GetDisplay();

  /// Returns a number that changes whenever the QApplication is recreated, for example between two unit tests.
  ///
  /// Every QApplication has its own connection. Wayland objects that are stored longer than that must not be used anymore, not even to destroy them.
  static ezUInt32 GetConnectionID();

  /// Returns the pointer of the seat that the last input came from. May be null.
  static wl_pointer* GetPointer();

  /// Returns the surface that the widget is displayed on. This is the surface of the closest parent widget that has its own one.
  ///
  /// May be null, if the widget was not shown yet. The surface can change when the widget is hidden and shown again, so don't store it.
  static wl_surface* GetSurface(const QWidget* pWidget);

  /// Returns the surface that the mouse pointer is currently on. May be null.
  ///
  /// This is not necessarily the surface of the widget below the mouse. A surface without an image, for example, doesn't get any input.
  static wl_surface* GetPointerSurface();

  /// Creates an object for one of the global interfaces of the compositor. Returns null if the compositor doesn't support the interface or only an older version.
  ///
  /// FinishInitialization() has to be called afterwards. Before that no events are dispatched, neither for the object nor for other objects that are created with it.
  static void* BindGlobal(const wl_interface* pInterface, ezUInt32 uiMinVersion, ezUInt32 uiMaxVersion);

  /// Waits until the compositor has sent all initial events for an object from BindGlobal() and calls the listener for them.
  static void FinishInitialization(void* pGlobal);

  /// Sends all requests to the compositor.
  static void Flush();
};

#endif
