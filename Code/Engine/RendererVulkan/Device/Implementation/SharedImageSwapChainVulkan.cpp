#include <RendererVulkan/RendererVulkanPCH.h>

#include <RendererVulkan/Device/SharedImageSwapChainVulkan.h>

#if EZ_ENABLED(EZ_PLATFORM_LINUX)

#  include <Core/Platform/Linux/SharedImagePresenter_Linux.h>
#  include <Core/System/Window.h>
#  include <Foundation/Profiling/Profiling.h>
#  include <RendererVulkan/Device/DeviceVulkan.h>
#  include <RendererVulkan/Pools/SemaphorePoolVulkan.h>
#  include <RendererVulkan/Resources/TextureVulkan.h>
#  include <RendererVulkan/Utils/BarrierUtilsVulkan.h>

#  include <errno.h>
#  include <fcntl.h>
#  include <linux/dma-buf.h>
#  include <poll.h>
#  include <sys/ioctl.h>
#  include <unistd.h>

namespace
{
  constexpr ezUInt64 DrmModifierLinear = 0;

  // One image is visible, one is queued in the compositor, one waits for the GPU and one is rendered to.
  constexpr ezUInt32 ImageCount = 4;

  constexpr vk::ExternalMemoryHandleTypeFlagBits MemoryHandleType = vk::ExternalMemoryHandleTypeFlagBits::eDmaBufEXT;

  void GetDriverModifiers(vk::PhysicalDevice physicalDevice, vk::Format format, ezDynamicArray<vk::DrmFormatModifierPropertiesEXT>& out_modifiers)
  {
    vk::DrmFormatModifierPropertiesListEXT modifierList;
    vk::FormatProperties2 formatProperties;
    formatProperties.pNext = &modifierList;
    physicalDevice.getFormatProperties2(format, &formatProperties);

    out_modifiers.SetCount(modifierList.drmFormatModifierCount);
    modifierList.pDrmFormatModifierProperties = out_modifiers.GetData();
    physicalDevice.getFormatProperties2(format, &formatProperties);
  }
} // namespace

ezGALSharedImageSwapChainVulkan::ezGALSharedImageSwapChainVulkan(const ezGALWindowSwapChainCreationDescription& desc)
  : ezGALWindowSwapChain(desc)
{
}

ezGALSharedImageSwapChainVulkan::~ezGALSharedImageSwapChainVulkan() = default;

ezResult ezGALSharedImageSwapChainVulkan::InitPlatform(ezGALDevice* pDevice)
{
  m_pVulkanDevice = static_cast<ezGALDeviceVulkan*>(pDevice);
  m_pPresenter = m_WindowDesc.m_pWindow->GetNativeWindowHandle().m_pPresenter;

  if (!m_pVulkanDevice->GetExtensions().m_bImageDrmFormatModifier)
  {
    ezLog::Error("The Vulkan driver doesn't support sharing images as dma-bufs. This is needed to display the output of another process on Wayland.");
    return EZ_FAILURE;
  }

  return CreateImages();
}

ezResult ezGALSharedImageSwapChainVulkan::DeInitPlatform(ezGALDevice* pDevice)
{
  EZ_IGNORE_UNUSED(pDevice);

  DestroyImages();
  return EZ_SUCCESS;
}

ezResult ezGALSharedImageSwapChainVulkan::UpdateSwapChain(ezGALDevice* pDevice, ezEnum<ezGALPresentMode> newPresentMode)
{
  // The process that displays the images decides when they are shown, so the present mode has no effect.
  EZ_IGNORE_UNUSED(pDevice);
  EZ_IGNORE_UNUSED(newPresentMode);
  EZ_ASSERT_DEBUG(m_uiCurrentImage == InvalidImage, "UpdateSwapChain must not be called between AcquireNextRenderTarget and PresentRenderTarget.");

  if (!m_Images.IsEmpty() && m_CurrentSize == m_WindowDesc.m_pWindow->GetClientAreaSize())
    return EZ_SUCCESS;

  DestroyImages();
  return CreateImages();
}

ezResult ezGALSharedImageSwapChainVulkan::SelectModifiers(vk::Format format, vk::ImageUsageFlags usage, const ezSizeU32& size, ezDynamicArray<ezUInt64>& out_modifiers) const
{
  const vk::PhysicalDevice physicalDevice = m_pVulkanDevice->GetVulkanPhysicalDevice();

  ezHybridArray<vk::DrmFormatModifierPropertiesEXT, 16> driverModifiers;
  GetDriverModifiers(physicalDevice, format, driverModifiers);

  const ezArrayPtr<const ezUInt64> displayableModifiers = m_pPresenter->GetSupportedModifiers();

  for (const vk::DrmFormatModifierPropertiesEXT& modifier : driverModifiers)
  {
    if (!displayableModifiers.Contains(modifier.drmFormatModifier) || modifier.drmFormatModifierPlaneCount > ezSharedWindowImage::MaxPlanes)
      continue;

    vk::PhysicalDeviceImageDrmFormatModifierInfoEXT modifierInfo;
    modifierInfo.drmFormatModifier = modifier.drmFormatModifier;
    modifierInfo.sharingMode = vk::SharingMode::eExclusive;

    vk::PhysicalDeviceExternalImageFormatInfo externalInfo;
    externalInfo.handleType = MemoryHandleType;
    externalInfo.pNext = &modifierInfo;

    vk::PhysicalDeviceImageFormatInfo2 imageInfo;
    imageInfo.format = format;
    imageInfo.type = vk::ImageType::e2D;
    imageInfo.tiling = vk::ImageTiling::eDrmFormatModifierEXT;
    imageInfo.usage = usage;
    imageInfo.pNext = &externalInfo;

    vk::ExternalImageFormatProperties externalProperties;
    vk::ImageFormatProperties2 imageProperties;
    imageProperties.pNext = &externalProperties;

    if (physicalDevice.getImageFormatProperties2(&imageInfo, &imageProperties) != vk::Result::eSuccess)
      continue;

    if (!(externalProperties.externalMemoryProperties.externalMemoryFeatures & vk::ExternalMemoryFeatureFlagBits::eExportable))
      continue;

    const vk::Extent3D maxExtent = imageProperties.imageFormatProperties.maxExtent;
    if (maxExtent.width < size.width || maxExtent.height < size.height)
      continue;

    out_modifiers.PushBack(modifier.drmFormatModifier);
  }

  // Linear images are slow to render to, only use them if there is nothing else that both sides support. This is the case if they use different GPUs.
  if (out_modifiers.GetCount() > 1)
  {
    out_modifiers.RemoveAndCopy(DrmModifierLinear);
  }

  if (out_modifiers.IsEmpty())
  {
    ezLog::Error("There is no image layout for format {} that can be rendered to and that the compositor can display.", vk::to_string(format).c_str());
    return EZ_FAILURE;
  }

  return EZ_SUCCESS;
}

ezResult ezGALSharedImageSwapChainVulkan::CreateImages()
{
  const ezSizeU32 size = m_WindowDesc.m_pWindow->GetClientAreaSize();
  if (!size.HasNonZeroArea())
  {
    ezLog::Error("Can't create a swapchain with a zero extent.");
    return EZ_FAILURE;
  }

  // This has to match ezSharedImagePresenter::DrmFormat.
  constexpr vk::Format format = vk::Format::eR8G8B8A8Srgb;
  m_WindowDesc.m_BackBufferFormat = ezGALResourceFormat::RGBAUByteNormalizedsRGB;

  // The same usage flags as for regular swapchains.
  const vk::ImageUsageFlags usage = vk::ImageUsageFlagBits::eColorAttachment | vk::ImageUsageFlagBits::eTransferDst | vk::ImageUsageFlagBits::eTransferSrc | vk::ImageUsageFlagBits::eSampled;

  ezHybridArray<ezUInt64, 16> modifiers;
  EZ_SUCCEED_OR_RETURN(SelectModifiers(format, usage, size, modifiers));

  ezHybridArray<vk::DrmFormatModifierPropertiesEXT, 16> driverModifiers;
  GetDriverModifiers(m_pVulkanDevice->GetVulkanPhysicalDevice(), format, driverModifiers);

  const vk::Device device = m_pVulkanDevice->GetVulkanDevice();

  ezSharedWindowImageSet imageSet;
  imageSet.m_Size = size;
  imageSet.m_uiDrmFormat = ezSharedImagePresenter::DrmFormat;

  for (ezUInt32 i = 0; i < ImageCount; ++i)
  {
    Image& image = m_Images.ExpandAndGetRef();
    if (CreateImage(format, usage, size, modifiers, image).Failed())
    {
      for (const ezSharedWindowImage& sharedImage : imageSet.m_Images)
      {
        close(sharedImage.m_iMemoryFd);
      }

      DestroyImages();
      return EZ_FAILURE;
    }

    vk::ImageDrmFormatModifierPropertiesEXT modifierProperties;
    VK_ASSERT_DEV(device.getImageDrmFormatModifierPropertiesEXT(image.m_Image, &modifierProperties, m_pVulkanDevice->GetDispatchContext()));
    imageSet.m_uiDrmModifier = modifierProperties.drmFormatModifier;

    if (i == 0)
    {
      // All images have to use the same modifier.
      modifiers.Clear();
      modifiers.PushBack(modifierProperties.drmFormatModifier);
    }

    ezSharedWindowImage& sharedImage = imageSet.m_Images.ExpandAndGetRef();
    sharedImage.m_iMemoryFd = fcntl(image.m_iMemoryFd, F_DUPFD_CLOEXEC, 0);

    for (const vk::DrmFormatModifierPropertiesEXT& modifier : driverModifiers)
    {
      if (modifier.drmFormatModifier == modifierProperties.drmFormatModifier)
        sharedImage.m_uiPlaneCount = modifier.drmFormatModifierPlaneCount;
    }

    constexpr vk::ImageAspectFlagBits planeAspects[ezSharedWindowImage::MaxPlanes] = {vk::ImageAspectFlagBits::eMemoryPlane0EXT, vk::ImageAspectFlagBits::eMemoryPlane1EXT, vk::ImageAspectFlagBits::eMemoryPlane2EXT, vk::ImageAspectFlagBits::eMemoryPlane3EXT};
    for (ezUInt32 uiPlane = 0; uiPlane < sharedImage.m_uiPlaneCount; ++uiPlane)
    {
      const vk::ImageSubresource subresource(planeAspects[uiPlane], 0, 0);
      vk::SubresourceLayout layout;
      device.getImageSubresourceLayout(image.m_Image, &subresource, &layout);
      sharedImage.m_uiOffsets[uiPlane] = static_cast<ezUInt32>(layout.offset);
      sharedImage.m_uiStrides[uiPlane] = static_cast<ezUInt32>(layout.rowPitch);
    }
  }

  m_CurrentSize = size;
  m_RenderTargets.m_hRTs[0] = m_Images[0].m_hTexture;

  ezLog::Dev("Created swapchain with shared images: {}x{}, {} images, DRM format modifier 0x{}.", size.width, size.height, ImageCount, ezArgU(imageSet.m_uiDrmModifier, 16, true, 16));

  m_pPresenter->SetImages(imageSet);
  m_pVulkanDevice->s_SwapChainUpdatedEvent.Broadcast(this);
  return EZ_SUCCESS;
}

ezResult ezGALSharedImageSwapChainVulkan::CreateImage(vk::Format format, vk::ImageUsageFlags usage, const ezSizeU32& size, ezArrayPtr<const ezUInt64> modifiers, Image& out_image)
{
  const vk::Device device = m_pVulkanDevice->GetVulkanDevice();

  vk::ImageDrmFormatModifierListCreateInfoEXT modifierInfo;
  modifierInfo.drmFormatModifierCount = modifiers.GetCount();
  modifierInfo.pDrmFormatModifiers = reinterpret_cast<const uint64_t*>(modifiers.GetPtr());

  vk::ExternalMemoryImageCreateInfo externalInfo;
  externalInfo.handleTypes = MemoryHandleType;
  externalInfo.pNext = &modifierInfo;

  vk::ImageCreateInfo createInfo;
  createInfo.imageType = vk::ImageType::e2D;
  createInfo.format = format;
  createInfo.extent = vk::Extent3D(size.width, size.height, 1);
  createInfo.mipLevels = 1;
  createInfo.arrayLayers = 1;
  createInfo.samples = vk::SampleCountFlagBits::e1;
  createInfo.tiling = vk::ImageTiling::eDrmFormatModifierEXT;
  createInfo.usage = usage;
  createInfo.sharingMode = vk::SharingMode::eExclusive;
  createInfo.initialLayout = vk::ImageLayout::eUndefined;
  createInfo.pNext = &externalInfo;
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(device.createImage(&createInfo, nullptr, &out_image.m_Image));

  vk::MemoryRequirements requirements;
  device.getImageMemoryRequirements(out_image.m_Image, &requirements);

  if (requirements.memoryTypeBits == 0)
  {
    ezLog::Error("There is no memory type that supports sharing images as dma-bufs.");
    return EZ_FAILURE;
  }

  ezInt32 iMemoryType = m_pVulkanDevice->GetMemoryIndex(vk::MemoryPropertyFlagBits::eDeviceLocal, requirements);
  if (iMemoryType < 0)
    iMemoryType = static_cast<ezInt32>(ezMath::FirstBitLow(requirements.memoryTypeBits));

  // Some drivers can only export dedicated allocations.
  vk::MemoryDedicatedAllocateInfo dedicatedInfo;
  dedicatedInfo.image = out_image.m_Image;

  vk::ExportMemoryAllocateInfo exportInfo;
  exportInfo.handleTypes = MemoryHandleType;
  exportInfo.pNext = &dedicatedInfo;

  vk::MemoryAllocateInfo allocateInfo(requirements.size, static_cast<ezUInt32>(iMemoryType), &exportInfo);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(device.allocateMemory(&allocateInfo, nullptr, &out_image.m_Memory));
  device.bindImageMemory(out_image.m_Image, out_image.m_Memory, 0);

  vk::MemoryGetFdInfoKHR getFdInfo(out_image.m_Memory, MemoryHandleType);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(device.getMemoryFdKHR(&getFdInfo, &out_image.m_iMemoryFd, m_pVulkanDevice->GetDispatchContext()));

  vk::ExportSemaphoreCreateInfo exportSemaphoreInfo(vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd);
  vk::SemaphoreCreateInfo semaphoreInfo({}, &exportSemaphoreInfo);
  VK_SUCCEED_OR_RETURN_EZ_FAILURE(device.createSemaphore(&semaphoreInfo, nullptr, &out_image.m_RenderFinishedSemaphore));

  m_pVulkanDevice->SetDebugName("SharedSwapChainImage", out_image.m_Image);

  ezGALTextureCreationDescription texDesc;
  texDesc.m_Format = m_WindowDesc.m_BackBufferFormat;
  texDesc.m_uiWidth = size.width;
  texDesc.m_uiHeight = size.height;
  texDesc.m_pExisitingNativeObject = out_image.m_Image;
  texDesc.m_TextureFlags = ezGALTextureUsageFlags::RenderTarget | ezGALTextureUsageFlags::ShaderResource | ezGALTextureUsageFlags::Presentable;
  texDesc.m_ResourceAccess.m_bImmutable = false;
  out_image.m_hTexture = m_pVulkanDevice->CreateTextureInternal(texDesc, ezArrayPtr<ezGALSystemMemoryDescription>());

  return out_image.m_hTexture.IsInvalidated() ? EZ_FAILURE : EZ_SUCCESS;
}

void ezGALSharedImageSwapChainVulkan::DestroyImages()
{
  for (Image& image : m_Images)
  {
    if (!image.m_hTexture.IsInvalidated())
      m_pVulkanDevice->DestroyTexture(image.m_hTexture);

    if (image.m_RenderFinishedSemaphore)
      m_pVulkanDevice->DeleteLater(image.m_RenderFinishedSemaphore);

    // The process that displays the image holds its own reference to the memory, so what is currently visible stays valid.
    m_pVulkanDevice->DeleteLater(image.m_Image, image.m_Memory);

    if (image.m_iMemoryFd >= 0)
      close(image.m_iMemoryFd);
  }
  m_Images.Clear();

  if (!m_hUndisplayedTexture.IsInvalidated())
  {
    m_pVulkanDevice->DestroyTexture(m_hUndisplayedTexture);
    m_hUndisplayedTexture.Invalidate();
  }

  m_RenderTargets.m_hRTs[0].Invalidate();
}

void ezGALSharedImageSwapChainVulkan::WaitForImplicitFences(const Image& image)
{
  // The compositor returns an image as soon as it doesn't use it for new frames, but the GPU may still read from it.
  // Drivers that support implicit synchronization track this with fences that are attached to the dma-buf.
#  ifdef DMA_BUF_IOCTL_EXPORT_SYNC_FILE
  dma_buf_export_sync_file exportSyncFile = {};
  exportSyncFile.flags = DMA_BUF_SYNC_RW;
  exportSyncFile.fd = -1;
  if (ioctl(image.m_iMemoryFd, DMA_BUF_IOCTL_EXPORT_SYNC_FILE, &exportSyncFile) != 0 || exportSyncFile.fd < 0)
    return;

  pollfd pollInfo = {exportSyncFile.fd, POLLIN, 0};
  if (poll(&pollInfo, 1, 0) == 1)
  {
    // Already signaled
    close(exportSyncFile.fd);
    return;
  }

  // A temporary import only lasts until the semaphore was waited on, so the semaphore can be returned to the pool.
  vk::Semaphore semaphore = ezSemaphorePoolVulkan::RequestSemaphore();
  vk::ImportSemaphoreFdInfoKHR importInfo(semaphore, vk::SemaphoreImportFlagBits::eTemporary, vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd, exportSyncFile.fd);
  if (m_pVulkanDevice->GetVulkanDevice().importSemaphoreFdKHR(&importInfo, m_pVulkanDevice->GetDispatchContext()) != vk::Result::eSuccess)
  {
    close(exportSyncFile.fd);
    ezSemaphorePoolVulkan::ReclaimSemaphore(semaphore);
    return;
  }

  m_pVulkanDevice->AddWaitSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeWaitSemaphore(semaphore));
  m_pVulkanDevice->ReclaimLater(semaphore);
#  else
  EZ_IGNORE_UNUSED(image);
#  endif
}

void ezGALSharedImageSwapChainVulkan::AcquireNextRenderTarget(ezGALDevice* pDevice)
{
  EZ_IGNORE_UNUSED(pDevice);
  EZ_PROFILE_SCOPE("AcquireNextRenderTarget");

  m_uiCurrentImage = InvalidImage;

  if (m_Images.IsEmpty())
  {
    m_RenderTargets.m_hRTs[0].Invalidate();
    return;
  }

  ezUInt32 uiImage = 0;
  if (m_pPresenter->AcquireImage(uiImage).Failed())
  {
    // Still render the frame, because picking and screenshots depend on it.
    if (m_hUndisplayedTexture.IsInvalidated())
    {
      ezGALTextureCreationDescription texDesc;
      texDesc.SetAsRenderTarget(m_CurrentSize.width, m_CurrentSize.height, m_WindowDesc.m_BackBufferFormat);
      m_hUndisplayedTexture = m_pVulkanDevice->CreateTexture(texDesc);
    }

    m_RenderTargets.m_hRTs[0] = m_hUndisplayedTexture;
    return;
  }

  m_uiCurrentImage = uiImage;
  const Image& image = m_Images[uiImage];
  m_RenderTargets.m_hRTs[0] = image.m_hTexture;

  WaitForImplicitFences(image);

  // The previous content is not needed, so there is no need to transfer the ownership of the image back from the compositor.
  const ezGALTextureVulkan* pTexture = static_cast<const ezGALTextureVulkan*>(m_pVulkanDevice->GetTexture(image.m_hTexture));
  ezBarrierUtilsVulkan barriers(*m_pVulkanDevice, m_pVulkanDevice->GetCurrentCommandBuffer());
  barriers.TextureBarrier(image.m_Image, pTexture->GetFullRange(), ezGALResourceState::Unknown, pTexture->GetDescription().GetDefaultState());
}

void ezGALSharedImageSwapChainVulkan::PresentRenderTarget(ezGALDevice* pDevice)
{
  EZ_IGNORE_UNUSED(pDevice);
  EZ_PROFILE_SCOPE("PresentRenderTarget");

  if (m_uiCurrentImage == InvalidImage)
    return;

  const Image& image = m_Images[m_uiCurrentImage];

  // Hand the image over to the compositor, which is a different device from the point of view of Vulkan.
  vk::ImageMemoryBarrier barrier;
  barrier.srcAccessMask = vk::AccessFlagBits::eMemoryWrite;
  barrier.dstAccessMask = {};
  barrier.oldLayout = vk::ImageLayout::ePresentSrcKHR;
  barrier.newLayout = vk::ImageLayout::eGeneral;
  barrier.srcQueueFamilyIndex = m_pVulkanDevice->GetGraphicsQueue().m_uiQueueFamily;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
  barrier.image = image.m_Image;
  barrier.subresourceRange = vk::ImageSubresourceRange(vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1);
  m_pVulkanDevice->GetCurrentCommandBuffer().pipelineBarrier(vk::PipelineStageFlagBits::eAllCommands, vk::PipelineStageFlagBits::eBottomOfPipe, {}, 0, nullptr, 0, nullptr, 1, &barrier);

  m_pVulkanDevice->AddSignalSemaphore(ezGALDeviceVulkan::SemaphoreInfo::MakeSignalSemaphore(image.m_RenderFinishedSemaphore));
  const vk::Fence fence = m_pVulkanDevice->Submit();

  // Exporting the sync file also resets the semaphore, so that it can be signaled again the next time this image is used.
  int iSyncFd = -1;
  vk::SemaphoreGetFdInfoKHR getFdInfo(image.m_RenderFinishedSemaphore, vk::ExternalSemaphoreHandleTypeFlagBits::eSyncFd);
  const vk::Result result = m_pVulkanDevice->GetVulkanDevice().getSemaphoreFdKHR(&getFdInfo, &iSyncFd, m_pVulkanDevice->GetDispatchContext());
  if (result != vk::Result::eSuccess)
  {
    ezLog::Error("Failed to export the semaphore of a shared swapchain image: {}", vk::to_string(result).c_str());
    VK_LOG_ERROR(m_pVulkanDevice->GetVulkanDevice().waitForFences(1, &fence, true, 1000000000));
    iSyncFd = -1;
  }

  m_pPresenter->PresentImage(m_uiCurrentImage, iSyncFd);
  m_uiCurrentImage = InvalidImage;
}

#endif
