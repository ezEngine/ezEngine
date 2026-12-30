#include <GuiFoundation/GuiFoundationPCH.h>

#include <GuiFoundation/Widgets/MouseLock.h>

#include <QCursor>

#if EZ_ENABLED(EZ_PLATFORM_LINUX) && defined(BUILDSYSTEM_EDITOR_USES_WAYLAND)

#  include <GuiFoundation/UIServices/WaylandUtils_Linux.h>

#  include <QApplication>
#  include <QMouseEvent>
#  include <QPointer>
#  include <QTimer>
#  include <QWidget>

#  include <wayland-pointer-constraints-unstable-v1-client-protocol.h>
#  include <wayland-relative-pointer-unstable-v1-client-protocol.h>

namespace
{
  struct MouseLockState
  {
    ezUInt32 m_uiConnectionID = 0;
    zwp_pointer_constraints_v1* m_pConstraints = nullptr;
    zwp_relative_pointer_manager_v1* m_pRelativePointerManager = nullptr;
    QPointer<QWidget> m_pReceiver;
    zwp_locked_pointer_v1* m_pLockedPointer = nullptr;
    zwp_relative_pointer_v1* m_pRelativePointer = nullptr;
    bool m_bLocked = false;         ///< Set when the compositor has confirmed the lock.
    bool m_bEventScheduled = false; ///< Mice can report movement much more often than it is useful to update the UI, so this is combined into one event.
    QPointF m_VirtualPos;
  };

  MouseLockState s_MouseLock;

  void SendMouseMoveEvent()
  {
    s_MouseLock.m_bEventScheduled = false;

    if (!s_MouseLock.m_bLocked || s_MouseLock.m_pReceiver == nullptr)
      return;

    QWidget* pReceiver = s_MouseLock.m_pReceiver;
    QMouseEvent event(QEvent::MouseMove, pReceiver->mapFromGlobal(s_MouseLock.m_VirtualPos), s_MouseLock.m_VirtualPos, Qt::NoButton, QGuiApplication::mouseButtons(), QGuiApplication::keyboardModifiers());
    QApplication::sendEvent(pReceiver, &event);
  }

  void OnRelativeMotion(void* pData, zwp_relative_pointer_v1* pPointer, uint32_t uiTimeHi, uint32_t uiTimeLo, wl_fixed_t dx, wl_fixed_t dy, wl_fixed_t dxUnaccelerated, wl_fixed_t dyUnaccelerated)
  {
    // As long as the mouse is not locked, Qt still sends regular mouse move events.
    if (!s_MouseLock.m_bLocked)
      return;

    s_MouseLock.m_VirtualPos += QPointF(wl_fixed_to_double(dx), wl_fixed_to_double(dy));

    if (!s_MouseLock.m_bEventScheduled)
    {
      s_MouseLock.m_bEventScheduled = true;
      QTimer::singleShot(0, qApp, &SendMouseMoveEvent);
    }
  }

  void OnLocked(void* pData, zwp_locked_pointer_v1* pPointer)
  {
    s_MouseLock.m_VirtualPos = QCursor::pos();
    s_MouseLock.m_bLocked = true;
  }

  void OnUnlocked(void* pData, zwp_locked_pointer_v1* pPointer)
  {
    s_MouseLock.m_bLocked = false;
  }

  constexpr zwp_relative_pointer_v1_listener s_RelativePointerListener = {&OnRelativeMotion};
  constexpr zwp_locked_pointer_v1_listener s_LockedPointerListener = {&OnLocked, &OnUnlocked};

  void* BindInputGlobal(const wl_interface* pInterface)
  {
    void* pGlobal = ezQtWaylandUtils::BindGlobal(pInterface, 1, 1);
    if (pGlobal != nullptr)
      ezQtWaylandUtils::FinishInitialization(pGlobal);
    return pGlobal;
  }

  /// Everything that was created through the connection of a previous QApplication is not valid anymore.
  void UpdateConnection()
  {
    if (s_MouseLock.m_uiConnectionID == ezQtWaylandUtils::GetConnectionID())
      return;

    s_MouseLock = MouseLockState();
    s_MouseLock.m_uiConnectionID = ezQtWaylandUtils::GetConnectionID();
    s_MouseLock.m_pConstraints = static_cast<zwp_pointer_constraints_v1*>(BindInputGlobal(&zwp_pointer_constraints_v1_interface));
    s_MouseLock.m_pRelativePointerManager = static_cast<zwp_relative_pointer_manager_v1*>(BindInputGlobal(&zwp_relative_pointer_manager_v1_interface));
  }
} // namespace

bool ezQtMouseLock::CanSetCursorPosition()
{
  return !ezQtWaylandUtils::IsWayland();
}

void ezQtMouseLock::Lock(QWidget* pReceiver)
{
  if (!ezQtWaylandUtils::IsWayland())
    return;

  Unlock();

  if (s_MouseLock.m_pConstraints == nullptr || s_MouseLock.m_pRelativePointerManager == nullptr)
  {
    ezLog::Warning("The Wayland compositor doesn't support locking the mouse cursor. Mouse movement will stop at the screen borders.");
    return;
  }

  // The compositor ignores the lock on any other surface.
  wl_surface* pSurface = ezQtWaylandUtils::GetPointerSurface();
  wl_pointer* pPointer = ezQtWaylandUtils::GetPointer();

  if (pSurface == nullptr || pPointer == nullptr)
    return;

  s_MouseLock.m_pReceiver = pReceiver;

  s_MouseLock.m_pRelativePointer = zwp_relative_pointer_manager_v1_get_relative_pointer(s_MouseLock.m_pRelativePointerManager, pPointer);
  zwp_relative_pointer_v1_add_listener(s_MouseLock.m_pRelativePointer, &s_RelativePointerListener, nullptr);

  s_MouseLock.m_pLockedPointer = zwp_pointer_constraints_v1_lock_pointer(s_MouseLock.m_pConstraints, pSurface, pPointer, nullptr, ZWP_POINTER_CONSTRAINTS_V1_LIFETIME_PERSISTENT);
  zwp_locked_pointer_v1_add_listener(s_MouseLock.m_pLockedPointer, &s_LockedPointerListener, nullptr);

  ezQtWaylandUtils::Flush();
}

void ezQtMouseLock::Unlock()
{
  if (!ezQtWaylandUtils::IsWayland())
    return;

  UpdateConnection();

  if (s_MouseLock.m_pLockedPointer != nullptr)
  {
    zwp_locked_pointer_v1_destroy(s_MouseLock.m_pLockedPointer);
    s_MouseLock.m_pLockedPointer = nullptr;
  }

  if (s_MouseLock.m_pRelativePointer != nullptr)
  {
    zwp_relative_pointer_v1_destroy(s_MouseLock.m_pRelativePointer);
    s_MouseLock.m_pRelativePointer = nullptr;
    ezQtWaylandUtils::Flush();
  }

  s_MouseLock.m_bLocked = false;
  s_MouseLock.m_pReceiver = nullptr;
}

QPoint ezQtMouseLock::GetGlobalPos()
{
  return s_MouseLock.m_bLocked ? s_MouseLock.m_VirtualPos.toPoint() : QCursor::pos();
}

#else

bool ezQtMouseLock::CanSetCursorPosition()
{
  return true;
}

void ezQtMouseLock::Lock(QWidget* pReceiver)
{
  EZ_IGNORE_UNUSED(pReceiver);
}

void ezQtMouseLock::Unlock()
{
}

QPoint ezQtMouseLock::GetGlobalPos()
{
  return QCursor::pos();
}

#endif
