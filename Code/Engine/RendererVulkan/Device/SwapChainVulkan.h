
#pragma once

#include <RendererVulkan/RendererVulkanDLL.h>

#include <RendererFoundation/Device/SwapChain.h>

class ezGALDeviceVulkan;
struct ezGALWindowSwapChainCreationDescription;

class ezGALSwapChainVulkan : public ezGALWindowSwapChain
{
public:
  virtual void AcquireNextRenderTarget(ezGALDevice* pDevice) override;
  virtual void PresentRenderTarget(ezGALDevice* pDevice) override;
  virtual ezResult UpdateSwapChain(ezGALDevice* pDevice, ezEnum<ezGALPresentMode> newPresentMode) override;

  EZ_ALWAYS_INLINE vk::SwapchainKHR GetVulkanSwapChain() const;

protected:
  friend class ezGALDeviceVulkan;
  friend class ezMemoryUtils;

  ezGALSwapChainVulkan(const ezGALWindowSwapChainCreationDescription& Description);

  virtual ~ezGALSwapChainVulkan();

  virtual ezResult InitPlatform(ezGALDevice* pDevice) override;
  ezResult CreateSwapChainInternal();
  void DestroySwapChainInternal(ezGALDeviceVulkan* pVulkanDevice);
  virtual ezResult DeInitPlatform(ezGALDevice* pDevice) override;

protected:
  ezGALDeviceVulkan* m_pVulkanDevice = nullptr;
  ezEnum<ezGALPresentMode> m_CurrentPresentMode;
  bool m_bWarnedAboutClampedSize = false; ///< The clamping warning is only logged once, as it would otherwise be repeated on every resize.

  vk::SurfaceKHR m_VulkanSurface;
  vk::SwapchainKHR m_VulkanSwapChain;
  ezHybridArray<vk::Image, 4> m_SwapChainImages;
  ezHybridArray<ezGALTextureHandle, 4> m_SwapChainTextures;
  ezHybridBitfield<32> m_DefaultLayoutApplied;
  ezUInt32 m_uiCurrentSwapChainImage = 0;

  vk::Semaphore m_CurrentPipelineImageAvailableSemaphore;
  ezHybridArray<vk::Semaphore, 4> m_ImageRenderFinishedSemaphores;
};

#include <RendererVulkan/Device/Implementation/SwapChainVulkan_inl.h>
