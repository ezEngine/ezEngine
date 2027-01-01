#pragma once

#include <RendererVulkan/RendererVulkanDLL.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)

#  include <RendererFoundation/Device/SwapChain.h>

class ezGALDeviceVulkan;
class ezSharedImagePresenter;

/// Swapchain for windows with a handle of type ezWindowHandle::Type::SharedImages.
///
/// There is no native surface. The images are allocated here, exported as dma-bufs and handed to an ezSharedImagePresenter, which makes another process display them.
/// Acquiring an image never blocks. If the presenter has no free image, the frame is rendered into an image that is never displayed.
class ezGALSharedImageSwapChainVulkan : public ezGALWindowSwapChain
{
public:
  ezGALSharedImageSwapChainVulkan(const ezGALWindowSwapChainCreationDescription& desc);
  ~ezGALSharedImageSwapChainVulkan();

  virtual void AcquireNextRenderTarget(ezGALDevice* pDevice) override;
  virtual void PresentRenderTarget(ezGALDevice* pDevice) override;
  virtual ezResult UpdateSwapChain(ezGALDevice* pDevice, ezEnum<ezGALPresentMode> newPresentMode) override;

protected:
  virtual ezResult InitPlatform(ezGALDevice* pDevice) override;
  virtual ezResult DeInitPlatform(ezGALDevice* pDevice) override;

private:
  struct Image
  {
    vk::Image m_Image;
    vk::DeviceMemory m_Memory;
    vk::Semaphore m_RenderFinishedSemaphore;
    ezGALTextureHandle m_hTexture;
    int m_iMemoryFd = -1; ///< Own reference to the dma-buf, used to query the fences that the compositor adds to it.
  };

  ezResult SelectModifiers(vk::Format format, vk::ImageUsageFlags usage, const ezSizeU32& size, ezDynamicArray<ezUInt64>& out_modifiers) const;
  ezResult CreateImages();
  ezResult CreateImage(vk::Format format, vk::ImageUsageFlags usage, const ezSizeU32& size, ezArrayPtr<const ezUInt64> modifiers, Image& out_image);
  void DestroyImages();
  void WaitForImplicitFences(const Image& image);

  static constexpr ezUInt32 InvalidImage = 0xFFFFFFFF;

  ezGALDeviceVulkan* m_pVulkanDevice = nullptr;
  ezSharedImagePresenter* m_pPresenter = nullptr;
  ezHybridArray<Image, 4> m_Images;
  ezGALTextureHandle m_hUndisplayedTexture; ///< Render target for frames that can't be displayed, because all images are in use. Created on demand.
  ezUInt32 m_uiCurrentImage = InvalidImage;
};

#endif
