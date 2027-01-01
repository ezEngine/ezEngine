#pragma once

#include <EditorFramework/EditorFrameworkDLL.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)

#  include <Foundation/Containers/Deque.h>
#  include <Foundation/Containers/HybridArray.h>
#  include <Foundation/Time/Time.h>
#  include <Foundation/Types/UniquePtr.h>

#  include <QPointer>
#  include <QTimer>

class ezEditorEngineViewMsg;
class ezQtEngineViewWidget;
class ezViewImagePresentedMsgToEditor;
class ezViewImagesMsgToEditor;
class QRasterWindow;
class QSocketNotifier;
class QWidget;
struct wl_buffer;
struct wl_callback;
struct zwp_linux_buffer_params_v1;

/// Displays the images that the engine process renders on the Wayland surface of a widget.
///
/// On other platforms the engine process renders into the window of the editor, but on Wayland a surface can only be used by the process that created it.
/// The images are shared without copying them, see ezViewImagesMsgToEditor.
///
/// Once destroyed, the engine process doesn't get the images back anymore. Therefore the view has to be destroyed in the engine process as well.
class ezWaylandViewport
{
public:
  /// pSurfaceWidget has to be a native widget that Qt never draws to.
  ezWaylandViewport(ezQtEngineViewWidget* pView, QWidget* pSurfaceWidget);
  ~ezWaylandViewport();

  /// The image layouts that the compositor supports. If this is empty, nothing can be displayed.
  static ezArrayPtr<const ezUInt64> GetSupportedModifiers();

  void HandleMessage(const ezViewImagesMsgToEditor& msg);
  void HandleMessage(const ezViewImagePresentedMsgToEditor& msg);

  /// Displays a warning on top of the image. An empty text removes it.
  ///
  /// Child widgets of the surface widget can't be used for this. Qt draws them into the buffer of the main window, which is not visible there.
  void SetWarning(const QString& sText);

private:
  struct Image
  {
    ezWaylandViewport* m_pViewport = nullptr;
    ezUInt32 m_uiImageSet = 0;
    ezUInt32 m_uiImageIndex = 0;
    ezUInt32 m_uiWidth = 0;
    ezUInt32 m_uiHeight = 0;
    zwp_linux_buffer_params_v1* m_pParams = nullptr; ///< Only set while the compositor creates the buffer.
    wl_buffer* m_pBuffer = nullptr;
    bool m_bInUse = false;                           ///< Whether the engine process has presented the image and didn't get it back yet.
    bool m_bRetired = false;                         ///< Whether the engine process has replaced the image.
  };

  /// A frame that the GPU is still working on.
  struct PendingFrame
  {
    Image* m_pImage = nullptr;
    int m_iSyncFd = -1;
    QSocketNotifier* m_pNotifier = nullptr;
  };

  Image* FindImage(ezUInt32 uiImageSet, ezUInt32 uiImageIndex) const;
  void CreateImage(const ezViewImagesMsgToEditor& msg, ezUInt32 uiImageIndex, int iProcessFd);
  void DestroyImage(Image* pImage);
  void DestroyRetiredImages();
  void ReleaseImage(Image* pImage);
  void OnPendingFrameFinished();
  void SetReadyImage(Image* pImage);
  void CommitReadyImage();
  void RedirectInput();
  void SendMessage(ezEditorEngineViewMsg& ref_msg);

  static void OnBufferCreated(void* pData, zwp_linux_buffer_params_v1* pParams, wl_buffer* pBuffer);
  static void OnBufferFailed(void* pData, zwp_linux_buffer_params_v1* pParams);
  static void OnBufferReleased(void* pData, wl_buffer* pBuffer);
  static void OnFrameCallback(void* pData, wl_callback* pCallback, uint32_t uiTime);

  ezQtEngineViewWidget* m_pView = nullptr;
  QWidget* m_pSurfaceWidget = nullptr;
  ezDynamicArray<Image*> m_Images;
  ezDeque<PendingFrame> m_PendingFrames; ///< Ordered by submission.
  Image* m_pReadyImage = nullptr;        ///< The latest finished frame, if it was not displayed yet.
  wl_callback* m_pFrameCallback = nullptr;
  ezTime m_LastCommit;
  QTimer m_FrameCallbackTimeout;
  QPointer<QRasterWindow> m_pWarning; ///< Qt also deletes this, when it replaces the window of the surface widget.
  ezUniquePtr<QObject> m_pMouseMoveForwarder;
  ezUniquePtr<QObject> m_pDockingOverlayMirror;
};

#endif
