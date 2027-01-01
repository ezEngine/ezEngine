#include <RendererVulkan/RendererVulkanPCH.h>

#include <Core/System/Window.h>
#include <Foundation/Profiling/Profiling.h>
#include <Foundation/Reflection/ReflectionUtils.h>
#include <RendererFoundation/RendererReflection.h>
#include <RendererFoundation/Resources/RenderTargetView.h>
#include <RendererVulkan/Device/DeviceVulkan.h>
#include <RendererVulkan/Device/InitContext.h>
#include <RendererVulkan/Device/SwapChainVulkan.h>
#include <RendererVulkan/Pools/FencePoolVulkan.h>
#include <RendererVulkan/Pools/SemaphorePoolVulkan.h>
#include <RendererVulkan/Resources/TextureVulkan.h>
#include <RendererVulkan/Utils/BarrierUtilsVulkan.h>
#include <RendererVulkan/Utils/ConversionUtilsVulkan.h>

#if EZ_ENABLED(EZ_SUPPORTS_GLFW)
#  include <GLFW/glfw3.h>
#endif

#if EZ_ENABLED(EZ_PLATFORM_LINUX)
#  include <xcb/xcb.h>
#endif

namespace
{
  ezResult GetAlternativeFormat(ezGALResourceFormat::Enum& ref_format)
  {
    switch (ref_format)
    {
      case ezGALResourceFormat::RGBAUByteNormalizedsRGB:
        ref_format = ezGALResourceFormat::BGRAUByteNormalizedsRGB;
        return EZ_SUCCESS;
      case ezGALResourceFormat::RGBAUByteNormalized:
        ref_format = ezGALResourceFormat::BGRAUByteNormalized;
        return EZ_SUCCESS;
      case ezGALResourceFormat::BGRAUByteNormalizedsRGB:
        ref_format = ezGALResourceFormat::RGBAUByteNormalizedsRGB;
        return EZ_SUCCESS;
      case ezGALResourceFormat::BGRAUByteNormalized:
        ref_format = ezGALResourceFormat::RGBAUByteNormalized;
        return EZ_SUCCESS;
      default:
        return EZ_FAILURE;
    }
  }

  ezGALResourceFormat::Enum GetResourceFormat(vk::Format& ref_format)
  {
    switch (ref_format)
    {
      case vk::Format::eR8G8B8A8Srgb:
        return ezGALResourceFormat::RGBAUByteNormalizedsRGB;
      case vk::Format::eR8G8B8A8Unorm:
        return ezGALResourceFormat::RGBAUByteNormalized;
      case vk::Format::eB8G8R8A8Srgb:
        return ezGALResourceFormat::BGRAUByteNormalizedsRGB;
      case vk::Format::eB8G8R8A8Unorm:
        return ezGALResourceFormat::BGRAUByteNormalized;
      default:
        return ezGALResourceFormat::ENUM_COUNT;
    }
  }
} // namespace

void ezGALSwapChainVulkan::AcquireNextRenderTarget(ezGALDevice* pDevice)
{
  EZ_PROFILE_SCOPE("AcquireNextRenderTarget");
  auto pVulkanDevice = static_cast<ezGALDeviceVulkan*>(pDevice);
  EZ_ASSERT_DEV(!m_CurrentPipelineImageAvailableSemaphore, "Pipeline semaphores leaked");
  m_CurrentPipelineImageAvailableSemaphore = ezSemaphorePoolVulkan::RequestSemaphore();

  // Check if the surface extent has changed before acquiring. If it has, recreate the swapchain first.
  // This avoids a Vulkan spec violation: when minImageCount equals the total swapchain image count,
  // forward progress can't be guaranteed, and using UINT64_MAX as timeout is not allowed.
  // NOTE: The reason this was previously added was because of bugs further up in the pipeline. E.g. in case GLFW was used incorrectly, this code would 'fix' the wrongly reported render target size. Enabling this without a code reason may fix some things but unlikely this is correct as it removes the control of the user when to actually resize a swap-chain. E.g. Resizing a window could trigger many resizes unintentionally. In short: before enabling this, look at the high level code for bugs as control of the swap-chain resize should be left to the high level code.
  /*
  {
    const vk::SurfaceCapabilitiesKHR surfaceCapabilities = m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceCapabilitiesKHR(m_VulkanSurface);
    if (surfaceCapabilities.currentExtent.width != m_CurrentSize.width || surfaceCapabilities.currentExtent.height != m_CurrentSize.height)
    {
      if (CreateSwapChainInternal().Failed())
      {
        ezLog::Error("Failed to recreate swapchain after surface resize");
      }
    }
  }
  */

  // acquireNextImageKHR usually returns right away and the GPU waits on the semaphore for the image to become available.
  // Without a CPU wait, the CPU is only throttled by the per-frame fences in ezGALDeviceVulkan::BeginFramePlatform, which
  // allow several frames in flight. With FIFO presentation the presentation engine then releases images in bursts, so the
  // CPU frames alternate between very short and very long ones, while the display still shows one image per vblank.
  // Everything sampled at the start of a CPU frame (input, frame time) then no longer matches the presentation timing,
  // which is very visible as stuttering mouse look, and it also skews the time step smoothing.
  // Waiting here until the presentation engine is actually done with the image paces the CPU to the display.
  vk::Fence imageAvailableFence = ezFencePoolVulkan::RequestFence();

  vk::Result result = vk::Result::eSuccess;
  ezUInt32 retryCount = 0;
  while (true)
  {
    result = m_pVulkanDevice->GetVulkanDevice().acquireNextImageKHR(m_VulkanSwapChain, std::numeric_limits<uint64_t>::max(), m_CurrentPipelineImageAvailableSemaphore, imageAvailableFence, &m_uiCurrentSwapChainImage);
    if (result == vk::Result::eSuboptimalKHR)
    {
      const vk::SurfaceCapabilitiesKHR surfaceCapabilities = m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceCapabilitiesKHR(m_VulkanSurface);
      if ((surfaceCapabilities.currentExtent.width != m_CurrentSize.width || surfaceCapabilities.currentExtent.height != m_CurrentSize.height))
      {
        ezLog::Warning("Swap-chain does not match the target window size and should be recreated. Expected size {0}x{1}, current size {2}x{3}.", surfaceCapabilities.currentExtent.width, surfaceCapabilities.currentExtent.height, m_CurrentSize.width, m_CurrentSize.height);
      }
      break;
    }
    else if (result == vk::Result::eErrorOutOfDateKHR)
    {
      if (retryCount >= 4)
      {
        ezLog::Error("Automatic swap-chain re-creation was still out of date after {} attempts.", retryCount);
        break;
      }

      ++retryCount;
      if (CreateSwapChainInternal().Failed())
      {
        ezLog::Error("Failed automatic swapchain re-creation");
        break;
      }

      ezLog::Debug("Automatic swapchain re-creation succeeded");
    }
    else
    {
      break;
    }
  }

  if (result == vk::Result::eSuccess || result == vk::Result::eSuboptimalKHR)
  {
    // the fence is only signaled when the image was acquired, otherwise it is still unsignaled and can't be waited on
    EZ_PROFILE_SCOPE("WaitForSwapChainImage");
    VK_ASSERT_DEV(m_pVulkanDevice->GetVulkanDevice().waitForFences(1, &imageAvailableFence, true, std::numeric_limits<uint64_t>::max()));
    pVulkanDevice->ReclaimLater(imageAvailableFence);
  }
  else
  {
    ezFencePoolVulkan::ReclaimUnsignaledFence(imageAvailableFence);
    ezSemaphorePoolVulkan::ReclaimSemaphore(m_CurrentPipelineImageAvailableSemaphore);
    m_CurrentPipelineImageAvailableSemaphore = nullptr;
    m_RenderTargets.m_hRTs[0].Invalidate();
    return;
  }

#ifdef VK_LOG_LAYOUT_CHANGES
  ezLog::Warning("AcquireNextRenderTarget {}", ezArgP(static_cast<void*>(m_SwapChainImages[m_uiCurrentSwapChainImage])));
#endif

  m_RenderTargets.m_hRTs[0] = m_SwapChainTextures[m_uiCurrentSwapChainImage];
  if (!m_DefaultLayoutApplied.IsBitSet(m_uiCurrentSwapChainImage))
  {
    m_DefaultLayoutApplied.SetBit(m_uiCurrentSwapChainImage);
    ezBarrierUtilsVulkan barriers(*pVulkanDevice, pVulkanDevice->GetCurrentCommandBuffer());
    const ezGALTextureVulkan* pTexture = static_cast<const ezGALTextureVulkan*>(pVulkanDevice->GetTexture(m_SwapChainTextures[m_uiCurrentSwapChainImage]));

    barriers.TextureBarrier(pTexture->GetImage(), pTexture->GetFullRange(), ezGALResourceState::Unknown, pTexture->GetDescription().GetDefaultState());
  }
  pVulkanDevice->AddWaitSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeWaitSemaphore(m_CurrentPipelineImageAvailableSemaphore, vk::PipelineStageFlagBits::eColorAttachmentOutput));
  pVulkanDevice->ReclaimLater(m_CurrentPipelineImageAvailableSemaphore);
}

void ezGALSwapChainVulkan::PresentRenderTarget(ezGALDevice* pDevice)
{
  EZ_PROFILE_SCOPE("PresentRenderTarget");
  if (m_RenderTargets.m_hRTs[0].IsInvalidated())
    return;


  auto pVulkanDevice = static_cast<ezGALDeviceVulkan*>(pDevice);

  // Submit command buffer
  vk::Semaphore currentPipelineRenderFinishedSemaphore = m_ImageRenderFinishedSemaphores[m_uiCurrentSwapChainImage];

  pVulkanDevice->AddSignalSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeSignalSemaphore(currentPipelineRenderFinishedSemaphore));
  pVulkanDevice->Submit();

  {
    // Present image
    vk::PresentInfoKHR presentInfo;
    presentInfo.waitSemaphoreCount = 1;
    presentInfo.pWaitSemaphores = &currentPipelineRenderFinishedSemaphore;
    presentInfo.swapchainCount = 1;
    presentInfo.pSwapchains = &m_VulkanSwapChain;
    presentInfo.pImageIndices = &m_uiCurrentSwapChainImage;

    m_pVulkanDevice->GetGraphicsQueue().m_queue.presentKHR(&presentInfo);

#ifdef VK_LOG_LAYOUT_CHANGES
    ezLog::Warning("PresentInfoKHR {}", ezArgP(m_SwapChainImages[m_uiCurrentSwapChainImage]));
#endif
  }
}

ezResult ezGALSwapChainVulkan::UpdateSwapChain(ezGALDevice* pDevice, ezEnum<ezGALPresentMode> newPresentMode)
{
  EZ_ASSERT_DEBUG(!m_CurrentPipelineImageAvailableSemaphore, "UpdateSwapChain must not be called between AcquireNextRenderTarget and PresentRenderTarget.");
  m_CurrentPresentMode = newPresentMode;
  return CreateSwapChainInternal();
}

ezGALSwapChainVulkan::ezGALSwapChainVulkan(const ezGALWindowSwapChainCreationDescription& Description)
  : ezGALWindowSwapChain(Description)
  , m_VulkanSwapChain(nullptr)
{
}

ezGALSwapChainVulkan::~ezGALSwapChainVulkan() = default;

ezResult ezGALSwapChainVulkan::InitPlatform(ezGALDevice* pDevice)
{
  m_pVulkanDevice = static_cast<ezGALDeviceVulkan*>(pDevice);
  m_CurrentPresentMode = m_WindowDesc.m_InitialPresentMode;

#if defined(VK_USE_PLATFORM_WIN32_KHR)
  vk::Win32SurfaceCreateInfoKHR surfaceCreateInfo = {};
  surfaceCreateInfo.hinstance = GetModuleHandle(nullptr);
  surfaceCreateInfo.hwnd = (HWND)m_WindowDesc.m_pWindow->GetNativeWindowHandle();

  m_VulkanSurface = m_pVulkanDevice->GetVulkanInstance().createWin32SurfaceKHR(surfaceCreateInfo);
#elif EZ_ENABLED(EZ_PLATFORM_LINUX)
  ezWindowHandle windowHandle = m_WindowDesc.m_pWindow->GetNativeWindowHandle();
  switch (windowHandle.type)
  {
    case ezWindowHandle::Type::Invalid:
      ezLog::Error("Invalid native window handle for window \"{}\"", m_WindowDesc.m_pWindow);
      return EZ_FAILURE;
    case ezWindowHandle::Type::SharedImages:
      EZ_REPORT_FAILURE("Windows of this type are handled by ezGALSharedImageSwapChainVulkan.");
      return EZ_FAILURE;
    case ezWindowHandle::Type::GLFW:
    {
      VkSurfaceKHR glfwSurface = VK_NULL_HANDLE;
      VK_SUCCEED_OR_RETURN_EZ_FAILURE(glfwCreateWindowSurface(m_pVulkanDevice->GetVulkanInstance(), windowHandle.glfwWindow, nullptr, &glfwSurface));
      m_VulkanSurface = glfwSurface;
    }
    break;
    case ezWindowHandle::Type::XCB:
    {
      if (m_pVulkanDevice->GetExtensions().m_bSurfaceXcb)
      {
        vk::XcbSurfaceCreateInfoKHR surfaceCreateInfo = {};
        EZ_ASSERT_DEV(windowHandle.xcbWindow.m_pConnection != nullptr && windowHandle.xcbWindow.m_Window != 0, "Invalid xcb handle");
        surfaceCreateInfo.connection = windowHandle.xcbWindow.m_pConnection;
        surfaceCreateInfo.window = windowHandle.xcbWindow.m_Window;

        m_VulkanSurface = m_pVulkanDevice->GetVulkanInstance().createXcbSurfaceKHR(surfaceCreateInfo);
      }
      else
      {
        ezLog::Error("VK_KHR_xcb_surface extension is not supported!");
      }
    }
    break;
  }
#elif EZ_ENABLED(EZ_SUPPORTS_GLFW)
  VkSurfaceKHR glfwSurface = VK_NULL_HANDLE;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(glfwCreateWindowSurface(m_pVulkanDevice->GetVulkanInstance(), m_WindowDesc.m_pWindow->GetNativeWindowHandle(), nullptr, &glfwSurface));
  m_VulkanSurface = glfwSurface;
#elif EZ_ENABLED(EZ_PLATFORM_ANDROID)
  vk::AndroidSurfaceCreateInfoKHR info;
  info.window = reinterpret_cast<ANativeWindow*>(m_WindowDesc.m_pWindow->GetNativeWindowHandle());
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanInstance().createAndroidSurfaceKHR(&info, nullptr, &m_VulkanSurface));
#else
#  error Platform not supported
#endif

  if (!m_VulkanSurface)
  {
    ezLog::Error("Failed to create Vulkan surface for window \"{}\"", m_WindowDesc.m_pWindow);
    return EZ_FAILURE;
  }

  // We have created a surface on a window, the window must not be destroyed while the surface is still alive.
  m_WindowDesc.m_pWindow->AddReference();
  vk::Bool32 surfaceSupported = false;

  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceSupportKHR(m_pVulkanDevice->GetGraphicsQueue().m_uiQueueFamily, m_VulkanSurface, &surfaceSupported));

  if (!surfaceSupported)
  {
    ezLog::Error("Vulkan device does not support surfaces");
    m_pVulkanDevice->DeleteLater(m_VulkanSurface);
    return EZ_FAILURE;
  }

  return CreateSwapChainInternal();
}

ezResult ezGALSwapChainVulkan::CreateSwapChainInternal()
{
  uint32_t uiPresentModes = 0;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfacePresentModesKHR(m_VulkanSurface, &uiPresentModes, nullptr));
  ezHybridArray<vk::PresentModeKHR, 4> presentModes;
  presentModes.SetCount(uiPresentModes);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfacePresentModesKHR(m_VulkanSurface, &uiPresentModes, presentModes.GetData()));

  vk::SurfaceCapabilitiesKHR surfaceCapabilities;
  vk::Result res = m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceCapabilitiesKHR(m_VulkanSurface, &surfaceCapabilities);
  if (res != vk::Result::eSuccess)
  {
    return EZ_FAILURE;
  }

  uint32_t uiNumSurfaceFormats = 0;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceFormatsKHR(m_VulkanSurface, &uiNumSurfaceFormats, nullptr));
  std::vector<vk::SurfaceFormatKHR> supportedFormats;
  supportedFormats.resize(uiNumSurfaceFormats);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceFormatsKHR(m_VulkanSurface, &uiNumSurfaceFormats, supportedFormats.data()));

  vk::Format desiredFormat = m_pVulkanDevice->GetFormatLookupTable().GetFormatInfo(m_WindowDesc.m_BackBufferFormat).m_format;
  vk::ColorSpaceKHR desiredColorSpace = vk::ColorSpaceKHR::eSrgbNonlinear;
  vk::ComponentMapping backBufferComponentMapping;

  bool formatFound = false;
  for (vk::SurfaceFormatKHR& supportedFormat : supportedFormats)
  {
    if (supportedFormat.format == desiredFormat && supportedFormat.colorSpace == desiredColorSpace)
    {
      formatFound = true;
      break;
    }
  }

  if (!formatFound && GetAlternativeFormat(m_WindowDesc.m_BackBufferFormat).Succeeded())
  {
    desiredFormat = m_pVulkanDevice->GetFormatLookupTable().GetFormatInfo(m_WindowDesc.m_BackBufferFormat).m_format;
    for (vk::SurfaceFormatKHR& supportedFormat : supportedFormats)
    {
      if (supportedFormat.format == desiredFormat && supportedFormat.colorSpace == desiredColorSpace)
      {
        formatFound = true;
        break;
      }
    }
  }

  if (!formatFound)
  {
    ezStringBuilder backBufferFormatNice = "<unknown>";
    ezReflectionUtils::EnumerationToString(ezGetStaticRTTI<ezGALResourceFormat>(), m_WindowDesc.m_BackBufferFormat, backBufferFormatNice);
    ezLog::Error("The requested back buffer format {} mapping to the vulkan format {} is not supported on this system.", backBufferFormatNice, vk::to_string(desiredFormat).c_str());
    ezLog::Info("Available formats are:");
    for (vk::SurfaceFormatKHR& supportedFormat : supportedFormats)
    {
      ezLog::Info("  format: {}  color space: {}", vk::to_string(supportedFormat.format).c_str(), vk::to_string(supportedFormat.colorSpace).c_str());
    }
    return EZ_FAILURE;
  }

  // Does the device support RGBA textures or only BRGA?
  // Do we need to store somewhere if the texture is swizzeled?

  vk::SwapchainCreateInfoKHR swapChainCreateInfo = {};
  swapChainCreateInfo.clipped = VK_FALSE;
  vk::CompositeAlphaFlagBitsKHR preferredCompositeMode[] = {vk::CompositeAlphaFlagBitsKHR::eOpaque, vk::CompositeAlphaFlagBitsKHR::eInherit, vk::CompositeAlphaFlagBitsKHR::ePreMultiplied, vk::CompositeAlphaFlagBitsKHR::ePostMultiplied};
  for (auto cm : preferredCompositeMode)
  {
    if (surfaceCapabilities.supportedCompositeAlpha & cm)
    {
      swapChainCreateInfo.compositeAlpha = cm;
      break;
    }
  }

  const vk::PresentModeKHR presentMode = ezConversionUtilsVulkan::GetPresentMode(m_CurrentPresentMode, presentModes);

  // Stretch scaling is only valid if the surface supports it for the present mode that is actually used, and it replaces the valid range for imageExtent. Some drivers support no scaling at all for FIFO, in which case requesting it makes every imageExtent invalid.
  vk::Extent2D minImageExtent = surfaceCapabilities.minImageExtent;
  vk::Extent2D maxImageExtent = surfaceCapabilities.maxImageExtent;
  bool bUseStretchScaling = false;

  const auto& extensions = m_pVulkanDevice->GetExtensions();
  if (extensions.m_bSwapchainMaintenance1 && extensions.m_bSurfaceMaintenance1 && extensions.m_bSurfaceCapabilities2)
  {
    vk::SurfacePresentModeKHR surfacePresentMode;
    surfacePresentMode.presentMode = presentMode;

    vk::PhysicalDeviceSurfaceInfo2KHR surfaceInfo;
    surfaceInfo.surface = m_VulkanSurface;
    surfaceInfo.pNext = &surfacePresentMode;

    vk::SurfacePresentScalingCapabilitiesKHR scalingCapabilities;
    vk::SurfaceCapabilities2KHR surfaceCapabilities2;
    surfaceCapabilities2.pNext = &scalingCapabilities;

    // (0xFFFFFFFF, 0xFFFFFFFF) is a special value for the scaled extents, meaning that the surface size is determined by the swapchain. It is not a usable range.
    if (m_pVulkanDevice->GetVulkanPhysicalDevice().getSurfaceCapabilities2KHR(&surfaceInfo, &surfaceCapabilities2) == vk::Result::eSuccess &&
        (scalingCapabilities.supportedPresentScaling & vk::PresentScalingFlagBitsKHR::eStretch) &&
        scalingCapabilities.minScaledImageExtent.width != 0xFFFFFFFF && scalingCapabilities.maxScaledImageExtent.width != 0xFFFFFFFF &&
        scalingCapabilities.maxScaledImageExtent.width >= scalingCapabilities.minScaledImageExtent.width &&
        scalingCapabilities.maxScaledImageExtent.height >= scalingCapabilities.minScaledImageExtent.height)
    {
      bUseStretchScaling = true;
      minImageExtent = scalingCapabilities.minScaledImageExtent;
      maxImageExtent = scalingCapabilities.maxScaledImageExtent;
    }
  }

  swapChainCreateInfo.imageArrayLayers = 1;
  swapChainCreateInfo.imageColorSpace = desiredColorSpace;
  const ezSizeU32 requestedSize = m_WindowDesc.m_pWindow->GetClientAreaSize();
  swapChainCreateInfo.imageExtent.width = ezMath::Clamp(requestedSize.width, minImageExtent.width, maxImageExtent.width);
  swapChainCreateInfo.imageExtent.height = ezMath::Clamp(requestedSize.height, minImageExtent.height, maxImageExtent.height);

  if (swapChainCreateInfo.imageExtent.width == 0 || swapChainCreateInfo.imageExtent.height == 0)
  {
    ezLog::Error("Can't create a Vulkan swapchain with a zero extent. Requested size: {}x{}, allowed extent: {}x{} - {}x{}.", requestedSize.width, requestedSize.height, minImageExtent.width, minImageExtent.height, maxImageExtent.width, maxImageExtent.height);
    return EZ_FAILURE;
  }

  if (swapChainCreateInfo.imageExtent.width != requestedSize.width || swapChainCreateInfo.imageExtent.height != requestedSize.height)
  {
    // Typically happens when the size passed in for the window doesn't match the size of the native window, on drivers that only allow swapchains of exactly the native window size.
    ezStringBuilder sMsg;
    sMsg.SetFormat("Requested swapchain size {}x{} is not supported by the surface and is clamped to {}x{}. Allowed extent: {}x{} - {}x{}", requestedSize.width, requestedSize.height, swapChainCreateInfo.imageExtent.width, swapChainCreateInfo.imageExtent.height, minImageExtent.width, minImageExtent.height, maxImageExtent.width, maxImageExtent.height);
    sMsg.AppendFormat(", surface size: {}x{}, stretch scaling: {}.", surfaceCapabilities.currentExtent.width, surfaceCapabilities.currentExtent.height, bUseStretchScaling);
    if (m_bWarnedAboutClampedSize)
    {
      ezLog::Dev(sMsg);
    }
    else
    {
      m_bWarnedAboutClampedSize = true;
      ezLog::Warning(sMsg);
    }
  }
  swapChainCreateInfo.imageFormat = desiredFormat;

  // We need eTransferDst to be able to resolve msaa textures into the backbuffer.
  swapChainCreateInfo.imageUsage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst;
  // eTransferSrc is needed for debugging and screenshot purposes.
  swapChainCreateInfo.imageUsage |= vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled;

  // #TODO_VULKAN Using only 2 images in the swapchain may trigger the following validation error when resizing the window. To prevent this we use 3 images instead. Technically m_bDoubleBuffered now means triple buffering - a problem for another time and creating a swapchain with only 1 texture is impossible anyways on most platforms.
  // https://vulkan.lunarg.com/doc/view/1.3.239.0/windows/1.3-extensions/vkspec.html#VUID-vkAcquireNextImageKHR-surface-07783
  swapChainCreateInfo.minImageCount = ezMath::Max(m_WindowDesc.m_bDoubleBuffered ? 3u : 2u, surfaceCapabilities.minImageCount);
  if (surfaceCapabilities.maxImageCount != 0)
    swapChainCreateInfo.minImageCount = ezMath::Min(swapChainCreateInfo.minImageCount, surfaceCapabilities.maxImageCount);

  swapChainCreateInfo.presentMode = presentMode;
  swapChainCreateInfo.preTransform = vk::SurfaceTransformFlagBitsKHR::eIdentity;
  swapChainCreateInfo.surface = m_VulkanSurface;

  swapChainCreateInfo.imageSharingMode = vk::SharingMode::eExclusive;
  swapChainCreateInfo.pQueueFamilyIndices = nullptr;
  swapChainCreateInfo.queueFamilyIndexCount = 0;

  // Stretch scaling lets the presentation engine scale to the surface size instead of returning VK_ERROR_OUT_OF_DATE_KHR when the dimensions mismatch.
  vk::SwapchainPresentScalingCreateInfoKHR scalingInfo;
  if (bUseStretchScaling)
  {
    scalingInfo.scalingBehavior = vk::PresentScalingFlagBitsKHR::eStretch;
    scalingInfo.pNext = swapChainCreateInfo.pNext;
    swapChainCreateInfo.pNext = &scalingInfo;
  }

#if defined(VK_USE_PLATFORM_WIN32_KHR)
  // Without this, the driver may decide to switch a window that covers the entire monitor (borderless fullscreen) into exclusive fullscreen mode, which causes a display mode change (screen goes black for a moment) when the swapchain is created and destroyed.
  // ezEngine does not use exclusive fullscreen through Vulkan, so always disallow it.
  vk::SurfaceFullScreenExclusiveInfoEXT fullScreenExclusiveInfo;
  if (extensions.m_bFullScreenExclusive)
  {
    fullScreenExclusiveInfo.fullScreenExclusive = vk::FullScreenExclusiveEXT::eDisallowed;
    fullScreenExclusiveInfo.pNext = const_cast<void*>(swapChainCreateInfo.pNext);
    swapChainCreateInfo.pNext = &fullScreenExclusiveInfo;
  }
#endif

  // We must pass in the old swap chain or NVidia will crash.
  swapChainCreateInfo.oldSwapchain = m_VulkanSwapChain;
  DestroySwapChainInternal(m_pVulkanDevice);

  vk::SwapchainKHR newSwapChain;
  const vk::Result createResult = m_pVulkanDevice->GetVulkanDevice().createSwapchainKHR(&swapChainCreateInfo, nullptr, &newSwapChain);
  if (createResult != vk::Result::eSuccess)
  {
    ezLog::Error("createSwapchainKHR failed with {}. Extent: {}x{}, min image count: {}, format: {}, present mode: {}, stretch scaling: {}.", vk::to_string(createResult).c_str(), swapChainCreateInfo.imageExtent.width, swapChainCreateInfo.imageExtent.height, swapChainCreateInfo.minImageCount, vk::to_string(desiredFormat).c_str(), vk::to_string(presentMode).c_str(), bUseStretchScaling);
    m_VulkanSwapChain = nullptr;
    return EZ_FAILURE;
  }
  if (!newSwapChain)
  {
    ezLog::Error("Failed to create Vulkan swap chain!");
    return EZ_FAILURE;
  }
  m_VulkanSwapChain = newSwapChain;

  ezUInt32 uiSwapChainImages = 0;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanDevice().getSwapchainImagesKHR(m_VulkanSwapChain, &uiSwapChainImages, nullptr));
  m_SwapChainImages.SetCount(uiSwapChainImages);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(m_pVulkanDevice->GetVulkanDevice().getSwapchainImagesKHR(m_VulkanSwapChain, &uiSwapChainImages, m_SwapChainImages.GetData()));

  // We can't use our pool here as the frame fence is not sufficient to reclaim swapchain semaphores. Thus, we create unique ones for every image.
  m_ImageRenderFinishedSemaphores.SetCount(uiSwapChainImages);
  for (ezUInt32 i = 0; i < uiSwapChainImages; ++i)
  {
    vk::SemaphoreCreateInfo semaphoreCreateInfo;
    VK_ASSERT_DEV(m_pVulkanDevice->GetVulkanDevice().createSemaphore(&semaphoreCreateInfo, nullptr, &m_ImageRenderFinishedSemaphores[i]));
  }

  for (ezUInt32 i = 0; i < uiSwapChainImages; i++)
  {
    m_pVulkanDevice->SetDebugName("SwapChainImage", m_SwapChainImages[i]);

    ezGALTextureCreationDescription TexDesc;
    TexDesc.m_Format = GetResourceFormat(desiredFormat);
    TexDesc.m_uiWidth = swapChainCreateInfo.imageExtent.width;
    TexDesc.m_uiHeight = swapChainCreateInfo.imageExtent.height;
    TexDesc.m_SampleCount = m_WindowDesc.m_SampleCount;
    TexDesc.m_pExisitingNativeObject = m_SwapChainImages[i];
    TexDesc.m_TextureFlags = ezGALTextureUsageFlags::RenderTarget | ezGALTextureUsageFlags::ShaderResource | ezGALTextureUsageFlags::Presentable;
    TexDesc.m_ResourceAccess.m_bImmutable = false;
    m_SwapChainTextures.PushBack(m_pVulkanDevice->CreateTextureInternal(TexDesc, ezArrayPtr<ezGALSystemMemoryDescription>()));
  }
  m_DefaultLayoutApplied.SetCount(uiSwapChainImages, false);
  m_CurrentSize = ezSizeU32(swapChainCreateInfo.imageExtent.width, swapChainCreateInfo.imageExtent.height);

  ezLog::Dev("Created Vulkan swapchain: {}x{}, {} images (min {}), format {}, present mode {}, stretch scaling: {}, surface size: {}x{}.", m_CurrentSize.width, m_CurrentSize.height, uiSwapChainImages, swapChainCreateInfo.minImageCount, vk::to_string(desiredFormat).c_str(), vk::to_string(presentMode).c_str(), bUseStretchScaling, surfaceCapabilities.currentExtent.width, surfaceCapabilities.currentExtent.height);
  m_RenderTargets.m_hRTs[0] = m_SwapChainTextures[0];

  m_pVulkanDevice->s_SwapChainUpdatedEvent.Broadcast(this);
  return EZ_SUCCESS;
}

void ezGALSwapChainVulkan::DestroySwapChainInternal(ezGALDeviceVulkan* pVulkanDevice)
{
  ezUInt32 uiSwapChainImages = m_SwapChainTextures.GetCount();
  for (ezUInt32 i = 0; i < uiSwapChainImages; i++)
  {
    pVulkanDevice->DestroyTexture(m_SwapChainTextures[i]);
  }
  m_SwapChainTextures.Clear();
  m_DefaultLayoutApplied.Clear();

  for (vk::Semaphore& sem : m_ImageRenderFinishedSemaphores)
  {
    pVulkanDevice->DeleteLater(sem);
  }
  m_ImageRenderFinishedSemaphores.Clear();

  if (m_VulkanSwapChain)
  {
    pVulkanDevice->DeleteLater(m_VulkanSwapChain);
  }
}

ezResult ezGALSwapChainVulkan::DeInitPlatform(ezGALDevice* pDevice)
{
  ezGALDeviceVulkan* pVulkanDevice = static_cast<ezGALDeviceVulkan*>(pDevice);
  DestroySwapChainInternal(pVulkanDevice);
  if (m_VulkanSurface)
  {
    pVulkanDevice->DeleteLater(m_VulkanSurface, (void*)m_WindowDesc.m_pWindow);
  }
  return EZ_SUCCESS;
}
