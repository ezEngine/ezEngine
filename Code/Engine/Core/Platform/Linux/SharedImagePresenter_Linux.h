#pragma once

#include <Core/CoreDLL.h>
#include <Foundation/Containers/HybridArray.h>
#include <Foundation/Math/Size.h>

/// A single image of an ezSharedWindowImageSet, described the way Linux dma-bufs are shared between processes.
struct ezSharedWindowImage
{
  EZ_DECLARE_POD_TYPE();

  static constexpr ezUInt32 MaxPlanes = 4;

  int m_iMemoryFd = -1;                 ///< The dma-buf file descriptor. All planes are stored in the same memory.
  ezUInt32 m_uiPlaneCount = 0;          ///< Number of memory planes, which is defined by the DRM format modifier.
  ezUInt32 m_uiOffsets[MaxPlanes] = {}; ///< Byte offset of each plane.
  ezUInt32 m_uiStrides[MaxPlanes] = {}; ///< Row pitch in bytes of each plane.
};

/// The images of a swapchain that presents through an ezSharedImagePresenter.
struct ezSharedWindowImageSet
{
  ezSizeU32 m_Size = ezSizeU32(0, 0);
  ezUInt32 m_uiDrmFormat = 0;   ///< DRM fourcc code of the pixel format.
  ezUInt64 m_uiDrmModifier = 0; ///< DRM format modifier, describes the tiling of the image memory.
  ezHybridArray<ezSharedWindowImage, 4> m_Images;
};

/// Receives the images of a swapchain that isn't connected to a native window.
///
/// Wayland surfaces can't be used by any process other than the one that created them. To show the output of one process in the window of another one,
/// the images are shared as dma-bufs instead and the process that owns the window attaches them to its surface.
/// A window opts into this by returning an ezWindowHandle of type ezWindowHandle::Type::SharedImages.
///
/// All functions are called on the rendering thread.
class EZ_CORE_DLL ezSharedImagePresenter
{
public:
  /// The only pixel format that is used at the moment, DRM_FORMAT_XBGR8888. This is RGBA8 in memory, with the alpha channel ignored.
  static constexpr ezUInt32 DrmFormat = 0x34324258;

  virtual ~ezSharedImagePresenter() = default;

  /// The DRM format modifiers that the receiver is able to display for DrmFormat.
  virtual ezArrayPtr<const ezUInt64> GetSupportedModifiers() const = 0;

  /// Called whenever the swapchain has created new images, e.g. after a resize. All previous images are no longer in use by the swapchain.
  ///
  /// Takes ownership of the file descriptors.
  virtual void SetImages(const ezSharedWindowImageSet& images) = 0;

  /// Returns the index of an image that the receiver doesn't display anymore. Fails if there is none.
  virtual ezResult AcquireImage(ezUInt32& out_uiImageIndex) = 0;

  /// Called after rendering to the image was submitted to the GPU.
  ///
  /// iSyncFd is a sync file that becomes readable when the GPU has finished rendering. The image must not be displayed before that.
  /// If it is -1 the GPU has already finished. Takes ownership of the file descriptor.
  virtual void PresentImage(ezUInt32 uiImageIndex, int iSyncFd) = 0;
};
