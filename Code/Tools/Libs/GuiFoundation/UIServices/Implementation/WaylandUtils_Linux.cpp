#include <GuiFoundation/GuiFoundationPCH.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX) && defined(BUILDSYSTEM_EDITOR_USES_WAYLAND)

#  include <GuiFoundation/UIServices/WaylandUtils_Linux.h>

#  include <QGuiApplication>
#  include <QPointer>
#  include <QWidget>
#  include <QWindow>
#  include <QtGui/private/qguiapplication_p.h>
#  include <QtGui/qpa/qplatformnativeinterface.h>

#  include <wayland-client.h>

namespace
{
  struct GlobalRequest
  {
    const wl_interface* m_pInterface = nullptr;
    ezUInt32 m_uiMinVersion = 0;
    ezUInt32 m_uiMaxVersion = 0;
    void* m_pResult = nullptr;
  };

  void OnGlobal(void* pData, wl_registry* pRegistry, uint32_t uiName, const char* szInterface, uint32_t uiVersion)
  {
    GlobalRequest& request = *static_cast<GlobalRequest*>(pData);
    if (request.m_pResult == nullptr && uiVersion >= request.m_uiMinVersion && ezStringUtils::IsEqual(szInterface, request.m_pInterface->name))
    {
      request.m_pResult = wl_registry_bind(pRegistry, uiName, request.m_pInterface, ezMath::Min<ezUInt32>(uiVersion, request.m_uiMaxVersion));
    }
  }

  void OnGlobalRemove(void* pData, wl_registry* pRegistry, uint32_t uiName) {}

  constexpr wl_registry_listener s_RegistryListener = {&OnGlobal, &OnGlobalRemove};

  /// Used while waiting for the compositor. Waiting on the default queue would dispatch events to Qt, at a point where it doesn't expect any.
  wl_event_queue* GetInitializationQueue()
  {
    static wl_event_queue* s_pQueue = nullptr;
    static ezUInt32 s_uiConnectionID = 0;

    if (s_uiConnectionID != ezQtWaylandUtils::GetConnectionID())
    {
      s_uiConnectionID = ezQtWaylandUtils::GetConnectionID();
      s_pQueue = wl_display_create_queue(ezQtWaylandUtils::GetDisplay());
    }
    return s_pQueue;
  }
} // namespace

bool ezQtWaylandUtils::IsWayland()
{
  static const bool s_bIsWayland = qApp->nativeInterface<QNativeInterface::QWaylandApplication>() != nullptr;
  return s_bIsWayland;
}

wl_display* ezQtWaylandUtils::GetDisplay()
{
  return qApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display();
}

ezUInt32 ezQtWaylandUtils::GetConnectionID()
{
  // Comparing addresses is not enough, a new object can get the address of the previous one. QPointer is reset when the object is destroyed.
  static QPointer<QCoreApplication> s_pApplication;
  static ezUInt32 s_uiConnectionID = 0;

  if (s_pApplication != qApp)
  {
    s_pApplication = qApp;
    ++s_uiConnectionID;
  }
  return s_uiConnectionID;
}

wl_pointer* ezQtWaylandUtils::GetPointer()
{
  auto* pApp = qApp->nativeInterface<QNativeInterface::QWaylandApplication>();
  return pApp->lastInputSeat() != nullptr ? pApp->pointer() : nullptr;
}

wl_surface* ezQtWaylandUtils::GetSurface(const QWidget* pWidget)
{
  const QWidget* pNativeWidget = pWidget->windowHandle() != nullptr ? pWidget : pWidget->nativeParentWidget();
  if (pNativeWidget == nullptr || pNativeWidget->windowHandle() == nullptr || pNativeWidget->windowHandle()->handle() == nullptr)
    return nullptr;

  return static_cast<wl_surface*>(QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", pNativeWidget->windowHandle()));
}

wl_surface* ezQtWaylandUtils::GetPointerSurface()
{
  QWindow* pWindow = QGuiApplicationPrivate::currentMouseWindow;
  if (pWindow == nullptr || pWindow->handle() == nullptr)
    return nullptr;

  return static_cast<wl_surface*>(QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", pWindow));
}

void* ezQtWaylandUtils::BindGlobal(const wl_interface* pInterface, ezUInt32 uiMinVersion, ezUInt32 uiMaxVersion)
{
  wl_display* pDisplay = GetDisplay();
  wl_event_queue* pQueue = GetInitializationQueue();

  wl_display* pDisplayWrapper = static_cast<wl_display*>(wl_proxy_create_wrapper(pDisplay));
  wl_proxy_set_queue(reinterpret_cast<wl_proxy*>(pDisplayWrapper), pQueue);
  wl_registry* pRegistry = wl_display_get_registry(pDisplayWrapper);
  wl_proxy_wrapper_destroy(pDisplayWrapper);

  GlobalRequest request;
  request.m_pInterface = pInterface;
  request.m_uiMinVersion = uiMinVersion;
  request.m_uiMaxVersion = uiMaxVersion;
  wl_registry_add_listener(pRegistry, &s_RegistryListener, &request);
  wl_display_roundtrip_queue(pDisplay, pQueue);
  wl_registry_destroy(pRegistry);

  return request.m_pResult;
}

void ezQtWaylandUtils::FinishInitialization(void* pGlobal)
{
  wl_display_roundtrip_queue(GetDisplay(), GetInitializationQueue());
  wl_proxy_set_queue(static_cast<wl_proxy*>(pGlobal), nullptr);
}

void ezQtWaylandUtils::Flush()
{
  wl_display_flush(GetDisplay());
}

#endif
