#include <EditorFramework/EditorFrameworkPCH.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX) && defined(BUILDSYSTEM_EDITOR_USES_WAYLAND)

#  include <EditorEngineProcessFramework/EngineProcess/EngineProcessMessages.h>
#  include <EditorFramework/Assets/AssetDocument.h>
#  include <EditorFramework/DocumentWindow/EngineDocumentWindow.moc.h>
#  include <EditorFramework/DocumentWindow/EngineViewWidget.moc.h>
#  include <EditorFramework/DocumentWindow/Implementation/Linux/WaylandViewport_Linux.h>
#  include <GuiFoundation/UIServices/WaylandUtils_Linux.h>

#  include <QApplication>
#  include <QIcon>
#  include <QMouseEvent>
#  include <QPainter>
#  include <QPointer>
#  include <QRasterWindow>
#  include <QSocketNotifier>

#  include <errno.h>
#  include <poll.h>
#  include <sys/syscall.h>
#  include <unistd.h>

#  include <wayland-client.h>
#  include <wayland-linux-dmabuf-v1-client-protocol.h>

namespace
{
  // DRM_FORMAT_XBGR8888, has to match ezSharedImagePresenter::DrmFormat.
  constexpr ezUInt32 DrmFormat = 0x34324258;

  /// The compositor only asks for new frames while the viewport is visible. If it doesn't for this long, the image is displayed anyway,
  /// so that it is up to date when the viewport becomes visible again.
  constexpr ezInt32 FrameCallbackTimeoutMS = 100;

  struct DmaBufInterface
  {
    zwp_linux_dmabuf_v1* m_pDmaBuf = nullptr;
    ezHybridArray<ezUInt64, 16> m_Modifiers;
  };

  void OnDmaBufFormat(void* pData, zwp_linux_dmabuf_v1* pDmaBuf, uint32_t uiFormat) {}

  void OnDmaBufModifier(void* pData, zwp_linux_dmabuf_v1* pDmaBuf, uint32_t uiFormat, uint32_t uiModifierHi, uint32_t uiModifierLo)
  {
    const ezUInt64 uiModifier = (static_cast<ezUInt64>(uiModifierHi) << 32) | uiModifierLo;
    constexpr ezUInt64 uiInvalidModifier = 0x00ffffffffffffffull; // DRM_FORMAT_MOD_INVALID

    if (uiFormat == DrmFormat && uiModifier != uiInvalidModifier)
    {
      static_cast<DmaBufInterface*>(pData)->m_Modifiers.PushBack(uiModifier);
    }
  }

  constexpr zwp_linux_dmabuf_v1_listener s_DmaBufListener = {&OnDmaBufFormat, &OnDmaBufModifier};

  const DmaBufInterface& GetDmaBufInterface()
  {
    static DmaBufInterface s_Interface;
    static ezUInt32 s_uiConnectionID = 0;

    if (s_uiConnectionID != ezQtWaylandUtils::GetConnectionID())
    {
      s_uiConnectionID = ezQtWaylandUtils::GetConnectionID();
      s_Interface = DmaBufInterface();

      // Version 3 added modifiers. Version 4 replaces the events for them with a more complex mechanism that isn't needed here.
      s_Interface.m_pDmaBuf = static_cast<zwp_linux_dmabuf_v1*>(ezQtWaylandUtils::BindGlobal(&zwp_linux_dmabuf_v1_interface, 3, 3));
      if (s_Interface.m_pDmaBuf != nullptr)
      {
        zwp_linux_dmabuf_v1_add_listener(s_Interface.m_pDmaBuf, &s_DmaBufListener, &s_Interface);
        ezQtWaylandUtils::FinishInitialization(s_Interface.m_pDmaBuf);
      }

      if (s_Interface.m_Modifiers.IsEmpty())
      {
        ezLog::Error("The Wayland compositor can't display images from other processes (zwp_linux_dmabuf_v1 version 3 is needed). 3D viewports will stay empty.");
      }
    }

    return s_Interface;
  }

  /// Duplicates a file descriptor of another process. This is only allowed for child processes.
  int DuplicateRemoteFd(int iProcessFd, int iRemoteFd)
  {
    const int iFd = static_cast<int>(syscall(SYS_pidfd_getfd, iProcessFd, iRemoteFd, 0));
    if (iFd < 0)
    {
      ezLog::Error("Failed to get a file descriptor from the engine process: {}", ezArgErrno(errno));
    }
    return iFd;
  }

  int OpenProcess(ezUInt32 uiProcessID)
  {
    const int iProcessFd = static_cast<int>(syscall(SYS_pidfd_open, uiProcessID, 0));
    if (iProcessFd < 0)
    {
      ezLog::Error("Failed to access the engine process: {}", ezArgErrno(errno));
    }
    return iProcessFd;
  }

  bool IsSignaled(int iSyncFd)
  {
    pollfd pollInfo = {iSyncFd, POLLIN, 0};
    return poll(&pollInfo, 1, 0) != 0;
  }

  /// Child surfaces only appear or disappear with the next commit of their parent. No other one happens while the engine process doesn't render.
  void UpdateChildSurfaces(QWidget* pSurfaceWidget)
  {
    if (wl_surface* pSurface = ezQtWaylandUtils::GetSurface(pSurfaceWidget))
    {
      wl_surface_commit(pSurface);
      ezQtWaylandUtils::Flush();
    }
  }

  /// Forwards mouse movement from the main window to the viewport widget.
  ///
  /// Qt does this for all other mouse events, but for movement without a pressed button it expects that widgets with an own window get the input directly.
  class MouseMoveForwarder : public QObject
  {
  public:
    explicit MouseMoveForwarder(QWidget* pSurfaceWidget)
      : m_pSurfaceWidget(pSurfaceWidget)
    {
    }

    /// The main window changes when the viewport is moved to another dock window.
    void UpdateWindow()
    {
      QWindow* pWindow = m_pSurfaceWidget->window()->windowHandle();
      if (m_pWindow == pWindow || pWindow == nullptr)
        return;

      if (m_pWindow != nullptr)
        m_pWindow->removeEventFilter(this);

      m_pWindow = pWindow;
      m_pWindow->installEventFilter(this);
    }

  protected:
    virtual bool eventFilter(QObject* pObject, QEvent* pEvent) override
    {
      if (pEvent->type() != QEvent::MouseMove || pObject != m_pWindow)
        return false;

      const QMouseEvent* pMouseEvent = static_cast<const QMouseEvent*>(pEvent);
      const QWidget* pWindowWidget = m_pSurfaceWidget->window();
      if (pMouseEvent->buttons() != Qt::NoButton || pWindowWidget->childAt(pMouseEvent->position().toPoint()) != m_pSurfaceWidget)
        return false;

      QMouseEvent event(QEvent::MouseMove, m_pSurfaceWidget->mapFrom(pWindowWidget, pMouseEvent->position()), pMouseEvent->globalPosition(), Qt::NoButton, Qt::NoButton, pMouseEvent->modifiers());
      QApplication::sendEvent(m_pSurfaceWidget, &event);

      // The main window still has to update the mouse cursor and similar things.
      return false;
    }

  private:
    QWidget* m_pSurfaceWidget = nullptr;
    QPointer<QWindow> m_pWindow; ///< The filter is installed here, because widgets without mouse tracking don't get these events at all.
  };

  /// A window with an own surface and buffer, that is placed at the top of the viewport.
  class WarningWindow : public QRasterWindow
  {
  public:
    WarningWindow(QWidget* pSurfaceWidget, const QString& sText)
      : QRasterWindow(pSurfaceWidget->windowHandle())
      , m_sText(sText)
      , m_Font(pSurfaceWidget->font())
      , m_Palette(pSurfaceWidget->palette())
    {
      setFlag(Qt::WindowTransparentForInput);

      const int iTextHeight = QFontMetrics(m_Font).size(0, m_sText).height();
      m_iHeight = ezMath::Max(IconSize, iTextHeight) + 2 * Margin;

      UpdateWidth(parent()->width());
      connect(parent(), &QWindow::widthChanged, this, &WarningWindow::UpdateWidth);
    }

  protected:
    virtual void paintEvent(QPaintEvent* pEvent) override
    {
      QPainter painter(this);
      painter.fillRect(QRect(0, 0, width(), height()), m_Palette.color(QPalette::Window));

      const QRect iconRect(Margin, (height() - IconSize) / 2, IconSize, IconSize);
      QIcon(":/GuiFoundation/Icons/Warning.svg").paint(&painter, iconRect);

      painter.setFont(m_Font);
      painter.setPen(m_Palette.color(QPalette::WindowText));
      painter.drawText(QRect(iconRect.right() + Margin, 0, width() - iconRect.right() - Margin, height()), Qt::AlignLeft | Qt::AlignVCenter, m_sText);
    }

  private:
    // The compositor doesn't clip the window to the viewport.
    void UpdateWidth(int iWidth) { setGeometry(0, 0, iWidth, m_iHeight); }

    static constexpr int IconSize = 32;
    static constexpr int Margin = 8;

    QString m_sText;
    QFont m_Font;
    QPalette m_Palette;
    int m_iHeight = 0;
  };

  /// Displays the docking markers and the preview of the dragged panel on top of the viewport.
  ///
  /// On Wayland the docking system uses child widgets of the main window for them. The surface of the viewport is above the main window and would hide them.
  /// Therefore the part that is covered by the viewport is drawn a second time, into a window above the viewport.
  class DockingOverlayMirror : public QObject
  {
  public:
    explicit DockingOverlayMirror(QWidget* pSurfaceWidget)
      : m_pSurfaceWidget(pSurfaceWidget)
    {
      m_UpdateTimer.setSingleShot(true);
      connect(&m_UpdateTimer, &QTimer::timeout, this, [this]()
        { UpdateMirror(); });

      // The overlays are created on demand and move between the dock windows
      qApp->installEventFilter(this);
    }

    ~DockingOverlayMirror() { delete m_pMirrorWindow; }

  protected:
    virtual bool eventFilter(QObject* pObject, QEvent* pEvent) override
    {
      switch (pEvent->type())
      {
        case QEvent::Show:
        case QEvent::Hide:
        case QEvent::Move:
        case QEvent::Resize:
        case QEvent::Paint:
          if (!m_bDrawing && IsDockingOverlay(pObject))
          {
            // Wait until all overlays are up to date
            m_UpdateTimer.start(0);
          }
          break;

        default:
          break;
      }

      return false;
    }

  private:
    class MirrorWindow : public QRasterWindow
    {
    public:
      MirrorWindow(DockingOverlayMirror* pOwner, QWindow* pParent)
        : QRasterWindow(pParent)
        , m_pOwner(pOwner)
      {
        QSurfaceFormat surfaceFormat = format();
        surfaceFormat.setAlphaBufferSize(8);
        setFormat(surfaceFormat);

        // Drag and drop has to reach the window below
        setFlag(Qt::WindowTransparentForInput);
      }

    protected:
      virtual void paintEvent(QPaintEvent* pEvent) override
      {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(QRect(0, 0, width(), height()), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        m_pOwner->DrawOverlays(painter);
      }

    private:
      DockingOverlayMirror* m_pOwner = nullptr;
    };

    static bool IsDockingOverlay(const QObject* pObject)
    {
      // Not all of these classes are exported by the library, therefore qobject_cast can't be used.
      return pObject->isWidgetType() && (pObject->inherits("ads::CDockOverlay") || pObject->inherits("ads::CDockOverlayCross") || pObject->inherits("ads::CFloatingDragPreview"));
    }

    /// Returns the overlays that cover the viewport, from bottom to top.
    ezHybridArray<QWidget*, 4> FindOverlays() const
    {
      ezHybridArray<QWidget*, 4> overlays;
      if (!m_pSurfaceWidget->isVisible())
        return overlays;

      const QWidget* pWindowWidget = m_pSurfaceWidget->window();
      const QRect viewportRect(m_pSurfaceWidget->mapTo(pWindowWidget, QPoint(0, 0)), m_pSurfaceWidget->size());

      for (QObject* pChild : pWindowWidget->children())
      {
        if (!IsDockingOverlay(pChild))
          continue;

        QWidget* pOverlay = static_cast<QWidget*>(pChild);
        if (pOverlay->isVisible() && !pOverlay->isWindow() && pOverlay->geometry().intersects(viewportRect))
          overlays.PushBack(pOverlay);
      }

      return overlays;
    }

    void UpdateMirror()
    {
      QWindow* pViewportWindow = m_pSurfaceWidget->windowHandle();
      if (pViewportWindow == nullptr || FindOverlays().IsEmpty())
      {
        if (m_pMirrorWindow != nullptr)
        {
          delete m_pMirrorWindow;
          UpdateChildSurfaces(m_pSurfaceWidget);
        }
        return;
      }

      if (m_pMirrorWindow == nullptr)
      {
        m_pMirrorWindow = new MirrorWindow(this, pViewportWindow);
      }

      m_pMirrorWindow->setGeometry(0, 0, pViewportWindow->width(), pViewportWindow->height());
      if (!m_pMirrorWindow->isVisible())
      {
        m_pMirrorWindow->show();
        UpdateChildSurfaces(m_pSurfaceWidget);
      }
      m_pMirrorWindow->update();
    }

    void DrawOverlays(QPainter& ref_painter)
    {
      // Drawing a widget sends a paint event to it
      m_bDrawing = true;
      EZ_SCOPE_EXIT(m_bDrawing = false);

      for (QWidget* pOverlay : FindOverlays())
      {
        const QPoint position = pOverlay->pos() - m_pSurfaceWidget->mapTo(m_pSurfaceWidget->window(), QPoint(0, 0));
        pOverlay->render(&ref_painter, position, QRegion(), QWidget::DrawChildren);
      }
    }

    QWidget* m_pSurfaceWidget = nullptr;
    QPointer<MirrorWindow> m_pMirrorWindow; ///< Qt also deletes this, when it replaces the window of the surface widget.
    QTimer m_UpdateTimer;
    bool m_bDrawing = false;
  };
} // namespace

ezWaylandViewport::ezWaylandViewport(ezQtEngineViewWidget* pView, QWidget* pSurfaceWidget)
  : m_pView(pView)
  , m_pSurfaceWidget(pSurfaceWidget)
{
  m_FrameCallbackTimeout.setSingleShot(true);
  QObject::connect(&m_FrameCallbackTimeout, &QTimer::timeout, &m_FrameCallbackTimeout, [this]()
    { CommitReadyImage(); });

  m_pDockingOverlayMirror = EZ_DEFAULT_NEW(DockingOverlayMirror, m_pSurfaceWidget);
}

ezWaylandViewport::~ezWaylandViewport()
{
  delete m_pWarning;

  for (PendingFrame& frame : m_PendingFrames)
  {
    delete frame.m_pNotifier;
    if (frame.m_iSyncFd >= 0)
      close(frame.m_iSyncFd);
  }

  if (m_pFrameCallback != nullptr)
    wl_callback_destroy(m_pFrameCallback);

  for (Image* pImage : m_Images)
    DestroyImage(pImage);

  ezQtWaylandUtils::Flush();
}

ezArrayPtr<const ezUInt64> ezWaylandViewport::GetSupportedModifiers()
{
  return GetDmaBufInterface().m_Modifiers;
}

void ezWaylandViewport::SetWarning(const QString& sText)
{
  delete m_pWarning;

  if (sText.isEmpty() || m_pSurfaceWidget->windowHandle() == nullptr)
    return;

  m_pWarning = new WarningWindow(m_pSurfaceWidget, sText);
  m_pWarning->show();
  UpdateChildSurfaces(m_pSurfaceWidget);
}

void ezWaylandViewport::SendMessage(ezEditorEngineViewMsg& ref_msg)
{
  ref_msg.m_uiViewID = m_pView->GetViewID();
  m_pView->GetDocumentWindow()->GetDocument()->SendMessageToEngine(&ref_msg);
}

ezWaylandViewport::Image* ezWaylandViewport::FindImage(ezUInt32 uiImageSet, ezUInt32 uiImageIndex) const
{
  for (Image* pImage : m_Images)
  {
    if (pImage->m_uiImageSet == uiImageSet && pImage->m_uiImageIndex == uiImageIndex)
      return pImage;
  }

  return nullptr;
}

void ezWaylandViewport::HandleMessage(const ezViewImagesMsgToEditor& msg)
{
  for (Image* pImage : m_Images)
    pImage->m_bRetired = true;

  DestroyRetiredImages();

  if (const int iProcessFd = OpenProcess(msg.m_uiProcessID); iProcessFd >= 0)
  {
    for (ezUInt32 i = 0; i < msg.m_MemoryFds.GetCount(); ++i)
      CreateImage(msg, i, iProcessFd);

    close(iProcessFd);
    ezQtWaylandUtils::Flush();
  }

  ezViewImagesReceivedMsgToEngine response;
  response.m_uiImageSet = msg.m_uiImageSet;
  SendMessage(response);
}

void ezWaylandViewport::CreateImage(const ezViewImagesMsgToEditor& msg, ezUInt32 uiImageIndex, int iProcessFd)
{
  static constexpr zwp_linux_buffer_params_v1_listener s_ParamsListener = {&ezWaylandViewport::OnBufferCreated, &ezWaylandViewport::OnBufferFailed};

  const int iMemoryFd = DuplicateRemoteFd(iProcessFd, msg.m_MemoryFds[uiImageIndex]);
  if (iMemoryFd < 0)
    return;

  Image* pImage = EZ_DEFAULT_NEW(Image);
  pImage->m_pViewport = this;
  pImage->m_uiImageSet = msg.m_uiImageSet;
  pImage->m_uiImageIndex = uiImageIndex;
  pImage->m_uiWidth = msg.m_uiWidth;
  pImage->m_uiHeight = msg.m_uiHeight;
  m_Images.PushBack(pImage);

  pImage->m_pParams = zwp_linux_dmabuf_v1_create_params(GetDmaBufInterface().m_pDmaBuf);
  zwp_linux_buffer_params_v1_add_listener(pImage->m_pParams, &s_ParamsListener, pImage);

  const ezUInt32 uiPlaneCount = msg.m_PlaneOffsets.GetCount() / msg.m_MemoryFds.GetCount();
  for (ezUInt32 uiPlane = 0; uiPlane < uiPlaneCount; ++uiPlane)
  {
    const ezUInt32 uiIndex = uiImageIndex * uiPlaneCount + uiPlane;
    zwp_linux_buffer_params_v1_add(pImage->m_pParams, iMemoryFd, uiPlane, msg.m_PlaneOffsets[uiIndex], msg.m_PlaneStrides[uiIndex], static_cast<ezUInt32>(msg.m_uiDrmModifier >> 32), static_cast<ezUInt32>(msg.m_uiDrmModifier));
  }
  zwp_linux_buffer_params_v1_create(pImage->m_pParams, static_cast<ezInt32>(msg.m_uiWidth), static_cast<ezInt32>(msg.m_uiHeight), msg.m_uiDrmFormat, 0);

  // libwayland has its own duplicate
  close(iMemoryFd);
}

void ezWaylandViewport::OnBufferCreated(void* pData, zwp_linux_buffer_params_v1* pParams, wl_buffer* pBuffer)
{
  static constexpr wl_buffer_listener s_BufferListener = {&ezWaylandViewport::OnBufferReleased};

  Image* pImage = static_cast<Image*>(pData);
  zwp_linux_buffer_params_v1_destroy(pParams);
  pImage->m_pParams = nullptr;
  pImage->m_pBuffer = pBuffer;
  wl_buffer_add_listener(pBuffer, &s_BufferListener, pImage);

  pImage->m_pViewport->CommitReadyImage();
}

void ezWaylandViewport::OnBufferFailed(void* pData, zwp_linux_buffer_params_v1* pParams)
{
  Image* pImage = static_cast<Image*>(pData);
  zwp_linux_buffer_params_v1_destroy(pParams);
  pImage->m_pParams = nullptr;

  ezLog::Error("The Wayland compositor failed to import an image of the engine process ({}x{}).", pImage->m_uiWidth, pImage->m_uiHeight);

  pImage->m_pViewport->CommitReadyImage();
}

void ezWaylandViewport::OnBufferReleased(void* pData, wl_buffer* pBuffer)
{
  Image* pImage = static_cast<Image*>(pData);
  pImage->m_pViewport->ReleaseImage(pImage);
}

void ezWaylandViewport::DestroyImage(Image* pImage)
{
  if (pImage->m_pParams != nullptr)
    zwp_linux_buffer_params_v1_destroy(pImage->m_pParams);

  if (pImage->m_pBuffer != nullptr)
    wl_buffer_destroy(pImage->m_pBuffer);

  EZ_DEFAULT_DELETE(pImage);
}

void ezWaylandViewport::DestroyRetiredImages()
{
  for (ezUInt32 i = m_Images.GetCount(); i > 0; --i)
  {
    Image* pImage = m_Images[i - 1];

    // The image that is currently visible is in use until the first new one replaces it.
    if (pImage->m_bRetired && !pImage->m_bInUse)
    {
      m_Images.RemoveAtAndCopy(i - 1);
      DestroyImage(pImage);
    }
  }
}

void ezWaylandViewport::ReleaseImage(Image* pImage)
{
  pImage->m_bInUse = false;

  ezViewImageReleasedMsgToEngine msg;
  msg.m_uiImageSet = pImage->m_uiImageSet;
  msg.m_uiImageIndex = pImage->m_uiImageIndex;
  SendMessage(msg);

  DestroyRetiredImages();
}

void ezWaylandViewport::HandleMessage(const ezViewImagePresentedMsgToEditor& msg)
{
  Image* pImage = FindImage(msg.m_uiImageSet, msg.m_uiImageIndex);
  if (pImage == nullptr)
  {
    // The image could not be received, but the engine process still has to be able to use it.
    ezViewImageReleasedMsgToEngine response;
    response.m_uiImageSet = msg.m_uiImageSet;
    response.m_uiImageIndex = msg.m_uiImageIndex;
    SendMessage(response);
    return;
  }

  pImage->m_bInUse = true;

  int iSyncFd = -1;
  if (msg.m_iSyncFd >= 0)
  {
    if (const int iProcessFd = OpenProcess(msg.m_uiProcessID); iProcessFd >= 0)
    {
      iSyncFd = DuplicateRemoteFd(iProcessFd, msg.m_iSyncFd);
      close(iProcessFd);
    }
  }

  if (iSyncFd < 0 || IsSignaled(iSyncFd))
  {
    if (iSyncFd >= 0)
      close(iSyncFd);

    if (m_PendingFrames.IsEmpty())
    {
      SetReadyImage(pImage);
      return;
    }

    // Frames always finish in order, so all previous ones are done as well.
    iSyncFd = -1;
  }

  PendingFrame& frame = m_PendingFrames.ExpandAndGetRef();
  frame.m_pImage = pImage;
  frame.m_iSyncFd = iSyncFd;

  if (iSyncFd >= 0)
  {
    frame.m_pNotifier = new QSocketNotifier(iSyncFd, QSocketNotifier::Read);
    QObject::connect(frame.m_pNotifier, &QSocketNotifier::activated, frame.m_pNotifier, [this]()
      { OnPendingFrameFinished(); });
  }
  else
  {
    OnPendingFrameFinished();
  }
}

void ezWaylandViewport::OnPendingFrameFinished()
{
  while (!m_PendingFrames.IsEmpty())
  {
    PendingFrame frame = m_PendingFrames.PeekFront();
    if (frame.m_iSyncFd >= 0)
    {
      if (!IsSignaled(frame.m_iSyncFd))
        return;

      // This can be called by the notifier itself
      frame.m_pNotifier->setEnabled(false);
      frame.m_pNotifier->deleteLater();
      close(frame.m_iSyncFd);
    }

    m_PendingFrames.PopFront();
    SetReadyImage(frame.m_pImage);
  }
}

void ezWaylandViewport::SetReadyImage(Image* pImage)
{
  // If the engine process renders faster than the compositor displays images, skip the older one.
  if (m_pReadyImage != nullptr)
  {
    Image* pSkippedImage = m_pReadyImage;
    m_pReadyImage = nullptr;
    ReleaseImage(pSkippedImage);
  }

  m_pReadyImage = pImage;
  CommitReadyImage();
}

void ezWaylandViewport::OnFrameCallback(void* pData, wl_callback* pCallback, uint32_t uiTime)
{
  ezWaylandViewport* pViewport = static_cast<ezWaylandViewport*>(pData);
  wl_callback_destroy(pCallback);
  pViewport->m_pFrameCallback = nullptr;
  pViewport->CommitReadyImage();
}

void ezWaylandViewport::RedirectInput()
{
  // Let the surface of the main window receive the input. Muffin (Cinnamon) ignores requests to lock the mouse on child surfaces, see ezQtMouseLock.
  // Qt creates a new window when the widget is moved to another dock window, so this has to be done repeatedly.
  QWindow* pWindow = m_pSurfaceWidget->windowHandle();
  if (!pWindow->flags().testFlag(Qt::WindowTransparentForInput))
  {
    pWindow->setFlag(Qt::WindowTransparentForInput);
  }

  if (m_pMouseMoveForwarder == nullptr)
  {
    m_pMouseMoveForwarder = EZ_DEFAULT_NEW(MouseMoveForwarder, m_pSurfaceWidget);
  }
  static_cast<MouseMoveForwarder*>(m_pMouseMoveForwarder.Borrow())->UpdateWindow();
}

void ezWaylandViewport::CommitReadyImage()
{
  static constexpr wl_callback_listener s_FrameListener = {&ezWaylandViewport::OnFrameCallback};

  if (m_pReadyImage == nullptr)
    return;

  if (m_pReadyImage->m_pBuffer == nullptr)
  {
    // If the compositor is still creating the buffer, this function is called again once that is done.
    if (m_pReadyImage->m_pParams == nullptr)
    {
      Image* pFailedImage = m_pReadyImage;
      m_pReadyImage = nullptr;
      ReleaseImage(pFailedImage);
    }
    return;
  }

  // Hidden widgets have no visible surface. The image is displayed when the next frame arrives after the widget is shown again.
  if (!m_pSurfaceWidget->isVisible())
    return;

  wl_surface* pSurface = ezQtWaylandUtils::GetSurface(m_pSurfaceWidget);
  if (pSurface == nullptr)
    return;

  RedirectInput();

  if (m_pFrameCallback != nullptr)
  {
    const ezTime tSinceCommit = ezTime::Now() - m_LastCommit;
    if (tSinceCommit < ezTime::MakeFromMilliseconds(FrameCallbackTimeoutMS))
    {
      if (!m_FrameCallbackTimeout.isActive())
        m_FrameCallbackTimeout.start(FrameCallbackTimeoutMS + 1 - static_cast<ezInt32>(tSinceCommit.GetMilliseconds()));
      return;
    }

    wl_callback_destroy(m_pFrameCallback);
    m_pFrameCallback = nullptr;
  }

  const double fScale = m_pSurfaceWidget->devicePixelRatio();

  // The compositor doesn't clip the image to the viewport. Images that were rendered before the viewport got smaller would cover other parts of the window.
  // Allow for rounding differences when the scale is fractional.
  const double fMaxWidth = m_pSurfaceWidget->width() * fScale + 2.0;
  const double fMaxHeight = m_pSurfaceWidget->height() * fScale + 2.0;
  const bool bTooLarge = m_pReadyImage->m_uiWidth > fMaxWidth || m_pReadyImage->m_uiHeight > fMaxHeight;

  // If the surface uses an integer scale, it is a fatal protocol error to attach an image whose size isn't a multiple of that.
  // This can only happen for images that were rendered before the scale changed.
  const ezUInt32 uiScale = static_cast<ezUInt32>(fScale);
  const bool bInvalidSize = uiScale > 1 && uiScale == fScale && (m_pReadyImage->m_uiWidth % uiScale != 0 || m_pReadyImage->m_uiHeight % uiScale != 0);

  if (bTooLarge || bInvalidSize)
  {
    Image* pSkippedImage = m_pReadyImage;
    m_pReadyImage = nullptr;
    ReleaseImage(pSkippedImage);
    return;
  }

  wl_surface_attach(pSurface, m_pReadyImage->m_pBuffer, 0, 0);
  wl_surface_damage_buffer(pSurface, 0, 0, static_cast<ezInt32>(m_pReadyImage->m_uiWidth), static_cast<ezInt32>(m_pReadyImage->m_uiHeight));
  m_pFrameCallback = wl_surface_frame(pSurface);
  wl_callback_add_listener(m_pFrameCallback, &s_FrameListener, this);
  wl_surface_commit(pSurface);
  ezQtWaylandUtils::Flush();

  m_FrameCallbackTimeout.stop();
  m_LastCommit = ezTime::Now();
  m_pReadyImage = nullptr;
}

#elif EZ_ENABLED(EZ_PLATFORM_LINUX)

#  include <EditorFramework/DocumentWindow/Implementation/Linux/WaylandViewport_Linux.h>

#  include <QRasterWindow>

// ezQtEngineViewWidget always has a member of this type, but never creates an object if the editor is built without Wayland support.
ezWaylandViewport::~ezWaylandViewport() = default;

#endif
