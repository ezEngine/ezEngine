#pragma once

#include <GuiFoundation/GuiFoundationDLL.h>

#include <QPoint>

class QWidget;

/// Allows infinite mouse movement on platforms where an application can't change the position of the mouse cursor.
///
/// Usually this is done by moving the cursor to the other side of the screen with QCursor::setPos(), once it reaches the border.
/// Wayland doesn't allow that. There the cursor can only be locked in place, after which the application gets relative movement.
/// While the mouse is locked, this class converts that movement into regular mouse move events with a virtual position, which isn't restricted to the screen.
///
/// Code that may run while the mouse is locked has to use GetGlobalPos() instead of QCursor::pos().
class EZ_GUIFOUNDATION_DLL ezQtMouseLock
{
public:
  /// Whether QCursor::setPos() works. If so, Lock() has no effect.
  static bool CanSetCursorPosition();

  /// Locks the mouse cursor at its current position. The mouse cursor should be over the widget and a mouse button be pressed.
  ///
  /// pReceiver gets the mouse move events. The lock is only an attempt, the compositor may refuse it, in which case the regular mouse move events continue.
  static void Lock(QWidget* pReceiver);

  /// Does nothing if the mouse isn't locked. The mouse cursor stays where it was when it was locked.
  static void Unlock();

  /// Returns the virtual mouse position, if the mouse is locked, otherwise the same as QCursor::pos().
  static QPoint GetGlobalPos();
};
