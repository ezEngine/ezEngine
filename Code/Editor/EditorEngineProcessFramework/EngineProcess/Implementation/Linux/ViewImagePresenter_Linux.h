#pragma once

#include <Core/Platform/Linux/SharedImagePresenter_Linux.h>
#include <Foundation/Containers/Deque.h>

class ezEngineProcessViewContext;
class ezViewImagesReceivedMsgToEngine;
class ezViewImageReleasedMsgToEngine;

/// Sends the rendered images of a view to the editor process, which displays them in its viewport.
///
/// Used when the editor runs on Wayland, where the engine process can't render into the window of the editor.
/// The editor duplicates the file descriptors out of this process. They therefore have to stay open until it has confirmed that.
class ezViewImagePresenter : public ezSharedImagePresenter
{
public:
  ezViewImagePresenter(ezEngineProcessViewContext* pViewContext);
  ~ezViewImagePresenter();

  void SetSupportedModifiers(ezArrayPtr<const ezUInt64> modifiers);

  void HandleMessage(const ezViewImagesReceivedMsgToEngine& msg);
  void HandleMessage(const ezViewImageReleasedMsgToEngine& msg);

  virtual ezArrayPtr<const ezUInt64> GetSupportedModifiers() const override { return m_SupportedModifiers; }
  virtual void SetImages(const ezSharedWindowImageSet& images) override;
  virtual ezResult AcquireImage(ezUInt32& out_uiImageIndex) override;
  virtual void PresentImage(ezUInt32 uiImageIndex, int iSyncFd) override;

private:
  struct PendingFd
  {
    EZ_DECLARE_POD_TYPE();

    ezUInt32 m_uiImageSet;
    ezUInt32 m_uiImageIndex;
    int m_iFd;
  };

  static void CloseFds(ezDynamicArray<PendingFd>& ref_fds, ezUInt32 uiImageSet, ezUInt32 uiImageIndex);

  static constexpr ezUInt32 AnyImage = 0xFFFFFFFF;

  ezEngineProcessViewContext* m_pViewContext = nullptr;
  ezHybridArray<ezUInt64, 16> m_SupportedModifiers;
  ezUInt32 m_uiImageSet = 0;            ///< Identifies the current images. Unique across all views, and changes every time the swapchain creates new ones.
  ezDeque<ezUInt32> m_FreeImages;       ///< Ordered by how long they are unused already.
  ezDynamicArray<PendingFd> m_ImageFds; ///< Not yet duplicated by the editor.
  ezDynamicArray<PendingFd> m_SyncFds;  ///< Not yet duplicated by the editor.
};
