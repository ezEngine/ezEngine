#include <EditorEngineProcessFramework/EditorEngineProcessFrameworkPCH.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)

#  include <EditorEngineProcessFramework/EngineProcess/EngineProcessMessages.h>
#  include <EditorEngineProcessFramework/EngineProcess/EngineProcessViewContext.h>
#  include <EditorEngineProcessFramework/EngineProcess/Implementation/Linux/ViewImagePresenter_Linux.h>
#  include <Foundation/System/Process.h>

#  include <unistd.h>

ezViewImagePresenter::ezViewImagePresenter(ezEngineProcessViewContext* pViewContext)
  : m_pViewContext(pViewContext)
{
}

ezViewImagePresenter::~ezViewImagePresenter()
{
  for (const PendingFd& fd : m_ImageFds)
    close(fd.m_iFd);

  for (const PendingFd& fd : m_SyncFds)
    close(fd.m_iFd);
}

void ezViewImagePresenter::SetSupportedModifiers(ezArrayPtr<const ezUInt64> modifiers)
{
  m_SupportedModifiers = modifiers;
}

void ezViewImagePresenter::CloseFds(ezDynamicArray<PendingFd>& ref_fds, ezUInt32 uiImageSet, ezUInt32 uiImageIndex)
{
  for (ezUInt32 i = ref_fds.GetCount(); i > 0; --i)
  {
    const PendingFd& fd = ref_fds[i - 1];
    if (fd.m_uiImageSet == uiImageSet && (uiImageIndex == AnyImage || fd.m_uiImageIndex == uiImageIndex))
    {
      close(fd.m_iFd);
      ref_fds.RemoveAtAndCopy(i - 1);
    }
  }
}

void ezViewImagePresenter::HandleMessage(const ezViewImagesReceivedMsgToEngine& msg)
{
  CloseFds(m_ImageFds, msg.m_uiImageSet, AnyImage);
}

void ezViewImagePresenter::HandleMessage(const ezViewImageReleasedMsgToEngine& msg)
{
  CloseFds(m_SyncFds, msg.m_uiImageSet, msg.m_uiImageIndex);

  // Messages for images from before the last resize can still arrive.
  if (msg.m_uiImageSet == m_uiImageSet && !m_FreeImages.Contains(msg.m_uiImageIndex))
  {
    m_FreeImages.PushBack(msg.m_uiImageIndex);
  }
}

void ezViewImagePresenter::SetImages(const ezSharedWindowImageSet& images)
{
  static ezUInt32 s_uiNextImageSet = 1;
  m_uiImageSet = s_uiNextImageSet++;
  m_FreeImages.Clear();

  ezViewImagesMsgToEditor msg;
  msg.m_uiProcessID = ezProcess::GetCurrentProcessID();
  msg.m_uiImageSet = m_uiImageSet;
  msg.m_uiWidth = images.m_Size.width;
  msg.m_uiHeight = images.m_Size.height;
  msg.m_uiDrmFormat = images.m_uiDrmFormat;
  msg.m_uiDrmModifier = images.m_uiDrmModifier;

  for (ezUInt32 i = 0; i < images.m_Images.GetCount(); ++i)
  {
    const ezSharedWindowImage& image = images.m_Images[i];

    m_FreeImages.PushBack(i);
    m_ImageFds.PushBack({m_uiImageSet, i, image.m_iMemoryFd});

    msg.m_MemoryFds.PushBack(image.m_iMemoryFd);
    for (ezUInt32 uiPlane = 0; uiPlane < image.m_uiPlaneCount; ++uiPlane)
    {
      msg.m_PlaneOffsets.PushBack(image.m_uiOffsets[uiPlane]);
      msg.m_PlaneStrides.PushBack(image.m_uiStrides[uiPlane]);
    }
  }

  m_pViewContext->SendViewMessage(&msg);
}

ezResult ezViewImagePresenter::AcquireImage(ezUInt32& out_uiImageIndex)
{
  if (m_FreeImages.IsEmpty())
    return EZ_FAILURE;

  out_uiImageIndex = m_FreeImages.PeekFront();
  m_FreeImages.PopFront();
  return EZ_SUCCESS;
}

void ezViewImagePresenter::PresentImage(ezUInt32 uiImageIndex, int iSyncFd)
{
  if (iSyncFd >= 0)
  {
    m_SyncFds.PushBack({m_uiImageSet, uiImageIndex, iSyncFd});
  }

  ezViewImagePresentedMsgToEditor msg;
  msg.m_uiProcessID = ezProcess::GetCurrentProcessID();
  msg.m_uiImageSet = m_uiImageSet;
  msg.m_uiImageIndex = uiImageIndex;
  msg.m_iSyncFd = iSyncFd;
  m_pViewContext->SendViewMessage(&msg);
}

#endif
